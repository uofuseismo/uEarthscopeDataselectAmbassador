#ifndef UEARTHSCOPE_DATASELECT_AMBASSADOR_EARTHSCOPE_CLIENT_OPTIONS_HPP
#define UEARTHSCOPE_DATASELECT_AMBASSADOR_EARTHSCOPE_CLIENT_OPTIONS_HPP
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <utility>
namespace UEarthscopeDataselectAmbassador
{
 class FileMonitorOptions;
}
namespace UEarthscopeDataselectAmbassador
{
/// @class EarthscopeClientOptions
/// @brief Defines the options for cURL'ing Earthscope's dataselect API.
/// @copyright Ben Baker (University of Utah) distributed under the
///            MIT NO AI license.
class EarthscopeClientOptions
{
public:
    /// @brief Constructor.
    EarthscopeClientOptions();
    /// @brief Copy constructor.
    EarthscopeClientOptions(const EarthscopeClientOptions &options);
    /// @brief Move constructor.
    EarthscopeClientOptions(EarthscopeClientOptions &&options) noexcept;

    /// @brief Sets the access token from a file so that another process
    ///        can refresh it.
    /// @throws std::invalid_argument if the file in the file monitor was
    ///         not set.
    /// @note This takes precedence over the username and password and
    ///       access token.
    void setAccessTokenFileMonitorOptions(const FileMonitorOptions &options);
    /// @result The file monitor options.
    /// @throws std::runtime_error if \c hasAccessTokenFileMonitorOptions().
    [[nodiscard]] FileMonitorOptions getAccessTokenFileMonitorOptions() const;
    /// @result True indicates the file monitor options were set.
    [[nodiscard]] bool hasAccessTokenFileMonitorOptions() const noexcept;

    /// @brief Sets the access token.
    /// @throws std::invalid_argument if the token is empty.
    /// @note This takes precedence over the username and password since
    ///       Earthscope wants to deprecate basic credentials.
    void setAccessToken(const std::string &token);
    /// @result The token.
    /// @throws std::runtime_error if \c hasAccessToken() is false.
    [[nodiscard]] std::string getAccessToken() const;
    /// @result True indicates that the access token was set.
    [[nodiscard]] bool hasAccessToken() const noexcept;

    /// @brief Sets the basic credentials for accessing dataselect.
    /// @throws std::invalid_argument if the user name or password is empty.
    void setLegacyCredentials(const std::pair<std::string, std::string> &userNameAndPassword);
    /// @result The user name and password.
    /// @throws std::runtime_error if \c hasLegacyCredentials() is false.
    [[nodiscard]] std::pair<std::string, std::string> getLegacyCredentials() const;
    /// @result True indicates that the basic credentials were set.
    [[nodiscard]] bool hasLegacyCredentials() const noexcept;

    /// @brief A way to override the endoint.   
    void setEndpoint(const std::string &endpoint);
    /// @result The earthscope endpoint.  
    /// @note By default this is https://service.earthscope.org/fdsnws/dataselect/1
    [[nodiscard]] std::string getEndpoint() const;

    /// @brief Set the maximum response payload in bytes.
    /// @param[in] maximumPayloadInBytes  The maximum response payload in bytes.
    /// @throws std::invalid_argument if this is not positive.
    void setMaximumResponseSizeInBytes(int64_t maximumPayloadInBytes);
    /// @result The maximum response payload.  By default this is 32 Mb which
    ///         is appropriate for the small requests in operations settings.
    [[nodiscard]] int64_t getMaximumResponseSizeInBytes() const noexcept;

    /// @brief Sets the GET request timeout.
    /// @throws std::invalid_argument if the timeout is not positive.
    void setGetRequestTimeOut(const std::chrono::milliseconds &timeOut);
    /// @result The cURL GET request timeout.  
    /// @note By default this is 15 seconds.
    [[nodiscard]] std::chrono::milliseconds getGetRequestTimeOut() const noexcept;

    /// @brief Sets the POST request timeout.
    /// @throws std::invalid_argument if the timeout is not positive.
    void setPostRequestTimeOut(const std::chrono::milliseconds &timeOut);
    /// @result The cURL POST request timeout.  
    /// @note By default this is 120 seconds.
    [[nodiscard]] std::chrono::milliseconds getPostRequestTimeOut() const noexcept;

    /// @brief Sets the connect timeout.
    /// @throws std::invalid_argument if the timeout is not positive.
    void setConnectTimeOut(const std::chrono::milliseconds &timeOut);
    /// @result The cURL connection timeout.  
    /// @note By default this is 5 seconds.
    [[nodiscard]] std::chrono::milliseconds getConnectTimeOut() const noexcept;

    /// @brief Creates the earthscope client options from an
    ///        initialization file.
    [[nodiscard]] static EarthscopeClientOptions 
        fromInitializationFile(const std::filesystem::path &iniFile,
                               const std::string &section = "Earthscope");

    /// @brief Copy assignment.
    EarthscopeClientOptions& operator=(const EarthscopeClientOptions &);
    /// @brief Move assignment.
    EarthscopeClientOptions& operator=(EarthscopeClientOptions &&) noexcept;
    /// @brief Destructor.
    ~EarthscopeClientOptions();
private:
    class EarthscopeClientOptionsImpl;
    std::unique_ptr<EarthscopeClientOptionsImpl> pImpl; 
}; 
}
#endif
