#include <algorithm>
#include <bit>
#include <chrono>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <google/protobuf/util/time_util.h>
#include <libmseed.h>
#include <uEarthscopeDataselectAmbassadorAPI/v1/packet.pb.h>
#include <uEarthscopeDataselectAmbassadorAPI/v1/data_type.pb.h>
#include "uEarthscopeDataselectAmbassador/miniseed/packet.hpp"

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
pack(const T *data, const int nSamples, const bool swapBytes)
{
    constexpr auto dataTypeSize = sizeof(T);
    std::string result;
    if (nSamples < 1){return result;}
    result.resize(dataTypeSize*nSamples);
    union CharacterValueUnion
    {   
        unsigned char cArray[dataTypeSize];
        T value;
    };  
    CharacterValueUnion cvUnion;
    if (!swapBytes)
    {   
        for (int i = 0; i < nSamples; ++i)
        {
            cvUnion.value = data[i];
            std::copy(cvUnion.cArray, cvUnion.cArray + dataTypeSize,
                      result.data() + dataTypeSize*i);
        }
    }   
    else
    {   
        for (int i = 0; i < nSamples; ++i)
        {
            cvUnion.value = data[i];
            std::reverse_copy(cvUnion.cArray, cvUnion.cArray + dataTypeSize,
                              result.data() + dataTypeSize*i);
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
    double mSamplingRate{0};
    int mSamples{0};
    DataType mDataType;
};

/// From a miniseed record 
Packet::Packet(const MS3Record &miniSEEDRecord) :
    pImpl(std::make_unique<PacketImpl> ())
{
    const bool swapBytes
    {   
        std::endian::native == std::endian::little ? false : true
    };
    const auto nSamples = static_cast<int> (miniSEEDRecord.samplecnt);
    pImpl->mStartTime = std::chrono::nanoseconds {miniSEEDRecord.starttime};
    pImpl->mSamplingRate = miniSEEDRecord.samprate;
    pImpl->mSamples = nSamples;
    if (miniSEEDRecord.sampletype == 'i')
    {   
        pImpl->mDataType = Packet::DataType::Int32;
        const auto data
            = reinterpret_cast<const int *> (miniSEEDRecord.datasamples);
        pImpl->mData = ::pack(data, nSamples, swapBytes);
    }   
    else if (miniSEEDRecord.sampletype == 'f')
    {   
        pImpl->mDataType = Packet::DataType::Float32;
        const auto data
            = reinterpret_cast<const float *> (miniSEEDRecord.datasamples);
        pImpl->mData = ::pack(data, nSamples, swapBytes);
    }   
    else if (miniSEEDRecord.sampletype == 'd')
    {   
        pImpl->mDataType = Packet::DataType::Float64;
        const auto data
            = reinterpret_cast<const double *> (miniSEEDRecord.datasamples);
        pImpl->mData = ::pack(data, nSamples, swapBytes);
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
                               + std::to_string(miniSEEDRecord.sampletype));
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


