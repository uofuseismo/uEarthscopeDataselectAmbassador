#ifndef UEARTHSCOPE_DATASELECT_AMBASSADOR_MINISEED_PACKET_HPP
#define UEARTHSCOPE_DATASELECT_AMBASSADOR_MINISEED_PACKET_HPP
#include <chrono>
#include <vector>
#include <libmseed.h>

namespace UEarthscopeDataselectAmbassador::MiniSEED
{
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

    Packet() = delete;
    Packet(const Packet &packet);
    Packet(Packet &&packet) noexcept;
    explicit Packet(const MS3Record &miniSEEDRecord);

    Packet& operator=(const Packet &packet);
    Packet& operator=(Packet &&packet) noexcept;
    ~Packet();

    /// @result Converts this class to a message.
    /// @note This is implemented for UEarthscopeDataselectAmbassadorAPI::V1::Packet.
    template<typename T> 
    [[nodiscard]] T toMessage() const;
    /// @result Converts this class to a message.
    /// @note It is unsafe to use this class again after calling this.
    /// @note This is implemented for UEarthscopeDataselectAmbassadorAPI::V1::Packet.
    template<typename T>
    [[nodiscard]] T moveToMessage();


private:
    class PacketImpl;
    std::unique_ptr<PacketImpl> pImpl;
};
}
#endif
