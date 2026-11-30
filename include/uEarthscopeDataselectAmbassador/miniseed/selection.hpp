#ifndef UEARTHSCOPE_DATASELECT_AMBASSADOR_MINISEED_SELECTION_HPP
#define UEARTHSCOPE_DATASELECT_AMBASSADOR_MINISEED_SELECTION_HPP
#include <chrono>
#include <string>
namespace UEarthscopeDataselectAmbassador::MiniSEED
{

/// @brief Defines a record selection by its network, station, channel,
///        and location code.
/// @copyright Copyright Ben Baker (University of Utah) distributed under the
///            MIT NO AI license.
class Selection
{
public:
    /// @brief Constructor.
    Selection();
    /// @brief Copy constructor.
    Selection(const Selection &selection);
    /// @brief Move constructor.
    Selection(Selection &&selection) noexcept;
    /// @brief Constructs the selection from a message.
    /// @note This is defined for UEarthscopeDataselectAmbassadorAPI::V1::StreamRequest
    template<typename U> Selection(const U &message);

    /// @brief Sets the network code - e.g., UU.
    void setNetwork(const std::string &network);
    /// @result The network code.
    /// @throws std::invalid_argument if \c hasNetwork() is false.
    [[nodiscard]] std::string getNetwork() const;
    /// @result True indicates that the network was set.
    [[nodiscard]] bool hasNetwork() const noexcept;

    /// @brief Sets the station name - e.g., CTU.
    void setStation(const std::string &station);
    /// @result The staiton name.
    /// @throws std::invalid_argument if \c hasStation() is false.
    [[nodiscard]] std::string getStation() const;
    /// @result True indicates that the station was set.
    [[nodiscard]] bool hasStation() const noexcept;

    /// @brief Sets the network code - e.g., EHZ.
    void setChannel(const std::string &channel);
    /// @result The channel code.
    /// @throws std::invalid_argument if \c hasChannel() is false.
    [[nodiscard]] std::string getChannel() const;
    /// @result True indicates that the channel was set.
    [[nodiscard]] bool hasChannel() const noexcept;

    /// @brief Sets the location code - e.g., 01.
    void setLocationCode(const std::string &location);
    /// @result The location code.
    /// @throws std::invalid_argument if \c hasLocationCode() is false.
    [[nodiscard]] std::string getLocationCode() const;
    /// @result True indicates that the location code was set.
    [[nodiscard]] bool hasLocationCode() const noexcept;

    /// @brief Sets the start and end time of the data to extract.
    void setStartAndEndTime(
        const std::pair<std::chrono::nanoseconds, std::chrono::nanoseconds> &startAndEndTime);
    /// @result The start and end time to extract.
    /// @note If this is std::nullopt then impute with NSTUNSET
    [[nodiscard]] std::optional< std::pair<std::chrono::nanoseconds, std::chrono::nanoseconds> >
        getStartAndEndTime() const noexcept;

    /// @brief Copy assignment.
    Selection& operator=(const Selection &selection);
    /// @brief Move assignment.
    Selection& operator=(Selection &&selection) noexcept;
    /// @brief Destructor.
    ~Selection();
private:
    class SelectionImpl;
    std::unique_ptr<SelectionImpl> pImpl;
};

/// @brief Defines a packet.
struct Packet
{
    enum class DataType
    {
        Text,
        Int32,
        Float32,
        Float64
    };
    std::vector<unsigned char> data;
    std::chrono::nanoseconds startTime{0};
    double samplingRate{0}; 
    int nSamples{0};
    DataType dataType{DataType::Int32};
};

/// @brief Extracts packets for a selectio from a miniSEED file.
/// @param[in] payload      The payload received from the cURL request.
/// @param[in] payloadSize  The size of the payload. 
std::vector<Packet> extract(unsigned char *payload, const int payloadSize,
                            const Selection &selection);

                             
}
#endif
