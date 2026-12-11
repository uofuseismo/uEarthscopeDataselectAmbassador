#ifndef UEARTHSCOPE_DATASELECT_AMBASSADOR_FILE_MONITOR_HPP
#define UEARTHSCOPE_DATASELECT_AMBASSADOR_FILE_MONITOR_HPP
#include <chrono>
#include <filesystem>
#include <future>
#include <memory>
#include <string>
#include <spdlog/logger.h>

namespace UEarthscopeDataselectAmbassador
{
 class FileMonitorOptions;
}
namespace UEarthscopeDataselectAmbassador
{
/// @class FileMonitor fileMonitor.hpp
/// @brief A thread-safe handle on a file that stores a setting like an 
///        access token.  This enables updating this credential in another
///        application and not requiring this service to restart.
/// @copyright Ben Baker (University of Utah) distributed under the
///            MIT NO AI license.
class FileMonitor
{
public:
    /// @brief Constructor.
    FileMonitor(const FileMonitorOptions &options,
                std::shared_ptr<spdlog::logger> logger);
/*
    /// @brief Starts the file monitor.
    [[nodiscard]] std::future<void> start();
*/

    /// @result The most recent setting.
    [[nodiscard]] std::string get() const;

    /// @brief Forces a reload of the setting.  This can be used when a
    ///        subscriber uses a stale secret from \c get() and doesn't
    ///        want to wait for the .
    /// @result True indicates the setting was changed.
    [[nodiscard]] bool reload() noexcept;

/*
    /// @brief Stops the poller.
    void stop();
*/

    /// @brief Destructor.
    ~FileMonitor();

    FileMonitor() = delete;
    FileMonitor(const FileMonitor &) = delete;
    FileMonitor(FileMonitor &&) noexcept = delete;
    FileMonitor& operator=(const FileMonitor &) = delete;
    FileMonitor& operator=(FileMonitor &&) noexcept = delete;
private:
    class FileMonitorImpl;
    std::unique_ptr<FileMonitorImpl> pImpl;
    
};
}
#endif
