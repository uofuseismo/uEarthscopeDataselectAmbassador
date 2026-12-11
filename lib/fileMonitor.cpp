#include <exception>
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

    [[nodiscard]] std::string getSecret() const
    {
        const std::unique_lock<std::mutex> lock(mSecretMutex);
        return mSecret;
    }

    FileMonitorOptions mOptions;
    std::shared_ptr<spdlog::logger> mLogger;
    mutable std::mutex mSecretMutex;
    mutable std::mutex mReadMutex;
    std::string mSecret;
    bool mInitialized{false};
};

/// Constructor
FileMonitor::FileMonitor(const FileMonitorOptions &options,
                         std::shared_ptr<spdlog::logger> logger) :
    pImpl(std::make_unique<FileMonitorImpl> (options, std::move(logger)))
{
}

/// Reload
bool FileMonitor::reload() noexcept
{
    return pImpl->reload();
}

/// Destructor
FileMonitor::~FileMonitor() = default;

std::string FileMonitor::get() const
{
    return pImpl->getSecret();
}

///--------------------------------------------------------------------------///
///                              Instantiation                               ///
///--------------------------------------------------------------------------///
