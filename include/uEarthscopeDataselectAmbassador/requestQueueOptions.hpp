#ifndef UEARTHSCOPE_DATASELECT_AMBASSADOR_REQUEST_QUEUE_OPTIONS_HPP
#define UEARTHSCOPE_DATASELECT_AMBASSADOR_REQUEST_QUEUE_OPTIONS_HPP
#include <chrono>
#include <filesystem>
#include <memory>
#include <string>
namespace UEarthscopeDataselectAmbassador
{
/// @class RequestQueueOptions requestQueueOptions.hpp
/// @brief Options defining the Earthscope request queue.
/// @copyright Ben Baker (University of Utah) distributed under the
///            MIT NO AI license.
class RequestQueueOptions
{
public:
    /// @brief Constructor.
    RequestQueueOptions();
    /// @brief Copy constructor.
    RequestQueueOptions(const RequestQueueOptions &options);
    /// @brief Move constructor.
    RequestQueueOptions(RequestQueueOptions &&options) noexcept;

    /// @brief Sets the number of requests in the work queue.
    ///        This must be in the range [1, 8192].
    /// @note To help set this number remember we want the queued request to
    ///       drain before expiration.  A heuristic is:
    ///          queueSize ≈ inFlight × (expiration / typical EarthScope latency)
    ///       So for 8 in flight requests and a 30 second expiration and a latency
    ///       of 2 seconds this should be about 60.
    void setMaximumNumberOfRequests(int maxRequests);
    /// @result The number of requests.
    /// @note By default this is 120.
    [[nodiscard]] int getMaximumNumberOfRequests() const noexcept;

    /// @brief Sets the maximum number of requests in flight.
    ///        This must be in the range [1, 8].
    void setMaximumNumberOfRequestsInFlight(int maxRequestsInFlight);
    /// @result The maximum number of requests that can be in flight.
    /// @note By default this is 8.
    [[nodiscard]] int getMaximumNumberOfRequestsInFlight() const noexcept;

    /// @brief A queued request will expire after this amount of time.
    /// @throws std::invalid_argument if this is not positive.
    /// @note This should be longer than a typical request latency but not so
    ///       long that the client perpetually gives up and times out.
    void setQueuedRequestExpiration(const std::chrono::milliseconds &duration);
    /// @result The amount of time a request can remain in the queue.
    ///         After this point, the client should be notified to 
    ///         (wait and) resubmit.
    /// @result The default is 30 seconds.
    [[nodiscard]] std::chrono::milliseconds getQueuedRequestExpiration() const noexcept;

    /// @brief Loads the GRPC server options from an initialization file.
    static RequestQueueOptions fromInitializationFile(
        const std::filesystem::path &iniFile,
        const std::string &section = "RequestQueue");

    /// @brief Destructor.
    ~RequestQueueOptions();
    /// @brief Copy assignment.
    RequestQueueOptions& operator=(const RequestQueueOptions &options);
    /// @brief Move assignment.
    RequestQueueOptions& operator=(RequestQueueOptions &&options) noexcept; 
private:
    class RequestQueueOptionsImpl;
    std::unique_ptr<RequestQueueOptionsImpl> pImpl;
};
}
#endif
