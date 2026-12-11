#include <algorithm>
#include <condition_variable>
#include <chrono>
#include <exception>
#include <format>
#include <future>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>
#include <spdlog/spdlog.h>
#include <spdlog/logger.h>
//NOLINTNEXTLINE(misc-include-cleaner)
#include <spdlog/sinks/stdout_color_sinks.h>
#include "uEarthscopeDataselectAmbassador/fileMonitor.hpp"
#include "uEarthscopeDataselectAmbassador/fileMonitorOptions.hpp"
#include "secretFile.hpp"

using namespace UEarthscopeDataselectAmbassador;

class FileMonitor::FileMonitorImpl
{
public:
    FileMonitorImpl(const FileMonitorOptions &options,
                    std::shared_ptr<spdlog::logger> logger) :
        mOptions(options),
        mLogger(std::move(logger))
    {
        if (!mOptions.hasFile())
        {
            throw std::invalid_argument("Polling file not set");
        }
        if (mLogger == nullptr)
        {
            // NOLINTBEGIN(misc-include-cleaner)
            constexpr const char *loggerName{"FileMonitorConsole"};
            mLogger = spdlog::get(loggerName);
            if (mLogger == nullptr)
            {
                mLogger = spdlog::stdout_color_mt(loggerName);
            }
            // NOLINTEND(misc-include-cleaner)
        }

        // Initialize the secret
        try
        {
            mSecret = ::readSecretFile(mOptions.getFile(),
                                       mOptions.getSetting());
        }
        catch (const std::exception &e)
        {
            SPDLOG_LOGGER_ERROR(mLogger,
                                "Failed to initialize secret because {}",
                                e.what());
            throw std::runtime_error(
                "File monitor failed to initialize secret");
        }
        mInitialized = true;
    }

/*
    std::future<void> start()
    {
        if (!mInitialized)
        {
            throw std::runtime_error("File monitor not initialized");
        }
        mStarted = true;
        return std::async(std::launch::async,
                          &FileMonitorImpl::poll,
                          this);
    }
*/

/*
    void poll()
    {
        int errorCounter{0};
        const std::chrono::milliseconds pollingInterval
            = mOptions.getPollingInterval();
        while (true)
        {
            {
            std::unique_lock<std::mutex> lock(mStopMutex);
            if (mStopCondition.wait_for(lock, pollingInterval,
                                        [this]{ return mStopRequested;}))
            {
                return;
            }
            }
            // Wake up and check file - this will throw
            try
            {
                bool updated{false};
                {
                const std::scoped_lock readLock{mReadMutex};
                auto secret = ::readSecretFile(mOptions.getFile(),
                                               mOptions.getSetting());
                errorCounter = 0;
                const std::scoped_lock secretLock{mSecretMutex};
                if (mSecret != secret)
                {
                    mSecret = std::move(secret);
                    updated = true;
                }
                }
                if (updated)
                {
                    SPDLOG_LOGGER_INFO(mLogger,
                                       "Updated {}",
                                       mOptions.getSetting());
                }
            }
            catch (const std::exception &e) 
            {
                errorCounter = errorCounter + 1;
                if (errorCounter > mOptions.getMaximumConsecutiveErrors())
                {
                    throw std::runtime_error(
                       std::format(
                          "Failed to resolve {} {} times",
                          mOptions.getSetting(), 
                          std::max(0, errorCounter)));
                }
                SPDLOG_LOGGER_ERROR(mLogger,
                    "Failed to resolve file secret {} because {}",
                    mOptions.getSetting(),
                    e.what());
            }
        }
    }
*/

    [[nodiscard]] bool reload() noexcept
    {
        try
        {
            bool updated{false};
            {
            const std::scoped_lock readLock{mReadMutex};
            auto secret = ::readSecretFile(mOptions.getFile(),
                                           mOptions.getSetting());
            const std::scoped_lock secretLock{mSecretMutex};
            if (mSecret != secret)
            {
                mSecret = std::move(secret);
                updated = true;
            }
            }
            SPDLOG_LOGGER_INFO(mLogger, "Reload updated {}",
                               mOptions.getSetting());
            return updated;
        }
        catch (const std::exception &e)
        {
            SPDLOG_LOGGER_ERROR(mLogger, "Failed to reload {} because {}",
                                mOptions.getSetting(), e.what());
            return false;
        }
    } 

/*
    void stop()
    {
        {
        const std::scoped_lock lock{mStopMutex};
        mStopRequested = true;
        }
        mStopCondition.notify_all();
    }
*/

    [[nodiscard]] std::string getSecret() const
    {
        const std::unique_lock<std::mutex> lock(mSecretMutex);
        return mSecret;
    }

/*
    ~FileMonitorImpl()
    {
        stop();
    }
*/

    FileMonitorOptions mOptions;
    std::shared_ptr<spdlog::logger> mLogger;
    mutable std::mutex mSecretMutex;
    //mutable std::mutex mStopMutex;
    mutable std::mutex mReadMutex;
    //std::condition_variable mStopCondition;
    std::string mSecret;
    bool mInitialized{false};
    //bool mStopRequested{false};
    //bool mStarted{false};
};

/// Constructor
FileMonitor::FileMonitor(const FileMonitorOptions &options,
                         std::shared_ptr<spdlog::logger> logger) :
    pImpl(std::make_unique<FileMonitorImpl> (options, std::move(logger)))
{
}

/*
/// Start the poller
std::future<void> FileMonitor::start()
{
    return pImpl->start();
}
*/

/// Reload
bool FileMonitor::reload() noexcept
{
    return pImpl->reload();
}

/*
/// Stop the file monitor
void FileMonitor::stop()
{
    pImpl->stop();
}
*/

/// Destructor
FileMonitor::~FileMonitor() = default;

std::string FileMonitor::get() const
{
    return pImpl->getSecret();
}

///--------------------------------------------------------------------------///
///                              Instantiation                               ///
///--------------------------------------------------------------------------///
