#ifndef UEARTHSCOPE_DATASELECT_AMBASSADOR_GRPC_DATA_SERVICE_OPTIONS_HPP
#define UEARTHSCOPE_DATASELECT_AMBASSADOR_GRPC_DATA_SERVICE_OPTIONS_HPP
#include <functional>
#include <memory>
#include <optional>
#include <string>
namespace UEarthscopeDataselectAmbassador::GRPC
{
/// @class DataService dataService.hpp
/// @brief Options defining the data service gRPC.
/// @copyright Ben Baker (University of Utah) distributed under the
///            MIT NO AI license.
class DataServiceOptions
{
public:
    /// @brief Constructor
    DataServiceOptions();
    /// @brief Copy constructor.
    DataServiceOptions(const DataServiceOptions &options);
    /// @brief Move constructor.
    DataServiceOptions(DataServiceOptions &&options) noexcept;

    /// @brief The maximum streaming message size in bytes.  If it appears we
    ///        will exceed this then the response stream will carry into a
    ///        subsequent message.
    /// @param[in] maxMessageSize  The max message size in bytes.
    /// @throws std::invalid_argument if this is not in the range [131072, 4194304].
    void setMaximumStreamingResponseMessageSizeInBytes(int maxMessageSize);
    /// @result The max streaming response message size in bytes.
    /// @note By default this is 4194304 bytes. 
    [[nodiscard]] int getMaximumStreamingResponseMessageSizeInBytes() const noexcept;

    /// @brief Sets the maximum requests per second.
    /// @throws std::invalid_argument if this is not positive.
    void setMaximumRequestsPerSecond(int maxRequestsPerSecond);
    /// @result The maximum number of requests per second.
    [[nodiscard]] std::optional<int> getMaximumRequestsPerSecond() const noexcept;

    /// @brief Sets the API access token.
    void setAccessToken(const std::string &token);
    /// @result The access token.
    /// @note Access tokens can only be used by gRPC if the server
    ///       certificate is set.
    [[nodiscard]] std::optional<std::string> getAccessToken() const noexcept;

    /// @brief Utility to set the route duration for this service.
    void setRouteDurationCallback(const std::function<void (const std::string &, const std::chrono::nanoseconds &)> &callback); 
    /// @result Utility that sets the route duration for this service.
    /// @note By default it does nothing.
    [[nodiscard]] std::function<void (const std::string &, const std::chrono::nanoseconds &)>
        getRouteDurationCallback() const noexcept; 

    /// @brief Destructor
    ~DataServiceOptions();
    /// @brief Copy assignment.
    DataServiceOptions& operator=(const DataServiceOptions &options);
    /// @brief Move assignment.
    DataServiceOptions& operator=(DataServiceOptions &&options) noexcept;
private:
    class DataServiceOptionsImpl;
    std::unique_ptr<DataServiceOptionsImpl> pImpl;
};
}
#endif
