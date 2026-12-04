#include <chrono>
#include <filesystem>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <boost/property_tree/ptree.hpp>
#include <boost/property_tree/ptree_fwd.hpp>
#include <boost/property_tree/ini_parser.hpp>
#include "uEarthscopeDataselectAmbassador/requestQueueOptions.hpp"

using namespace UEarthscopeDataselectAmbassador;

namespace
{
constexpr int REQUEST_TIMEOUT_S{30};
}

class RequestQueueOptions::RequestQueueOptionsImpl
{
public:
    int mMaximumRequestsInFlight{8};
    int mMaximumNumberOfRequests{120};
    std::chrono::milliseconds mRequestTimeOut
    {
        std::chrono::seconds {REQUEST_TIMEOUT_S}
    };
};

/// Constructor
RequestQueueOptions::RequestQueueOptions() :
    pImpl(std::make_unique<RequestQueueOptionsImpl> ())
{
}

/// Copy constructor
RequestQueueOptions::RequestQueueOptions(
    const RequestQueueOptions &options)
{
    *this = options;
}

/// Move constructor
RequestQueueOptions::RequestQueueOptions(
    RequestQueueOptions &&options) noexcept
{
    *this = std::move(options);
}

/// Copy assignment
RequestQueueOptions& 
RequestQueueOptions::operator=(const RequestQueueOptions &options)
{
    if (&options == this){return *this;}
    pImpl = std::make_unique<RequestQueueOptionsImpl> (*options.pImpl);
    return *this;
}

/// Move assignment
RequestQueueOptions&
RequestQueueOptions::operator=(RequestQueueOptions &&options) noexcept
{
    if (&options == this){return *this;}
    pImpl = std::move(options.pImpl);
    return *this;
}

/// Destructor
RequestQueueOptions::~RequestQueueOptions() = default;

/// Max requests
void RequestQueueOptions::setMaximumNumberOfRequests(int maxRequests)
{
    if (maxRequests < 1 || maxRequests > 8192)
    {
        throw std::invalid_argument("Max requests must be in range [1, 8192]");
    }
    pImpl->mMaximumNumberOfRequests = maxRequests;
}

int RequestQueueOptions::getMaximumNumberOfRequests() const noexcept
{
    return pImpl->mMaximumNumberOfRequests;
}

/// Max requests in flight
void RequestQueueOptions::setMaximumNumberOfRequestsInFlight(
    int maxRequestsInFlight)
{
    if (maxRequestsInFlight < 1 || maxRequestsInFlight > 8)
    {
        throw std::invalid_argument(
            "Max requests in flight must be in range [1,8]");
    }
    pImpl->mMaximumRequestsInFlight = maxRequestsInFlight;
}

int RequestQueueOptions::getMaximumNumberOfRequestsInFlight() const noexcept
{
    return pImpl->mMaximumRequestsInFlight;
}

/// Duration
void RequestQueueOptions::setQueuedRequestExpiration(
    const std::chrono::milliseconds &duration)
{
    if (duration < std::chrono::milliseconds {0})
    {
        throw std::invalid_argument("Duration cannot be negative");
    }
    pImpl->mRequestTimeOut = duration;
}

std::chrono::milliseconds 
RequestQueueOptions::getQueuedRequestExpiration() const noexcept
{
    return pImpl->mRequestTimeOut;
}

/// From ini file
RequestQueueOptions
RequestQueueOptions::fromInitializationFile(
    const std::filesystem::path &iniFile,
    const std::string &sectionIn)
{
    if (!std::filesystem::exists(iniFile))
    {
        throw std::invalid_argument(
           std::string {iniFile}.append(" does not exist"));
    }
    boost::property_tree::ptree propertyTree;
    boost::property_tree::ini_parser::read_ini(iniFile, propertyTree);

    RequestQueueOptions options;
    auto section = sectionIn;
    if (section.empty()){section = "EarthscopeRequestQueue";}
    if (section.back() != '.'){section.append(".");}

    // Request time out
    auto requestTimeOut
        = propertyTree.get<int>
          (section + "queuedRequestExpirationInSeconds",
           REQUEST_TIMEOUT_S);
    options.setQueuedRequestExpiration(std::chrono::seconds {requestTimeOut});

    // Max requests in flight
    auto maxRequestsInFlight
        = propertyTree.get<int>
          (section + "maximumNumberOfRequestsInFlight",
           options.getMaximumNumberOfRequestsInFlight());
    options.setMaximumNumberOfRequestsInFlight(maxRequestsInFlight);

    // Max requests
    auto maxRequests
        = propertyTree.get<int>
          (section + "maximumNumberOfRequests",
           options.getMaximumNumberOfRequests());
    options.setMaximumNumberOfRequests(maxRequests);

    return options;
}
