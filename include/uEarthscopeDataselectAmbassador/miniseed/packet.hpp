#ifndef UEARTHSCOPE_DATASELECT_AMBASSADOR_MINISEED_PACKET_HPP
#define UEARTHSCOPE_DATASELECT_AMBASSADOR_MINISEED_PACKET_HPP
#include <chrono>
#include <expected>
#include <memory>
#include <string>
#include <vector>
//#include <libmseed.h>

struct MS3Record;

namespace UEarthscopeDataselectAmbassador::MiniSEED
{
 class Selection;
}

namespace UEarthscopeDataselectAmbassador::MiniSEED
{
/// @class Packet packet.hpp
/// @brief An intermediate container for the data in a packet.
/// @copyright Ben Baker (University of Utah) distributed under the
///            MIT NO AI license.
class Packet
{
public:
    /// @brief Defines the underlying data type.
    enum class DataType
    {   
        Text,
        Int32,
        Float32,
        Float64
    };  

    enum class ExtractError
    {
        InvalidSelection, /*!< The selection is invalid. */
        InvalidPayload,   /*!< The payload is null. */
        InvalidPacket,    /*!< An error occurred when creating the packet. */
        TruncatedRecord,  /*!< While unpacking the data there was a truncated
                               record.  This likely indicates a problem in
                               data transmission. */
        MiniSEEDError,    /*!< MiniSEED error detected. */
        NoData            /*!< No data matches the selection. */
    };

    struct Extraction
    {
        std::vector<Packet> packets;
        bool payloadTruncated{false};
    };
public:
    /// @brief Copy constructor.
    Packet(const Packet &packet);
    /// @brief Move constructor.
    Packet(Packet &&packet) noexcept;

    /// @result The sampling rate in Hz.
    [[nodiscard]] double samplingRate() const noexcept;
    /// @result The UTC time of the first sample in nanoseconds since
    ///         the epoch (Jan 1 1970).
    [[nodiscard]] std::chrono::nanoseconds startTime() const noexcept;
    /// @result The UTC time of the last sample in nanoseconds since
    ///         the epoch (Jan 1 1970).
    //[[nodiscard]] std::chrono::nanoseconds endTime() const noexcept;
    /// @result The data type.
    [[nodiscard]] DataType dataType() const noexcept; 
 
    /// @result Converts this class to a message.
    /// @note This is implemented for UEarthscopeDataselectAmbassadorAPI::V1::Packet.
    template<typename T> 
    [[nodiscard]] T toMessage() const;
    /// @result Converts this class to a message.
    /// @note It is unsafe to use this class again after calling this.
    /// @note This is implemented for UEarthscopeDataselectAmbassadorAPI::V1::Packet.
    template<typename T>
    [[nodiscard]] T moveToMessage();

    /// @brief Extracts the packets corresponding to this selection.
    [[nodiscard]] static auto extract(const std::string &payload,
                                      const Selection &selection) -> std::expected<Extraction, ExtractError>;

    /// @result True if the payload is a whole number of valid miniSEED records.
    /// @note An empty payload is not complete.
    /// @note This is relatively quick to run as only headers are
    ///       scrutinized and no data is unpacked .
    [[nodiscard]] static bool isComplete(const std::string &payload) noexcept;

    /// @brief Destructor.
    ~Packet();
    /// @brief Copy assignment.
    Packet& operator=(const Packet &packet);
    /// @brief Move assignment.
    Packet& operator=(Packet &&packet) noexcept;
    Packet() = delete;
protected:
    /// @brief Construct from a miniseed record.
    explicit Packet(const MS3Record &miniSEEDRecord);
private:
    class PacketImpl;
    std::unique_ptr<PacketImpl> pImpl;
};
}
#endif
