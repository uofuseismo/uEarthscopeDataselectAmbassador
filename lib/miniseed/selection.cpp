#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <libmseed.h>
#include <google/protobuf/util/time_util.h>
#include <uEarthscopeDataselectAmbassadorAPI/v1/stream_identifier.pb.h>
#include <uEarthscopeDataselectAmbassadorAPI/v1/stream_request.pb.h>
#include "uEarthscopeDataselectAmbassador/miniseed/selection.hpp"

using namespace UEarthscopeDataselectAmbassador::MiniSEED;

namespace
{

enum class CodeType : std::uint8_t
{
    Network,
    Station,
    Location,
    Channel
};

[[nodiscard]] constexpr std::string_view toName(const CodeType type) noexcept
{
    if (type == ::CodeType::Network)
    {
        return "Network";
    }
    else if (type == ::CodeType::Station)
    {
        return "Station";
    }
    else if (type == ::CodeType::Channel)
    {
        return "Channel";
    }
    else if (type == ::CodeType::Location)
    {
        return "Location";
    }
    return "Unknown";
}

[[nodiscard]] constexpr size_t toMaxLength(const CodeType type) noexcept
{
    if (type == ::CodeType::Network)
    {
        return 8;
    }
    else if (type == ::CodeType::Station)
    {
        return 8;
    }
    else if (type == ::CodeType::Channel)
    {
        return 3;
    }
    else if (type == ::CodeType::Location)
    {
        return 8;
    }
    return 0;
}  

[[nodiscard]] constexpr bool isAllowedNetwork(const char c) noexcept
{
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

[[nodiscard]] constexpr bool isAllowedStation(const char c) noexcept
{
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
}

[[nodiscard]] constexpr bool isAllowedChannel(const char c) noexcept
{
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9');
}

[[nodiscard]] constexpr bool isAllowedLocation(const char c) noexcept
{
    return (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-';
}

std::string normalize(const std::string &item,
                      const ::CodeType type)
{
    std::string result;
    result.reserve(item.size());
    for (const auto c : item)
    {   
        result.push_back(
            static_cast<char> (std::toupper(static_cast<unsigned char> (c))));
    }   
    // Blank location codes are spelled "  " in miniseed SID generation
    if (type == ::CodeType::Location &&
        std::ranges::all_of(result, [](const char c){return c == ' ';}))
    {
        return "  ";
    }
    if (type == ::CodeType::Location &&
        (result == "--" ||
         std::ranges::all_of(result, [](const char c){return c == ' ';})))
    {
        return "  ";
    }
    if (result.empty())
    {   
        throw std::invalid_argument(
            std::format("{} code is empty", ::toName(type)));
    }   
    if (result.size() > ::toMaxLength(type))
    {   
        throw std::invalid_argument(
            std::format("{} code exceeds {} characters",
                        ::toName(type), ::toMaxLength(type)));
    }
    if (type == ::CodeType::Network)
    {
        if (!std::ranges::all_of(result, ::isAllowedNetwork))
        {
            throw std::invalid_argument("Network may only contain A-Z, 0-9");
        }
    }
    else if (type == ::CodeType::Station)
    {
        if (!std::ranges::all_of(result, ::isAllowedStation))
        {
            throw std::invalid_argument("Station may only contain A-Z, 0-9, -");
        }
    }   
    else if (type == ::CodeType::Channel)
    {
        if (!std::ranges::all_of(result, ::isAllowedChannel))
        {
            throw std::invalid_argument("Channel may only contain A-Z, 0-9");
        }
        if (result.size() != 3)
        {
            throw std::invalid_argument("Channel code must be length 3");
        }
    }   
    else if (type == ::CodeType::Location)
    {
        if (!std::ranges::all_of(result, ::isAllowedLocation))
        {   
            throw std::invalid_argument(
                "Location code may only contain A-Z, 0-9, or -");
        }
    }
    else
    {
        throw std::runtime_error("Unhandled code");
    }
    return result;
}

}

class Selection::SelectionImpl
{
public:
    std::string mNetwork;
    std::string mStation;
    std::string mChannel;
    std::string mLocationCode;
    std::optional<std::pair<std::chrono::nanoseconds, std::chrono::nanoseconds>>
        mStartAndEndTime{std::nullopt};
};

/// Constructor
Selection::Selection() :
    pImpl(std::make_unique<SelectionImpl> ())
{
}

/// Copy constructor
Selection::Selection(const Selection &selection)
{
    *this = selection;
}

/// Move constructor
Selection::Selection(Selection &&selection) noexcept
{
    *this = std::move(selection);
}

/// Construct from message
template<>
Selection::Selection
(
    const UEarthscopeDataselectAmbassadorAPI::V1::StreamRequest &request
) :
    pImpl(std::make_unique<SelectionImpl> ())    
{
    if (!request.has_stream_identifier())
    {
        throw std::invalid_argument("Stream request not set");
    }
    const auto &identifier = request.stream_identifier();
    if (!identifier.has_network())
    {
        throw std::invalid_argument("Network not set");
    }
    setNetwork(identifier.network());
    if (!identifier.has_station())
    {
        throw std::invalid_argument("Station not set");
    }
    setStation(identifier.station());
    if (!identifier.has_channel())
    {
        throw std::invalid_argument("Channel not set");
    }
    setChannel(identifier.channel());
    if (identifier.has_location_code())
    {
        setLocationCode(identifier.location_code());
    }
    else
    {
        setLocationCode("");
    }
    if (!request.has_start_time())
    {
        throw std::invalid_argument("Start time not set");
    }
    if (!request.has_end_time())
    {
        throw std::invalid_argument("End time not set");
    }
    using google::protobuf::util::TimeUtil;
    auto startTimeNS = TimeUtil::TimestampToNanoseconds(request.start_time());
    auto endTimeNS = TimeUtil::TimestampToNanoseconds(request.end_time());
    setStartAndEndTime(std::pair {std::chrono::nanoseconds {startTimeNS},
                                  std::chrono::nanoseconds {endTimeNS}} );
}

/// Copy assignment
Selection& Selection::operator=(const Selection &selection)
{
    if (&selection == this){return *this;}
    pImpl = std::make_unique<SelectionImpl> (*selection.pImpl);
    return *this;
}

/// Move assignment
Selection& Selection::operator=(Selection &&selection) noexcept
{
    if (&selection == this){return *this;}
    pImpl = std::move(selection.pImpl);
    return *this;
}

/// Network
void Selection::setNetwork(const std::string &network)
{
    pImpl->mNetwork = ::normalize(network, ::CodeType::Network); 
}

std::string Selection::getNetwork() const
{
    if (!hasNetwork())
    {
        throw std::runtime_error("Network not set");
    }
    return pImpl->mNetwork;
}

bool Selection::hasNetwork() const noexcept
{
    return !pImpl->mNetwork.empty();
}

/// Station
void Selection::setStation(const std::string &station)
{
    pImpl->mStation = ::normalize(station, ::CodeType::Station); 
}

std::string Selection::getStation() const
{
    if (!hasStation())
    {
        throw std::runtime_error("Station not set");
    }   
    return pImpl->mStation;
}

bool Selection::hasStation() const noexcept
{
    return !pImpl->mStation.empty();
}

/// Channel
void Selection::setChannel(const std::string &channel)
{
    pImpl->mChannel = ::normalize(channel, ::CodeType::Channel); 
}

std::string Selection::getChannel() const
{
    if (!hasChannel())
    {
        throw std::runtime_error("Channel not set");
    }   
    return pImpl->mChannel;
}

bool Selection::hasChannel() const noexcept
{
    return !pImpl->mChannel.empty();
}

/// Location
void Selection::setLocationCode(const std::string &location)
{
    pImpl->mLocationCode = ::normalize(location, ::CodeType::Location); 
}

std::string Selection::getLocationCode() const
{
    if (!hasLocationCode())
    {
        throw std::runtime_error("Location code not set");
    }   
    return pImpl->mLocationCode;
}

bool Selection::hasLocationCode() const noexcept
{
    return !pImpl->mLocationCode.empty();
}

/// Start and end time
void Selection::setStartAndEndTime(
    const std::pair<std::chrono::nanoseconds, std::chrono::nanoseconds> &startAndEndTime)
{
    if (startAndEndTime.second < startAndEndTime.first)
    {
        throw std::invalid_argument("End time cannot be less than start time");
    }
    pImpl->mStartAndEndTime
        = std::make_optional
          <
             std::pair<std::chrono::nanoseconds, std::chrono::nanoseconds>
          > (startAndEndTime);
}

std::optional< std::pair<std::chrono::nanoseconds, std::chrono::nanoseconds> >
Selection::getStartAndEndTime() const noexcept
{
    return pImpl->mStartAndEndTime; 
}

std::string Selection::toSourceIdentifier() const
{

    auto network      = getNetwork();
    auto station      = getStation();
    auto channel      = getChannel();
    auto locationCode = getLocationCode();
    constexpr uint16_t nslc2sidFlags{0};
    std::array<char, LM_SIDLEN> sid;
    std::fill(sid.begin(), sid.end(), '\0');
    auto resultLength
        = ms_nslc2sid(sid.data(), sid.size(),
                      nslc2sidFlags,
                      network.data(),
                      station.data(),
                      locationCode.data(),
                      channel.data());
    if (resultLength < 0)
    {   
        throw std::runtime_error("Failed to generate SID");
    }   
    std::string result;
    result.resize(resultLength);
    std::copy(sid.begin(), sid.begin() + resultLength, result.data());
    return result;
}

/// Destructor
Selection::~Selection() = default;
