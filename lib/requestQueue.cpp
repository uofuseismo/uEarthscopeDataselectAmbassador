#include <atomic>
#include <chrono>
#include <exception>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <utility>
#include <variant>
#include <vector>
#include <spdlog/spdlog.h>
#include <spdlog/logger.h>
//NOLINTNEXTLINE(misc-include-cleaner)
#include <spdlog/sinks/stdout_color_sinks.h>
#include "uEarthscopeDataselectAmbassador/requestQueue.hpp"
#include "uEarthscopeDataselectAmbassador/bulkRequest.hpp"
#include "uEarthscopeDataselectAmbassador/earthscopeClient.hpp"
#include "uEarthscopeDataselectAmbassador/metricsSingleton.hpp"
#include "uEarthscopeDataselectAmbassador/request.hpp"
#include "uEarthscopeDataselectAmbassador/requestQueueOptions.hpp"
#include "boundedQueue.hpp"

using namespace UEarthscopeDataselectAmbassador;

namespace
{

using AnyRequest = std::variant<Request, BulkRequest>;

struct Job
{
    AnyRequest request;
    std::stop_token token;
    std::chrono::steady_clock::time_point deadline;
    std::function<void (RequestQueue::Result &&)> onComplete;
};

std::chrono::steady_clock::time_point 
    toDeadline(const std::chrono::milliseconds &waitDuration)
{
    return std::chrono::steady_clock::now() + waitDuration; 
}

}

class RequestQueue::RequestQueueImpl
{
public:
    RequestQueueImpl(const RequestQueueOptions &options,
                     std::shared_ptr<EarthscopeClient> client,
                     std::shared_ptr<spdlog::logger> logger) :
        mOptions(options),
        mClient(std::move(client)),
        mLogger(std::move(logger)),
        mBoundedQueue(options.getMaximumNumberOfRequests())
    {
        if (!mClient->isInitialized())
        {
            throw std::invalid_argument("Earthscope client not initialized");
        }

        if (mLogger == nullptr)
        {
            // NOLINTBEGIN(misc-include-cleaner)
            constexpr const char *loggerName{"RequestQueueConsole"};
            mLogger = spdlog::get(loggerName);
            if (mLogger == nullptr)
            {
                mLogger = spdlog::stdout_color_mt(loggerName);
            }
            // NOLINTEND(misc-include-cleaner)
        }

        const auto nWorkers = mOptions.getMaximumNumberOfRequestsInFlight();
        if (nWorkers < 1)
        {
            throw std::invalid_argument(
               "Number of reqs in flight must be positive");
        }
        mWorkers.reserve(nWorkers);
        for (int i = 0; i < nWorkers; i++)
        {
            mWorkers.emplace_back([this]{ process(); });
        }

        mInitialized = true;
    }

    [[nodiscard]] 
    bool tryPush(const BulkRequest &request,
                 const std::stop_token &token,
                 const std::chrono::milliseconds &waitDuration,
                 const std::function<void (RequestQueue::Result &&)> &onComplete)
    {
        ::Job job{request, token, ::toDeadline(waitDuration), onComplete};
        if (mBoundedQueue.tryPush(std::move(job)))
        {
            auto &metrics = Metrics::MetricsSingleton::getInstance();
            metrics.incrementNumberOfQueuedRequests();
            return true;
        }
        return false;
    }

    [[nodiscard]] 
    bool tryPush(const Request &request,
                 const std::stop_token &token,
                 const std::chrono::milliseconds &waitDuration,
                 const std::function<void (RequestQueue::Result &&)> &onComplete)
    {
        ::Job job{request, token, ::toDeadline(waitDuration), onComplete};
        if (mBoundedQueue.tryPush(std::move(job)))
        {
            auto &metrics = Metrics::MetricsSingleton::getInstance();
            metrics.incrementNumberOfQueuedRequests();
            return true;
        }
        return false;
    }

    [[nodiscard]] RequestQueue::Result fetch(const BulkRequest &request,
                                             const std::stop_token &token)
    {
        return mClient->post(request, token);
    }
 
    [[nodiscard]] RequestQueue::Result fetch(const Request &request,
                                             const std::stop_token &token)
    {
        return mClient->get(request, token);
    }

    // N.B. For every path a thread processing a job can go this function
    // needs to be called.
    void runCallback(::Job &job, RequestQueue::Result &&result) noexcept
    {
        try
        {
            job.onComplete(std::move(result));
        }
        catch (const std::exception &e)
        {
            SPDLOG_LOGGER_ERROR(mLogger,
                                "Request callback threw {}", e.what());
        }
        catch (...)
        {
            SPDLOG_LOGGER_ERROR(mLogger, "Request callback threw");
        }
    }

    // If a thread gets work - it pops the queue and processes
    void process()
    {
        auto &metrics = Metrics::MetricsSingleton::getInstance();
        while (auto job = mBoundedQueue.waitAndPop())
        {
            metrics.decrementNumberOfQueuedRequests();
            // Cancelled 
            if (job->token.stop_requested() || mShuttingDown.load())
            {
                metrics.incrementNumberOfCancelledRequests();
                SPDLOG_LOGGER_DEBUG(mLogger, "Cancelling job");
                runCallback(*job, std::unexpected(Error::Cancelled));
            }
            // Expired
            else if (std::chrono::steady_clock::now() > job->deadline)
            {
                metrics.incrementNumberOfExpiredRequests();
                SPDLOG_LOGGER_WARN(mLogger, "Job expired");
                runCallback(*job, std::unexpected(Error::Expired));
            }
            // Send and process the request
            else
            {
                metrics.incrementNumberOfRequestsInFlight();
                try
                {
                    std::stop_source fetchStop;
                    const auto stopFetch
                        = [&fetchStop]{ fetchStop.request_stop(); };
                    const std::stop_callback onJobStop{job->token, stopFetch};
                    const std::stop_callback onShutdown
                    {
                        mShutdownSource.get_token(),
                        stopFetch
                    };
                    // GET/POST data
                    auto result
                        = std::visit([this, &fetchStop](const auto &request)
                                     { 
                                        return fetch(request,
                                                     fetchStop.get_token());
                                      },
                                     job->request);
                    metrics.decrementNumberOfRequestsInFlight();
                    // Process the result
                    runCallback(*job, std::move(result));
                }
                catch (const std::exception &e)
                {
                    metrics.decrementNumberOfRequestsInFlight();
                    SPDLOG_LOGGER_ERROR(mLogger,
                                        "Request failed because {}",
                                        e.what());
                    runCallback(*job, std::unexpected(Error::RequestError));
                }
                catch (...)
                {
                    metrics.decrementNumberOfRequestsInFlight();
                    SPDLOG_LOGGER_ERROR(mLogger,
                                       "Request failed");
                    runCallback(*job, std::unexpected(Error::RequestError));
                }
            }
        }
    }

    void shutdown()
    {
        mShuttingDown.store(true);
        mShutdownSource.request_stop();
        mBoundedQueue.close();
        for (auto &worker : mWorkers)
        {
            if (worker.joinable()){worker.join();}
        }
    }

    ~RequestQueueImpl()
    {
        shutdown();
    }
//private:
    RequestQueueOptions mOptions;
    std::shared_ptr<EarthscopeClient> mClient;
    std::shared_ptr<spdlog::logger> mLogger;
    BoundedQueue<::Job> mBoundedQueue;
    std::atomic<bool> mShuttingDown{false};
    std::stop_source mShutdownSource;
    // N.B. Destruction is reverse order of construction.  Want workers
    //      to join before the queue, client, and logger they used are
    //      destroyed.
    std::vector<std::jthread> mWorkers;
    bool mInitialized{false};
};

/// Constructor
RequestQueue::RequestQueue
(
    const RequestQueueOptions &options,
    std::shared_ptr<EarthscopeClient> client,
    std::shared_ptr<spdlog::logger> logger
) :
    pImpl(std::make_unique<RequestQueueImpl> (options,
                                              std::move(client),
                                              std::move(logger)))
{
}

/// Submit requests
/*
bool RequestQueue::submit(const Request &request,
                          const std::stop_token &token,
                          const Callback &onComplete)
{
    auto duration = pImpl->mOptions.getQueuedRequestExpiration();
    return submit(request, token, duration, onComplete);
}
*/

bool RequestQueue::submit(
    const Request &request,
    const std::stop_token &token,
    const std::optional<std::chrono::milliseconds> &durationIn,
    const Callback &onComplete)
{
    auto duration = pImpl->mOptions.getQueuedRequestExpiration();
    if (durationIn != std::nullopt)
    {   
        if (*durationIn < std::chrono::milliseconds {0})
        {
            throw std::invalid_argument(
               "Request duration must be non-negative");
        }
        duration = *durationIn;
    }   
    return pImpl->tryPush(request, token, duration, onComplete); 
}

/// Submit bulk requests
/*
bool RequestQueue::submit(const BulkRequest &request,
                          const std::stop_token &token,
                          const Callback &onComplete)
{
    auto duration = pImpl->mOptions.getQueuedRequestExpiration();
    return submit(request, token, duration, onComplete);
}
*/

bool RequestQueue::submit(
    const BulkRequest &request,
    const std::stop_token &token,
    const std::optional<std::chrono::milliseconds> &durationIn,
    const Callback &onComplete)
{
    auto duration = pImpl->mOptions.getQueuedRequestExpiration();
    if (durationIn != std::nullopt)
    {
        if (*durationIn < std::chrono::milliseconds {0})
        {
            throw std::invalid_argument(
               "Request duration must be non-negative");
        }
        duration = *durationIn;
    }
    return pImpl->tryPush(request, token, duration, onComplete); 
}

/// Initialized?
bool RequestQueue::isInitialized() const noexcept
{
    return pImpl->mInitialized;
}

/// Shutdown
void RequestQueue::shutdown()
{
    pImpl->shutdown();
}

/// Destructor
RequestQueue::~RequestQueue() = default;

