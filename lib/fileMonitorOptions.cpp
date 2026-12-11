#include <chrono>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include "uEarthscopeDataselectAmbassador/fileMonitorOptions.hpp"

using namespace UEarthscopeDataselectAmbassador;

/*
namespace
{
constexpr int DEFAULT_POLLING_INTERVAL_S{60};
}
*/

class FileMonitorOptions::FileMonitorOptionsImpl
{
public:
    std::filesystem::path mFile;
/*
    std::chrono::milliseconds mPollingInterval
    {
        std::chrono::seconds {DEFAULT_POLLING_INTERVAL_S}
    }; 
*/
    std::string mSetting{"undefined setting"};
//    int mMaximumConsecutiveErrors{5};
    bool mHasFile{false};
};

/// Constructor
FileMonitorOptions::FileMonitorOptions() :
    pImpl(std::make_unique<FileMonitorOptionsImpl> ())
{
}

/// Copy constructor
FileMonitorOptions::FileMonitorOptions(
    const FileMonitorOptions &options) 
{
    *this = options;
}

/// Move constructor
FileMonitorOptions::FileMonitorOptions(
    FileMonitorOptions &&options) noexcept
{
    *this = std::move(options);
}

/// Copy assignment
FileMonitorOptions& 
FileMonitorOptions::operator=(const FileMonitorOptions &options)
{
    if (&options == this){return *this;}
    pImpl = std::make_unique<FileMonitorOptionsImpl> (*options.pImpl);
    return *this;
}

/// Move assignment
FileMonitorOptions&
FileMonitorOptions::operator=(FileMonitorOptions &&options) noexcept
{
    if (&options == this){return *this;}
    pImpl = std::move(options.pImpl);
    return *this;
}

/// Destructor
FileMonitorOptions::~FileMonitorOptions() = default;

/// File to poll
void FileMonitorOptions::setFile(const std::filesystem::path &path)
{
    if (!std::filesystem::exists(path))
    {
        throw std::invalid_argument(std::string{path} + " does not exist");
    }
    pImpl->mFile = path;
    pImpl->mHasFile = true;
}

std::filesystem::path FileMonitorOptions::getFile() const
{
    if (!hasFile())
    {
        throw std::runtime_error("File to poll was not set");
    }
    return pImpl->mFile;
}

bool FileMonitorOptions::hasFile() const noexcept
{
    return pImpl->mHasFile;
}

/*
/// The polling interval
void FileMonitorOptions::setPollingInterval(
    const std::chrono::milliseconds &interval)
{
    if (interval <= std::chrono::milliseconds {0})
    {
        throw std::invalid_argument("Polling interval must be positive");
    }
    pImpl->mPollingInterval = interval;
}

std::chrono::milliseconds 
FileMonitorOptions::getPollingInterval() const noexcept 
{
    return pImpl->mPollingInterval;
}
*/

/// Setting
void FileMonitorOptions::setSetting(const std::string &setting)
{
    pImpl->mSetting = setting;
}

std::string FileMonitorOptions::getSetting() const
{
    return pImpl->mSetting;
}

/*
/// Maximum consecutive errors 
void FileMonitorOptions::setMaximumConsecutiveErrors(
    const int maxErrors)
{
    pImpl->mMaximumConsecutiveErrors = maxErrors;
}

int FileMonitorOptions::getMaximumConsecutiveErrors() const noexcept
{
    return pImpl->mMaximumConsecutiveErrors;
}
*/
