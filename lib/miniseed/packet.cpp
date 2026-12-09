#include <algorithm>
#include <bit>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <expected>
#include <memory>
#include <stdexcept>
#include <string>
#include <type_traits>
#include <tuple>
#include <utility>
#include <vector>
#include <google/protobuf/util/time_util.h>
#include <libmseed.h>
#include <uEarthscopeDataselectAmbassadorAPI/v1/packet.pb.h>
#include <uEarthscopeDataselectAmbassadorAPI/v1/data_type.pb.h>
#include "uEarthscopeDataselectAmbassador/miniseed/packet.hpp"
#include "uEarthscopeDataselectAmbassador/miniseed/selection.hpp"

using namespace UEarthscopeDataselectAmbassador::MiniSEED;

namespace
{

UEarthscopeDataselectAmbassadorAPI::V1::DataType 
toDataType(const Packet::DataType dataType)
{
    namespace UAPI = UEarthscopeDataselectAmbassadorAPI::V1;
    if (dataType == Packet::DataType::Int32)
    {
        return UAPI::DataType::DATA_TYPE_INTEGER_32;
    }
    else if (dataType == Packet::DataType::Float32)
    {
        return UAPI::DataType::DATA_TYPE_FLOAT_32;
    }
    else if (dataType == Packet::DataType::Float64)
    {
        return UAPI::DataType::DATA_TYPE_FLOAT_64;
    }   
    else if (dataType == Packet::DataType::Text)
    {
        return UAPI::DataType::DATA_TYPE_TEXT;
    }
    throw std::runtime_error("Unahndled data type");
}

template<typename T>
std::string
pack(const T *data, const int nSamples)
{
    std::string result;
    if (nSamples < 1){return result;}
    const auto nBytes = static_cast<size_t> (nSamples)*sizeof(T);
    result.resize(nBytes);
    if (std::endian::native == std::endian::little)
    {
        std::memcpy(result.data(), data, nBytes);
    }
    else
    {
        static_assert(std::is_arithmetic_v<T>);
        using Bits = std::conditional_t<sizeof(T) == 4,
                                        std::uint32_t,
                                        std::uint64_t>;
        static_assert(sizeof(Bits) == sizeof(T));
        for (int i = 0; i < nSamples; ++i)
        {
            const auto swapped = std::byteswap(std::bit_cast<Bits>(data[i]));
            std::memcpy(result.data() + i*sizeof(T), &swapped, sizeof(T));
        }
    }
    return result;
}

}

class Packet::PacketImpl
{
public:
    std::string mData;
    std::chrono::nanoseconds mStartTime{0};
    std::chrono::nanoseconds mEndTime{0};
    double mSamplingRate{0};
    int mSamples{0};
    DataType mDataType;
};

/// From a miniseed record 
Packet::Packet(const MS3Record &miniSEEDRecord) :
    pImpl(std::make_unique<PacketImpl> ())
{
    const auto nSamples = static_cast<int> (miniSEEDRecord.numsamples);
    pImpl->mStartTime = std::chrono::nanoseconds {miniSEEDRecord.starttime};
    pImpl->mSamplingRate = miniSEEDRecord.samprate;
    pImpl->mSamples = nSamples;
    pImpl->mEndTime = pImpl->mStartTime;
/*
    const auto endTime = msr3_endtime(&miniSEEDRecord);
    if (endTime == NSTERROR)
    {
        throw std::runtime_error("Failed to generate end time");
    }
    pImpl->mEndTime = std::chrono::nanoseconds {endTime};
*/
    // Data
    if (miniSEEDRecord.sampletype == 'i')
    {   
        pImpl->mDataType = Packet::DataType::Int32;
        const auto data
            = reinterpret_cast<const int32_t *> (miniSEEDRecord.datasamples);
        pImpl->mData = ::pack(data, nSamples);
    }   
    else if (miniSEEDRecord.sampletype == 'f')
    {   
        pImpl->mDataType = Packet::DataType::Float32;
        const auto data
            = reinterpret_cast<const float *> (miniSEEDRecord.datasamples);
        pImpl->mData = ::pack(data, nSamples);
    }   
    else if (miniSEEDRecord.sampletype == 'd')
    {   
        pImpl->mDataType = Packet::DataType::Float64;
        const auto data
            = reinterpret_cast<const double *> (miniSEEDRecord.datasamples);
        pImpl->mData = ::pack(data, nSamples);
    }   
    else if (miniSEEDRecord.sampletype == 't')
    {   
        pImpl->mDataType = Packet::DataType::Text;
        const auto data
            = reinterpret_cast<const char *> (miniSEEDRecord.datasamples);
        pImpl->mData.resize(nSamples);
        std::copy(data, data + nSamples, pImpl->mData.data());
    }
    else
    {
        throw std::runtime_error("Unhandled packet type "
                               + std::string{miniSEEDRecord.sampletype});
    }
}

/// Copy constructor
Packet::Packet(const Packet &packet)
{
    *this = packet;
}

/// Move constructor
Packet::Packet(Packet &&packet) noexcept
{
    *this = std::move(packet);
}

/// Copy assignment
Packet &Packet::operator=(const Packet &packet)
{
    if (&packet == this){return *this;}
    pImpl = std::make_unique<PacketImpl> (*packet.pImpl);
    return *this;
}

/// Move assignment
Packet &Packet::operator=(Packet &&packet) noexcept
{
    if (&packet == this){return *this;}
    pImpl = std::move(packet.pImpl);
    return *this;
}

/// Destructor
Packet::~Packet() = default;

/// Start time
std::chrono::nanoseconds Packet::startTime() const noexcept
{
    return pImpl->mStartTime;
}

/// End time
/*
std::chrono::nanoseconds Packet::endTime() const noexcept
{
    return pImpl->mEndTime;
}
*/

/// Sampling rate
double Packet::samplingRate() const noexcept
{
    return pImpl->mSamplingRate;
}

/// Data type
Packet::DataType Packet::dataType() const noexcept
{
    return pImpl->mDataType;
}

template<>  
UEarthscopeDataselectAmbassadorAPI::V1::Packet 
Packet::moveToMessage()
{
    namespace UAPI = UEarthscopeDataselectAmbassadorAPI::V1;
    UAPI::Packet result;
    *result.mutable_start_time() 
        = google::protobuf::util::TimeUtil::NanosecondsToTimestamp(
             pImpl->mStartTime.count());
    result.set_sampling_rate(pImpl->mSamplingRate);
    result.set_number_of_samples(pImpl->mSamples);
    result.set_data(std::move(pImpl->mData));
    result.set_data_type(::toDataType(pImpl->mDataType));
    return result;
}

template<>  
UEarthscopeDataselectAmbassadorAPI::V1::Packet 
Packet::toMessage() const
{   
    namespace UAPI = UEarthscopeDataselectAmbassadorAPI::V1;
    UAPI::Packet result;
    *result.mutable_start_time() 
        = google::protobuf::util::TimeUtil::NanosecondsToTimestamp(
             pImpl->mStartTime.count());
    result.set_sampling_rate(pImpl->mSamplingRate);
    result.set_number_of_samples(pImpl->mSamples);
    result.set_data(pImpl->mData);
    result.set_data_type(::toDataType(pImpl->mDataType));
    return result;
}

std::expected<Packet::Extraction, Packet::ExtractError>
Packet::extract(const std::string &payload,
                const Selection &selection)
{
    if (payload.empty())
    {
        return std::unexpected(ExtractError::NoData);
    }
    std::vector<Packet> packets;

    std::string sid;
    try
    {
        sid = selection.toSourceIdentifier();
    }
    catch (...)
    {
        return std::unexpected(ExtractError::InvalidSelection);
    }

    // Prepare the selections
    nstime_t startTime{NSTUNSET};
    nstime_t endTime{NSTUNSET};
    auto startAndEndTime = selection.getStartAndEndTime();
    if (startAndEndTime)
    {
        startTime = static_cast<nstime_t> (startAndEndTime->first.count());
        endTime = static_cast<nstime_t> (startAndEndTime->second.count());
    }
    constexpr uint8_t publicationVersion{0}; // Any
    struct SelectionsDeleter
    {
        void operator()(MS3Selections *selections) const noexcept
        {
            ms3_freeselections(selections);
        }
    };
    using SelectionsPointer = std::unique_ptr<MS3Selections, SelectionsDeleter>;

    MS3Selections *rawSelections{nullptr};
    if (ms3_addselect(&rawSelections, sid.c_str(),
                      startTime, endTime, publicationVersion) < 0)
    {
        ms3_freeselections(rawSelections);   // safe on nullptr
        return std::unexpected(ExtractError::MiniSEEDError);
    }
    const SelectionsPointer selections{rawSelections};
    rawSelections = nullptr; // the unique_ptr owns it now

    // Prepare the miniseed record
    struct RecordDeleter
    {
        void operator()(MS3Record *record) const noexcept
        {
            msr3_free(&record); // takes MS3Record**, so free a local copy
        }
    };
    using RecordPointer = std::unique_ptr<MS3Record, RecordDeleter>;
    RecordPointer miniSEEDRecord{msr3_init(nullptr)};
    if (!miniSEEDRecord){return std::unexpected(ExtractError::MiniSEEDError);}

    auto buffer = reinterpret_cast<const char *> (payload.data());
    auto bufferLength = static_cast<uint64_t> (payload.size());
    uint64_t offset{0};
    bool payloadTruncated{false};
    // Iterate through the consumed buffer
    while (bufferLength - offset >= MINRECLEN)
    {   
        // Defer unpacking data
        constexpr uint32_t parseFlags{MSF_ATENDOFFILE | MSF_VALIDATECRC};
        constexpr int8_t verbose{0};
        // Convert every packet in the buffer
        MS3Record *rawRecord{miniSEEDRecord.get()};
        auto parseValue
            = msr3_parse_next(buffer, bufferLength, &offset,
                              &rawRecord, parseFlags, verbose);
        // Defensive: libmseed swapped the pointer
        if (rawRecord != miniSEEDRecord.get())
        {
            // Old pointer has been freed or replaced by libmseed
            std::ignore = miniSEEDRecord.release();
            miniSEEDRecord.reset(rawRecord);
        }
        // Classify result
        if (parseValue == 0)
        {
            // Is the selection we're looking for?
            if (ms3_matchselect(selections.get(),
                                miniSEEDRecord->sid,
                                miniSEEDRecord->starttime,
                                msr3_endtime(miniSEEDRecord.get()),
                                miniSEEDRecord->pubversion,
                                nullptr) != nullptr)
            {
                // Unpack it
                if (msr3_unpack_data(miniSEEDRecord.get(), verbose) !=
                                     miniSEEDRecord->samplecnt)
                {
                    return std::unexpected(ExtractError::MiniSEEDError);
                }
                try
                {
                    Packet packet{*miniSEEDRecord};
                    packets.push_back(std::move(packet));
                }
                catch (...)
                {
                    return std::unexpected(ExtractError::InvalidPacket);
                }
            }
            // Hit or miss move forward
            offset = offset + miniSEEDRecord->reclen;
        }
        else if (parseValue > 0)
        {
            payloadTruncated = true;
            break;
        }
        else //if (parsevalue < 0)
        {
            return std::unexpected(ExtractError::MiniSEEDError);
        }
    }
    // Indicative of a truncated record
    if (offset < bufferLength){payloadTruncated = true;}
    // Nothing found
    if (packets.empty())
    {
        if (payloadTruncated)
        {
            return std::unexpected(ExtractError::TruncatedRecord);
        }
        return std::unexpected(ExtractError::NoData);
    }
    // Stable sort preserves the file order of records with equal start times 
    std::stable_sort(packets.begin(), packets.end(),
                     [](const auto &lhs, const auto &rhs)
                     {
                         return lhs.startTime() < rhs.startTime();
                     });
    return Packet::Extraction{std::move(packets), payloadTruncated};
}

bool Packet::isComplete(const std::string &payload) noexcept
{
    if (payload.empty()){return false;}
    // NOLINTNEXTLINE(misc-const-correctness)
    MS3Record *record = msr3_init(nullptr);
    if (record == nullptr){return false;}
    const auto *buffer = payload.data();
    const auto bufferLength = static_cast<uint64_t> (payload.size());
    uint64_t offset{0};
    bool complete{true};
    while (offset < bufferLength)
    {
        // A tail too short to be a record means the last one was cut
        if (bufferLength - offset < MINRECLEN){complete = false; break;}
        constexpr uint32_t parseFlags{MSF_ATENDOFFILE | MSF_VALIDATECRC};
        constexpr int8_t verbose{0};
        if (msr3_parse_next(buffer, bufferLength, &offset,
                            &record, parseFlags, verbose) != 0)
        {
            complete = false; // > 0 is cut short, < 0 is corrupt
            break;
        }
        offset = offset + record->reclen;
    }
    msr3_free(&record);
    return complete;
}
