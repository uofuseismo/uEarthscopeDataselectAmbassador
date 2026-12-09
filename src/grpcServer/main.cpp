#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <csignal>
#include <filesystem>
#include <future>
#include <exception>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <stdlib.h> // setenv
#include <spdlog/spdlog.h>
#include <spdlog/logger.h>
#include <spdlog/sinks/stdout_color_sinks.h> //NOLINT
#include <grpcpp/impl/service_type.h>
#include "uEarthscopeDataselectAmbassador/curlGlobal.hpp"
#include "uEarthscopeDataselectAmbassador/earthscopeClient.hpp"
#include "uEarthscopeDataselectAmbassador/metricsSingleton.hpp"
#include "uEarthscopeDataselectAmbassador/noDataCache.hpp"
#include "uEarthscopeDataselectAmbassador/requestQueue.hpp"
#include "uEarthscopeDataselectAmbassador/version.hpp"
#include "uEarthscopeDataselectAmbassador/grpc/dataService.hpp"
#include "uEarthscopeDataselectAmbassador/grpc/dataServiceOptions.hpp"
#include "uEarthscopeDataselectAmbassador/grpc/server.hpp"
#include "grpcServer/parseCommandLineOptions.hpp"
#include "grpcServer/programOptions.hpp"
#include "utilities/logger.hpp"
#include "metrics.hpp"

namespace
{

volatile std::sig_atomic_t mSignalStatus;
std::atomic_bool mInterrupted{false};

}

class Process
{
public:
    Process(::ProgramOptions &&options,
            const UEarthscopeDataselectAmbassador::CURLGlobal &curlGlobal,
            std::shared_ptr<spdlog::logger> logger) :
        mOptions(std::move(options)),
        mLogger(std::move(logger))
    {
        using namespace UEarthscopeDataselectAmbassador;
        mEarthscopeClient
            = std::make_shared<EarthscopeClient>
              (
                  mOptions.earthscopeClientOptions,
                  curlGlobal,
                  mLogger
              );
        mRequestQueue 
            = std::make_shared<RequestQueue>
              (
                  mOptions.requestQueueOptions,
                  mEarthscopeClient,
                  mLogger
              );

        mNoDataCache
            = std::make_shared<NoDataCache>
              (
                  mOptions.noDataCacheOptions
              );

        // Create services
        std::map<std::string, std::unique_ptr<grpc::Service>> servicesMap;
 
        GRPC::DataServiceOptions dataServiceOptions;
        dataServiceOptions.setMaximumStreamingResponseMessageSizeInBytes (
            mOptions.grpcServerOptions.
                getMaximumStreamingResponseMessageSizeInBytes());
        if (mOptions.maximumRequestsPerSecond > 0)
        {
            dataServiceOptions.setMaximumRequestsPerSecond(
                mOptions.maximumRequestsPerSecond);
        }
        dataServiceOptions.setRouteDurationCallback(
            [](const std::string &route,
               const std::chrono::nanoseconds &duration)
        {
            UEarthscopeDataselectAmbassador::Metrics::
               recordClientRequestDuration(route, duration);
        });
        auto accessToken = mOptions.grpcServerOptions.getAccessToken();
        if (accessToken != std::nullopt)
        {
            if (!mOptions.grpcServerOptions.hasServerCertificate() || 
                !mOptions.grpcServerOptions.hasServerKey())
            {
                throw std::invalid_argument(
                   "An access token requires a server cert and key");
            }
            dataServiceOptions.setAccessToken(*accessToken);
        }
        auto dataService = std::make_unique<GRPC::DataService>
            (dataServiceOptions,
             mRequestQueue,
             mNoDataCache,
             mLogger);
        std::pair<std::string, std::unique_ptr<grpc::Service>>
            dataServiceItem{ "DataService", std::move(dataService) };
            

        servicesMap.insert(std::move(dataServiceItem));

        mGRPCServer
            = std::make_unique<GRPC::Server> (mOptions.grpcServerOptions,
                                              std::move(servicesMap),
                                              mLogger);
    }

    /// @brief Starts the application
    void start()
    {   
        mKeepRunning.store(true);

        mIsRunning = true;

        auto grpcServiceFuture = mGRPCServer->start();
        mFuturesMap.insert_or_assign(
            "gRPCService", std::move(grpcServiceFuture));

        handleMainThread();
    }

    /// @brief Stop the application
    void stop()
    {
        if (mAlreadyStopped.load()){return;}
        // Help my cleaning thread out
        if (mIsRunning)
        {
            mIsRunning = false;

            if (mGRPCServer != nullptr)
            {
                mGRPCServer->stop();
                std::this_thread::sleep_for(std::chrono::milliseconds {15});
            }
        }

        for (auto &futurePair : mFuturesMap)
        {
            if (futurePair.second.valid()){futurePair.second.get();}
        }
        mAlreadyStopped.store(true);
    }

    /// @brief Checks for errors on the threads.
    /// @result True indicates everything appears okay.
    [[nodiscard]] bool checkFuturesOkay(
        const std::chrono::milliseconds &waitForFuture)
    {
        bool isOkay{true};
        for (auto &future : mFuturesMap)
        {
            try
            {
                auto status = future.second.wait_for(waitForFuture);
                if (status == std::future_status::ready)
                {
                    future.second.get();
                }   
            }
            catch (const std::exception &e)
            {
                SPDLOG_LOGGER_CRITICAL(mLogger,
                                       "Fatal error in {} service: {}",
                                       future.first,
                                       e.what());
            isOkay = false;
            }
        }
        return isOkay;
    }

    /// @brief Periodically prints a summary to a log file as another way
    ///        to demonstrate this application is alive and doing what it is
    ///        supposed to.
    void printSummary()
    {   
        /// Summary 
        if (mOptions.printSummaryInterval.count() <= 0){return;}
        auto now = std::chrono::steady_clock::now();
        if (now - mLastReport < mOptions.printSummaryInterval){return;}
        mLastReport = now;

        auto &metrics
            = UEarthscopeDataselectAmbassador::
              Metrics::MetricsSingleton::getInstance();

        int64_t successCounts{0};
        for (const auto &item : metrics.getSuccessCounters())
        {
            successCounts = successCounts + item.second;
        }
        
        int64_t clientErrorCounts{0};
        for (const auto &item : metrics.getClientErrorCounters())
        {
            clientErrorCounts = clientErrorCounts + item.second;
        }        

        auto bytesDownloaded = metrics.getBytesDownloadedCount();

        SPDLOG_LOGGER_INFO(mLogger,
            "{} successful requests, {} client errors, {} bytes downloaded since last report",
            successCounts - mLastSuccessCounts,
            clientErrorCounts - mLastClientErrorCounts,
            bytesDownloaded - mLastBytesDownloadedCount); 
        mLastSuccessCounts = successCounts;
        mLastClientErrorCounts = clientErrorCounts;
        mLastBytesDownloadedCount = bytesDownloaded;
    }


    void handleMainThread()
    {   
        SPDLOG_LOGGER_INFO(mLogger, "Main thread entering waiting loop");
        stdCatchSignals();
        while (!mStopRequested)
        {
            if (mInterrupted)
            {
                SPDLOG_LOGGER_INFO(mLogger,
                                   "SIGINT/SIGTERM signal received!");
                mStopRequested = true;
                break;
            }
            constexpr std::chrono::milliseconds waitForFuture {5};
            if (!checkFuturesOkay(waitForFuture))
            {
                SPDLOG_LOGGER_CRITICAL(mLogger,
                   "Futures exception caught; terminating app");
                mStopRequested = true;
                break;
            }
            printSummary();
            std::unique_lock<std::mutex> lock(mStopMutex);
            constexpr std::chrono::milliseconds pause{100};
            mStopCondition.wait_for(lock, pause,
                                    [this]
                                    {   
                                        return mStopRequested;
                                    }); 
        }   
        if (mStopRequested)
        {   
            SPDLOG_LOGGER_DEBUG(mLogger,
                                "Stop request received.  Terminating...");
            stop();
            std::this_thread::sleep_for(std::chrono::milliseconds {15});
        }
    }  

    void stdCatchSignals()
    {
        std::signal(SIGINT,  Process::stdSignalHandler);
        std::signal(SIGTERM, Process::stdSignalHandler);
    }

    static void stdSignalHandler(const int signal)
    {
        mSignalStatus = signal;
        mInterrupted.store(true);
    }

    ~Process()
    {
        stop();
    }

    Process() = delete;

    ::ProgramOptions mOptions;
    std::shared_ptr<spdlog::logger> mLogger{nullptr};
    std::shared_ptr<UEarthscopeDataselectAmbassador::EarthscopeClient>
        mEarthscopeClient{nullptr};
    std::shared_ptr<UEarthscopeDataselectAmbassador::RequestQueue>
        mRequestQueue{nullptr};
    std::shared_ptr<UEarthscopeDataselectAmbassador::NoDataCache>
        mNoDataCache{nullptr};
    std::unique_ptr<UEarthscopeDataselectAmbassador::GRPC::Server>
        mGRPCServer{nullptr};
    std::map<std::string, std::future<void>> mFuturesMap;
    std::chrono::time_point<std::chrono::steady_clock> mLastReport
    {
        std::chrono::steady_clock::now()
    };
    mutable std::mutex mStopMutex;
    std::condition_variable mStopCondition;
    std::atomic<bool> mKeepRunning{true};
    bool mStopRequested{false};
    std::atomic<bool> mAlreadyStopped{false};
    int64_t mLastSuccessCounts{0};
    int64_t mLastClientErrorCounts{0};
    int64_t mLastBytesDownloadedCount{0};
    bool mIsRunning{false};
};


int main(int argc, char *argv[])
{
    using namespace UEarthscopeDataselectAmbassador;
    const CURLGlobal curlGlobal;
    Metrics::initializeMetricsSingleton();
    //NOLINTNEXTLINE(misc-include-cleaner)
    auto consoleLogger = spdlog::stdout_color_st("console");
    SPDLOG_LOGGER_INFO(consoleLogger,
                       "Running version {} of {}",
                       Version::getVersionWithTag(),
                       APPLICATION_NAME);

    // Parse the command line arguments
    std::filesystem::path iniFile;
    try
    {
        auto [iniFileName, isHelp] = ::parseCommandLineOptions(argc, argv);
        if (isHelp){return EXIT_SUCCESS;}
        if (iniFileName.empty())
        {
            throw std::runtime_error("No initialization file specified");
        }
        iniFile = iniFileName;
    }
    catch (const std::exception &e)
    {
        SPDLOG_LOGGER_CRITICAL(consoleLogger,
                               "Failed to read command line options because {}",
                               std::string {e.what()});
        return EXIT_FAILURE;
    }

    // Parse the ini file
    ::ProgramOptions programOptions;
    try
    {
        programOptions.parseInitializationFile(iniFile);
    }
    catch (const std::exception &e) 
    {
        SPDLOG_LOGGER_CRITICAL(consoleLogger,
                               "Failed to read program options because {}",
                               std::string {e.what()});
        return EXIT_FAILURE;
    }
    if (getenv("OTEL_SERVICE_NAME") == nullptr)
    {
        constexpr int overwrite{1};
        setenv("OTEL_SERVICE_NAME",
               programOptions.applicationName.c_str(),
               overwrite);
    }

    // Create the logger
    auto logger
        = UEarthscopeDataselectAmbassador::Logger::initialize(
            programOptions);
    if (logger == nullptr)
    {
        SPDLOG_LOGGER_CRITICAL(consoleLogger,
                               "Failed to create application logger");
        return EXIT_FAILURE;
    }

    // Create the metrics
    try 
    {   
        Metrics::initialize(programOptions);
        Metrics::createMeters(programOptions);
    }
    catch (const std::exception &e) 
    {
        SPDLOG_LOGGER_CRITICAL(logger,
                               "Failed to initialize metrics because {}",
                               std::string {e.what()});
        UEarthscopeDataselectAmbassador::Logger::cleanup();
        return EXIT_FAILURE;
    }

    std::unique_ptr<Process> process;
    try
    {
        process = std::make_unique<::Process> (std::move(programOptions),
                                               curlGlobal,
                                               logger); 
    }
    catch (const std::exception &e)
    {
        SPDLOG_LOGGER_CRITICAL(logger,
                               "Failed to initialize server with {}",
                               e.what());
        UEarthscopeDataselectAmbassador::Metrics::cleanup(); 
        UEarthscopeDataselectAmbassador::Logger::cleanup();
        return EXIT_FAILURE;
    }

    try
    {
        process->start();
        process.reset();
        UEarthscopeDataselectAmbassador::Metrics::cleanup(); 
        UEarthscopeDataselectAmbassador::Logger::cleanup();
    }
    catch (const std::exception &e)
    {
        SPDLOG_LOGGER_CRITICAL(logger,
                               "Main processs detected critical error {}",
                               e.what());
        process.reset();
        UEarthscopeDataselectAmbassador::Metrics::cleanup(); 
        UEarthscopeDataselectAmbassador::Logger::cleanup();
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
