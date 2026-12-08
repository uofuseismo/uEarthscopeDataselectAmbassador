#ifndef UEARTHSCOPE_DATASELECT_AMBASSADOR_REQUEST_QUEUE_HPP
#define UEARTHSCOPE_DATASELECT_AMBASSADOR_REQUEST_QUEUE_HPP
#include <chrono>
#include <expected>
#include <functional>
#include <memory>
#include <optional>
#include <stop_token>
#include <variant>
#include <spdlog/logger.h>
#include <uEarthscopeDataselectAmbassador/earthscopeClient.hpp>
namespace UEarthscopeDataselectAmbassador
{
 class BulkRequest;
 class Request;
 class RequestQueueOptions;
}

namespace UEarthscopeDataselectAmbassador
{
/// @class RequestQueue requestQueue.hpp
/// @brief Manages the requests to Earthscope.
/// @copyright Ben Baker (University of Utah) distributed under the
///            MIT NO AI license.
class RequestQueue
{
public:
    enum class Error
    {   
        Cancelled,         /*!< The request was cancelled. */
        Expired,           /*!< The request expired. */ 
        RequestError       /*!< The get/post request threw an error. */ 
    };
public:
    using Failure = std::variant<EarthscopeClient::Error, Error>;
    using Result = std::expected<EarthscopeClient::Response, Failure>;
    using Callback = std::function<void (Result &&)>;
public:
    /// @brief Constructor.
    RequestQueue(const RequestQueueOptions &options,
                 std::shared_ptr<EarthscopeClient> client,
                 std::shared_ptr<spdlog::logger> logger);

    /// @result True indicates this class is initialized.
    [[nodiscard]] bool isInitialized() const noexcept;
     
    /// @brief Enqueues a GET request to Earthscope.
    /// @param[in] request     The GET request to submit to Earthscope.
    /// @param[in] stopToken   A mechanism to interrupt the GET request.  
    /// @param[in] onComplete  Defines how the worker thread unpacks the
    ///                        payload from Earthscope.
    /// @result True indicates the work was successfully enqueued.
/*
    [[nodiscard]] bool submit(const Request &request,
                              const std::stop_token &token,
                              const Callback &onComplete);
*/
    /// @brief Enqueues a GET request to Earthscope.
    /// @param[in] request       The POST request to submit to Earthscope.
    /// @param[in] stopToken     A mechanism to interrupt the POST request.
    /// @param[in] waitDuration  A maximum duration to wait for the request.
    ///                          This cannot be negative.  If it is std::nullopt 
    ///                          then the default duration in the parameters
    ///                          will be used.
    /// @param[in] onComplete    Defines how the worker thread unpacks the
    ///                          payload from Earthscope. 
    /// @result True indicates the work was successfully enqueued.
    [[nodiscard]] bool submit(const Request &request,
                              const std::stop_token &token,
                              const std::optional<std::chrono::milliseconds> &waitDuration,
                              const Callback &onComplete);
    /// @brief Enqueues a POST request to Earthscope.
    /// @param[in] request     The POST request to submit to Earthscope.
    /// @param[in] stopToken   A mechanism to interrupt the POST request.
    /// @param[in] onComplete  Defines how the worker thread unpacks the
    ///                        payload from Earthscope. 
    /// @result True indicates the work was successfully enqueued.
/*
    [[nodiscard]] bool submit(const BulkRequest &request,
                              const std::stop_token &token,
                              const Callback &onComplete);
*/
    /// @brief Enqueues a POST request to Earthscope.
    /// @param[in] request       The POST request to submit to Earthscope.
    /// @param[in] stopToken     A mechanism to interrupt the POST request.
    /// @param[in] waitDuration  A maximum duration to wait for the request.
    ///                          This cannot be negative.  If it is std::nullopt
    ///                          then the default duration in the parameters
    ///                          will be used.
    /// @param[in] onComplete    Defines how the worker thread unpacks the
    ///                          payload from Earthscope. 
    /// @result True indicates the work was successfully enqueued.
    [[nodiscard]] bool submit(const BulkRequest &request,
                              const std::stop_token &token,
                              const std::optional<std::chrono::milliseconds> &waitDuration,
                              const Callback &onComplete);

    /// @brief Stops accepting work and joins.
    /// @note This should be called after server shutdown
    /// (e.g., grpcServer->Shutdown() or after Crow server shutdown).
    void shutdown();

    /// @brief Destructor.
    ~RequestQueue();
     
    RequestQueue() = delete;
    RequestQueue(const RequestQueue &) = delete;
    RequestQueue(RequestQueue &&) noexcept = delete;
    RequestQueue& operator=(const RequestQueue &) = delete;
    RequestQueue& operator=(RequestQueue &&) noexcept = delete;
private:
    class RequestQueueImpl;
    std::unique_ptr<RequestQueueImpl> pImpl;
};
}
#endif
