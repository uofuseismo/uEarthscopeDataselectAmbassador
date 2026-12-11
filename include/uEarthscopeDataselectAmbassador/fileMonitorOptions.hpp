#ifndef UEARTHSCOPE_DATASELECT_AMBASSADOR_FILE_MONITOR_OPTIONS_HPP
#define UEARTHSCOPE_DATASELECT_AMBASSADOR_FILE_MONITOR_OPTIONS_HPP
#include <chrono>
#include <filesystem>
#include <memory>

namespace UEarthscopeDataselectAmbassador
{
/// @class FileMonitorOptions fileMonitorOptions.hpp
/// @brief Options defining the file monitor.
/// @copyright Ben Baker (University of Utah) distributed under the
///            MIT NO AI license.
class FileMonitorOptions
{
public:
    /// @brief Constructor.
    FileMonitorOptions();
    /// @brief Copy constructor.
    FileMonitorOptions(const FileMonitorOptions &options);
    /// @brief Move constructor.
    FileMonitorOptions(FileMonitorOptions &&options) noexcept;

    /// @brief Sets the file on which to poll.
    /// @throws std::invalid_argument if the file does not exist.
    void setFile(const std::filesystem::path &path);
    /// @result The file on which to poll.
    /// @throws std::invalid_argument if \c hasFile() is false.
    [[nodiscard]] std::filesystem::path getFile() const;
    /// @result True indicates the file was set.
    [[nodiscard]] bool hasFile() const noexcept;

/*
    /// @brief Sets the polling interval.
    /// @throws std::invalid_argument if the interval is not positive.
    void setPollingInterval(const std::chrono::milliseconds &interval);
    /// @result The polling interval.
    /// @note By default this is 60 seconds.
    [[nodiscard]] std::chrono::milliseconds getPollingInterval() const noexcept;

    /// @brief After this many consecutive failures the secret poller thread
    ///        will throw a std::runtime_error.
    /// @note If this is zero or negative then it will throw after the first
    ///       failure.
    void setMaximumConsecutiveErrors(int maximumConsecutiveErrors);
    /// @result The maximum number of consecutive errors before throwing.
    /// @note By default this is 5.
    [[nodiscard]] int getMaximumConsecutiveErrors() const noexcept;
*/

    /// @brief The setting being monitored.
    /// @note This is for logging purposes.
    void setSetting(const std::string &setting);
    /// @result The setting being monitored.
    /// @note By default this is "undefined setting".
    [[nodiscard]] std::string getSetting() const;

    /// @brief Destructor.
    ~FileMonitorOptions();

    /// @brief Copy assignment. 
    FileMonitorOptions& operator=(const FileMonitorOptions &);
    /// @brief Move assignment.
    FileMonitorOptions& operator=(FileMonitorOptions &&) noexcept;
private:
    class FileMonitorOptionsImpl;
    std::unique_ptr<FileMonitorOptionsImpl> pImpl;
};
}
#endif
