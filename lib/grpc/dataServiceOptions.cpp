#include <chrono>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include "uEarthscopeDataselectAmbassador/grpc/dataServiceOptions.hpp"

using namespace UEarthscopeDataselectAmbassador::GRPC;

class DataServiceOptions::DataServiceOptionsImpl
{
public:
    std::optional<std::string> mAccessToken{std::nullopt};
    int mMaximumStreamingResponseMessageSizeInBytes{4194304};
    std::optional<int> mMaximumRequestsPerSecond{std::nullopt};
    std::function<void (const std::string &, const std::chrono::nanoseconds &)> 
       mRouteDurationCallback
    {
        [](const std::string &, const std::chrono::nanoseconds &) {}
    };
}; 

/// Constructor
DataServiceOptions::DataServiceOptions() :
    pImpl(std::make_unique<DataServiceOptionsImpl> ())
{
}

/// Copy constructor
DataServiceOptions::DataServiceOptions(const DataServiceOptions &options)
{
    *this = options;
}

/// Move constructor
DataServiceOptions::DataServiceOptions(DataServiceOptions &&options) noexcept
{
    *this = std::move(options);
}

/// Copy assignment
DataServiceOptions& 
DataServiceOptions::operator=(const DataServiceOptions &options)
{
    if (&options == this){return *this;}
    pImpl = std::make_unique<DataServiceOptionsImpl> (*options.pImpl);
    return *this;
}

/// Move assignment
DataServiceOptions&
DataServiceOptions::operator=(DataServiceOptions &&options) noexcept
{
    if (&options == this){return *this;}
    pImpl = std::move(options.pImpl);
    return *this;
}

/// Destructor
DataServiceOptions::~DataServiceOptions() = default;

/// Max streaming message sizes
void DataServiceOptions::setMaximumStreamingResponseMessageSizeInBytes(
    int maxMessageSize)
{
    if (maxMessageSize < 131072 || maxMessageSize > 4194304)
    {   
        throw std::invalid_argument(
       "Max message streaming message size must be in range [131072, 4194304]");
    }   
    pImpl->mMaximumStreamingResponseMessageSizeInBytes = maxMessageSize;
}

int DataServiceOptions::getMaximumStreamingResponseMessageSizeInBytes()
const noexcept
{
    return pImpl->mMaximumStreamingResponseMessageSizeInBytes;
}

/// Rate limit
void DataServiceOptions::setMaximumRequestsPerSecond(
    const int maxRequests)
{
    if (maxRequests < 1)
    {
        throw std::invalid_argument("Max requests per second must be positive");
    }
    pImpl->mMaximumRequestsPerSecond = std::make_optional<int> (maxRequests);
}

std::optional<int> 
DataServiceOptions::getMaximumRequestsPerSecond() const noexcept
{
    return pImpl->mMaximumRequestsPerSecond;
}

/// Access token
void DataServiceOptions::setAccessToken(const std::string &token)
{
    if (token.empty()){throw std::invalid_argument("Token is empty");}
    pImpl->mAccessToken = std::make_optional<std::string> (token);
}

std::optional<std::string> DataServiceOptions::getAccessToken() const noexcept
{
    return pImpl->mAccessToken;
}

/// Route duration
void DataServiceOptions::setRouteDurationCallback(
    const std::function<void (const std::string &, const std::chrono::nanoseconds &)>
       &callback)
{
    if (!callback)
    {
        throw std::invalid_argument("Route duration callback is empty");
    }
    pImpl->mRouteDurationCallback = callback;
}

std::function<void (const std::string &, const std::chrono::nanoseconds &)> 
DataServiceOptions::getRouteDurationCallback() const noexcept
{
    return pImpl->mRouteDurationCallback;
}


