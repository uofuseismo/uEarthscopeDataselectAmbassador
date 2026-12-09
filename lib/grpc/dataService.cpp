#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <exception>
#include <expected>
#include <format>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <stop_token>
#include <utility>
#include <variant>
#include <vector>
#include <spdlog/spdlog.h>
#include <spdlog/logger.h>
//NOLINTNEXTLINE(misc-include-cleaner)
#include <spdlog/sinks/stdout_color_sinks.h>
#include <grpcpp/server_context.h>
#include <grpcpp/support/server_callback.h>
#include <grpcpp/support/status.h>
//#include "grpcServer/dataService.hpp"
#include "uEarthscopeDataselectAmbassador/grpc/dataService.hpp"
#include "uEarthscopeDataselectAmbassador/earthscopeClient.hpp"
#include "uEarthscopeDataselectAmbassador/bulkRequest.hpp"
#include "uEarthscopeDataselectAmbassador/metricsSingleton.hpp"
#include "uEarthscopeDataselectAmbassador/noDataCache.hpp"
#include "uEarthscopeDataselectAmbassador/rateLimiter.hpp"
#include "uEarthscopeDataselectAmbassador/request.hpp"
#include "uEarthscopeDataselectAmbassador/requestQueue.hpp"
#include "uEarthscopeDataselectAmbassador/grpc/dataServiceOptions.hpp"
#include "uEarthscopeDataselectAmbassador/grpc/toRequestIdentifier.hpp"
#include "uEarthscopeDataselectAmbassador/grpc/toResponses.hpp"
#include "uEarthscopeDataselectAmbassador/miniseed/packet.hpp"
#include "uEarthscopeDataselectAmbassador/miniseed/selection.hpp"
#include <uEarthscopeDataselectAmbassadorAPI/v1/get_streams_request.pb.h>
#include <uEarthscopeDataselectAmbassadorAPI/v1/get_streams_response.pb.h>
#include <uEarthscopeDataselectAmbassadorAPI/v1/stream_identifier.pb.h>

using namespace UEarthscopeDataselectAmbassador;

namespace UAPIV1 = UEarthscopeDataselectAmbassadorAPI::V1;

namespace
{

[[nodiscard]]
bool validateClient(const grpc::CallbackServerContext *context,
                    const std::string &accessToken)
{
    for (const auto &item : context->client_metadata())
    {   
        if (item.first == "x-custom-auth-token")
        {
            if (item.second == accessToken)
            {
                return true;
            }
        }
    }   
    return false;
}

[[nodiscard]] std::optional<std::chrono::milliseconds>
timeRemaining(const grpc::CallbackServerContext &context)
{
    using namespace std::chrono;
    const auto deadline = context.deadline();
    if (deadline == system_clock::time_point::max())
    {
        return std::nullopt;
    }
    const auto remaining
        = duration_cast<milliseconds> (deadline - system_clock::now());
    auto timeRemaining = std::max(remaining, milliseconds{0}); 
    return std::make_optional<std::chrono::milliseconds> (timeRemaining);
}

template<class... Ts> struct Overloaded : Ts... { using Ts::operator()...; };
grpc::Status toStatus(const RequestQueue::Failure &failure)
{
    using ClientError = EarthscopeClient::Error;
    using QueueError = RequestQueue::Error;
    return std::visit(Overloaded
    {
        [](ClientError e) -> grpc::Status
        {
            if (e == ClientError::InvalidRequest)
            {
                return {grpc::StatusCode::INVALID_ARGUMENT,
                        "Invalid request"};
            }
            else if (e == ClientError::TooLarge)
            {
                return {grpc::StatusCode::RESOURCE_EXHAUSTED,
                        "Request too large - split it up"};
            }
            else if (e == ClientError::ConnectionFailure)
            {
                return {grpc::StatusCode::UNAVAILABLE,
                        "Earthscope unavailable - try again later"};
            }
            else if (e == ClientError::TimedOut)
            {
                return {grpc::StatusCode::UNAVAILABLE,
                        "Earthscope timed out - try again later"};
            }
            else if (e == ClientError::Cancelled)
            {
                return {grpc::StatusCode::CANCELLED, "Request cancelled"};
            }
            else
            {
                return {grpc::StatusCode::INTERNAL,
                        "Server error - contact maintainer"};
            }
        },
        [](QueueError e) -> grpc::Status
        {
            if (e == QueueError::Cancelled)
            {
                return {grpc::StatusCode::CANCELLED,
                        "Request cancelled"};
            }
            else if (e == QueueError::Expired)
            {
                return {grpc::StatusCode::DEADLINE_EXCEEDED,
                        "Request expired in queue"};
            }
            else
            {
                return {grpc::StatusCode::INTERNAL,
                        "Server error - contact maintainer"};
            }
        }
    }, failure);
}

[[nodiscard]] grpc::Status toStatus(const RequestQueue::Result &result)
{
    if (!result)
    {
        return ::toStatus(result.error());
    }
    const auto httpStatus = result->status;
    if (httpStatus == 200 || httpStatus == 204 || httpStatus == 404)
    {
        return grpc::Status::OK;
    }
    if (httpStatus == 400)
    {
        return {grpc::StatusCode::INVALID_ARGUMENT, "Invalid request"};
    }
    if (httpStatus == 413)
    {
        return {grpc::StatusCode::RESOURCE_EXHAUSTED,
                "Request too large - split it up"};
    }
    if (httpStatus == 429 || httpStatus >= 500)
    {
        return {grpc::StatusCode::UNAVAILABLE,
                "Earthscope unavailable - try again later"};
    }
    return {grpc::StatusCode::INTERNAL, "Server error - contact maintainer"};
}

}

class GRPC::DataService::DataServiceImpl
{
public:
    DataServiceImpl(const DataServiceOptions &options,
                    std::shared_ptr<RequestQueue> client,
                    std::shared_ptr<NoDataCache> noDataCache,
                    std::shared_ptr<spdlog::logger> logger) :
        mOptions(options),
        mClient(std::move(client)),
        mLogger(std::move(logger)),
        mNoDataCache(std::move(noDataCache))
    {
        if (!mClient->isInitialized())
        {
            throw std::invalid_argument("Client not initialized");
        }

        auto maxRequestsPerSecond = mOptions.getMaximumRequestsPerSecond();
        if (maxRequestsPerSecond != std::nullopt)
        {
            mRateLimiter
                = std::make_shared<RateLimiter> (*maxRequestsPerSecond);
        }
        mMaximumResponseMessageSize
            = static_cast<size_t>
              (mOptions.getMaximumStreamingResponseMessageSizeInBytes());
        mAccessToken = mOptions.getAccessToken();

        if (mLogger == nullptr)
        {
            // NOLINTBEGIN(misc-include-cleaner)
            constexpr const char *loggerName{"DataServiceConsole"};
            mLogger = spdlog::get(loggerName);
            if (mLogger == nullptr)
            {
                mLogger = spdlog::stdout_color_mt(loggerName);
            }
            // NOLINTEND(misc-include-cleaner)
        }
    }
    DataServiceOptions mOptions;
    std::shared_ptr<RequestQueue> mClient{nullptr};
    std::shared_ptr<spdlog::logger> mLogger{nullptr};
    std::shared_ptr<RateLimiter> mRateLimiter{nullptr};
    std::shared_ptr<NoDataCache> mNoDataCache{nullptr};
    std::optional<std::string> mAccessToken{std::nullopt};
    size_t mMaximumResponseMessageSize{4194304 - 65536};
};

/// 
grpc::ServerWriteReactor
<   
    UAPIV1::GetStreamsResponse
> 
*GRPC::DataService::GetStreams( 
    grpc::CallbackServerContext *context,
    const UAPIV1::GetStreamsRequest *request)
{
    class Reactor final : public grpc::ServerWriteReactor<UAPIV1::GetStreamsResponse>
    {
    public:
        Reactor(grpc::CallbackServerContext *context,
                const UAPIV1::GetStreamsRequest &request,
                RequestQueue &client,
                RateLimiter *rateLimiter,
                NoDataCache *noDataCache,
                const DataServiceOptions &options,
                std::shared_ptr<spdlog::logger> logger) :
            mLogger(std::move(logger)),
            mNoDataCache(noDataCache),
            mOnSuccessDurationCallback
            {
                options.getRouteDurationCallback()
            },
            mMaximumResponseMessageSize
            (
                options.getMaximumStreamingResponseMessageSizeInBytes()
            )
        {
            if (rateLimiter != nullptr)
            {
                if (rateLimiter->rateExceeded())
                {
                    auto &metrics = Metrics::MetricsSingleton::getInstance();
                    metrics.incrementRateLimitedRequests();
                    finish({grpc::StatusCode::RESOURCE_EXHAUSTED,
                            "Rate limit exceeded - try again later"});
                    return;
                }
            }
            mRequestIdentifier = GRPC::toRequestIdentifier(*context);

            // Check the client's token
            auto accessToken = options.getAccessToken();
            if (accessToken != std::nullopt)
            {
                if (!::validateClient(context, *accessToken))
                {
                    SPDLOG_LOGGER_WARN(mLogger,
                                       "{} rejected - invalid token",
                                       mRequestIdentifier);
                    finish({grpc::StatusCode::UNAUTHENTICATED,
                             "Invalid access token"});
                    return;
                }
            }
 

            // Unpack the requests 
            auto nRequests = static_cast<int> (request.requests_size());
            if (nRequests < 1)
            {
                SPDLOG_LOGGER_DEBUG(mLogger,
                                    "{} provided request with no streams",
                                    mRequestIdentifier);
                finish({grpc::StatusCode::INVALID_ARGUMENT,
                        "Invalid request - no streams requested"});
                return;
            }
            std::vector<Request> requests;
            requests.reserve(nRequests);
            mStreamIdentifiers.reserve(nRequests); 
            mSelections.reserve(nRequests);
            int streamIndex{0};
            for (const auto &grpcStreamRequest : request.requests())
            {
                  
                try
                {
                    Request request;
                    request.fromMessage(grpcStreamRequest);
                    requests.push_back(std::move(request));

                    MiniSEED::Selection selection{grpcStreamRequest};
                    mSelections.push_back(std::move(selection)); 
                    mStreamIdentifiers.push_back(grpcStreamRequest.stream_identifier());
                }
                catch (const std::invalid_argument &e)
                {
                    const auto reason
                        = std::format("Stream {}: {}", streamIndex, e.what());
                    SPDLOG_LOGGER_WARN(mLogger,
                                       "{} request is invalid because {}",
                                       mRequestIdentifier, reason);
                    finish({grpc::StatusCode::INVALID_ARGUMENT, reason});
                    return;
                }
                catch (const std::exception &e)
                {
                    SPDLOG_LOGGER_ERROR(
                        mLogger,
                        "Failed to unpack request for {} because {}",
                        mRequestIdentifier, e.what());
                    finish({grpc::StatusCode::INTERNAL,
                            "Server error - contact maintainer"});
                    return;
                }
                streamIndex++;
            } // Loop
            // Package into a bulk request
            BulkRequest bulkRequest;
            try
            {
                // Sanitize the requests
                bulkRequest.setRequests(requests);
                // And check the cache
                if (mNoDataCache != nullptr)
                {
                    auto &metrics = Metrics::MetricsSingleton::getInstance();
                    std::vector<Request> upstreamRequests;
                    upstreamRequests.reserve(requests.size());
                    for (auto &streamRequest : requests)
                    {
                        auto key = streamRequest.toString();
                        if (mNoDataCache->contains(key))
                        {
                            metrics.increment204CacheHitCounter();
                            continue;
                        }
                        mUpstreamCacheKeys.push_back(std::move(key));
                        upstreamRequests.push_back(std::move(streamRequest));
                    }
                    // Every stream is known to be empty so don't ask EarthScope
                    if (upstreamRequests.empty())
                    {
                        mPayload.status = 204;
                        nextWrite();
                        return;
                    }
                    // If the list was truncated then set it
                    if (upstreamRequests.size() < requests.size())
                    {
                        bulkRequest.setRequests(std::move(upstreamRequests));
                    }
                }
            }
            catch (const std::invalid_argument &e)
            {
                SPDLOG_LOGGER_WARN(mLogger,
                                   "{} request is invalid because {}",
                                   mRequestIdentifier, e.what());
                finish({grpc::StatusCode::INVALID_ARGUMENT, e.what()});
                return;
            }
            catch (const std::exception &e)
            {
                SPDLOG_LOGGER_ERROR(
                    mLogger,
                    "Failed to package bulk request for {} because {}",
                    mRequestIdentifier, e.what());
                finish({grpc::StatusCode::INTERNAL,
                        "Server error - contact maintainer"});
                return;
            }

            auto enqueued
                = client.submit(bulkRequest,
                                mStopSource.get_token(),
                                ::timeRemaining(*context),
                                [this](RequestQueue::Result &&result)
                                {
                                    onDataCallback(std::move(result));
                                });
            if (!enqueued)
            {
                finish({grpc::StatusCode::RESOURCE_EXHAUSTED,
                        "Server saturated in requests - try again in bit"});
            }
        }
    private:
        void OnDone() override
        {
            if (mLogger)
            {
                SPDLOG_LOGGER_DEBUG(mLogger,
                                    "{} RPC completed", mRouteName);
            }
            auto &metrics = Metrics::MetricsSingleton::getInstance();
            if (mStatusCode == grpc::StatusCode::OK)
            {
                const auto endTime = std::chrono::steady_clock::now();
                const std::chrono::nanoseconds elapsedTime
                {
                    endTime - mRPCStartTime
                };
                metrics.incrementSuccessCounter(mRouteName);
                try
                {
                    mOnSuccessDurationCallback(mRouteName, elapsedTime); 
                }
                catch (const std::exception &e)
                {
                    SPDLOG_LOGGER_ERROR(
                        mLogger,
                        "Failed to set route duration in {} because {}",
                        mRouteName, e.what());
                }
                catch (...)
                {
                    SPDLOG_LOGGER_ERROR(
                        mLogger,
                        "Failed to set route duration {}", mRouteName);
                }
            }
            else if (mStatusCode == grpc::StatusCode::INVALID_ARGUMENT ||
                     mStatusCode == grpc::StatusCode::RESOURCE_EXHAUSTED ||
                     mStatusCode == grpc::StatusCode::CANCELLED ||
                     mStatusCode == grpc::StatusCode::UNAUTHENTICATED)
            {
                metrics.incrementClientErrorCounter(mRouteName);
            }
            else
            {
                metrics.incrementServerErrorCounter(mRouteName); 
            }
            delete this;
        }

        void OnCancel() override
        {
            mStopSource.request_stop();
            if (mLogger)
            {
                SPDLOG_LOGGER_DEBUG(mLogger,
                                    "{} RPC canceled", mRouteName);
            }
        }

        void OnWriteDone(const bool ok) override
        {
            if (!ok)
            {
                SPDLOG_LOGGER_DEBUG(mLogger,
                                    "{} cancelled", mRequestIdentifier);
                finish({grpc::StatusCode::CANCELLED,
                        "Failed to write response"});
                return;
            }
            nextWrite();
        }

        // For each request we transmit each stream (collection of packets)
        void nextWrite()
        {
            try
            {
                // Extract responses for next selection
                if (mPendingResponseIndex == mPendingResponses.size())
                {
                    // Got them all
                    if (mSelectionIndex == mSelections.size())
                    {
                        SPDLOG_LOGGER_INFO(
                            mLogger,
                            "{} {} returned {} streams ({} without data) in {} messages, {} bytes, {} ms",
                            mRouteName, mRequestIdentifier,
                            mSelections.size(), mStreamsWithoutData,
                            mMessagesWritten, mBytesWritten,
                            std::chrono::duration_cast<std::chrono::milliseconds>
                                (std::chrono::steady_clock::now()
                                - mRPCStartTime).count());
                        finish(grpc::Status::OK);
                        return;
                    }
                    // Extract the stream for this selection (200) otherwise
                    // send a no data
                    auto extraction = mPayload.status == 200 ?
                        MiniSEED::Packet::extract(mPayload.payload,
                                                  mSelections[mSelectionIndex]) :
                        std::unexpected(MiniSEED::Packet::ExtractError::NoData);
                    // Get the list of streaming responses for this selection
                    mPendingResponses
                        = GRPC::toResponses(std::move(extraction),
                                            mStreamIdentifiers[mSelectionIndex],
                                            mMaximumResponseMessageSize);
                    mPendingResponseIndex = 0;
                    mSelectionIndex++;
                }
                if (mPendingResponses.empty())
                {
                    throw std::runtime_error("No responses for this stream");
                }
                // Update counters then stream response
                const auto &response = mPendingResponses[mPendingResponseIndex++];
                if (response.return_code() !=
                    UAPIV1::GetStreamsResponse::RETURN_CODE_SUCCESS)
                {
                    mStreamsWithoutData++;
                }
                mMessagesWritten++;
                mBytesWritten += response.ByteSizeLong();
                StartWrite(&response);
            }
            catch (const std::exception &e)
            {
                SPDLOG_LOGGER_ERROR(
                    mLogger,
                    "Failed to write responses for {} because {}",
                    mRequestIdentifier, e.what());
                finish({grpc::StatusCode::INTERNAL,
                        "Server error - contact maintainer"});
            }
        }

        // This is allows the completion thread to begin handle the
        // payload and get into the streaming loop.
        void onDataCallback(
            std::expected
            <
                EarthscopeClient::Response,
                RequestQueue::Failure
            > &&requestQueueResponse)
        {
            try
            {
                if (mStopSource.stop_requested())
                {
                    finish({grpc::StatusCode::CANCELLED, "Request cancelled"});
                    return;
                }
                // Handle errors up front
                auto status = ::toStatus(requestQueueResponse);
                if (!status.ok())
                {
                    SPDLOG_LOGGER_WARN(mLogger,
                                       "{} failed with {}",
                                       mRequestIdentifier,
                                       status.error_message());
                    finish(status);
                    return;
                }
                mPayload = std::move(*requestQueueResponse);
                // Entire request was a miss - update the no data cache
                if (mPayload.status == 204 || mPayload.status == 404)
                {
                    Metrics::MetricsSingleton::getInstance()
                       .incrementEarthscope204ResponseCounter();
                    if (mNoDataCache != nullptr)
                    {
                        try
                        {
                            for (const auto &key : mUpstreamCacheKeys)
                            {
                                mNoDataCache->insert(key);
                            }
                        }
                        catch (const std::exception &e)
                        {
                            SPDLOG_LOGGER_WARN(mLogger,
                               "{} failed to update no-data cache because {}",
                               mRequestIdentifier, e.what());
                        }
                    }
                } 
                nextWrite(); // Start streaming
            }
            catch (const std::exception &e)
            {
                SPDLOG_LOGGER_ERROR(
                   mLogger,
                   "Failed to build responses for {} because {}",
                   mRequestIdentifier, e.what());
                finish(grpc::Status{grpc::StatusCode::INTERNAL,
                                    "Failed to build repsonses"});
            }
        }
       
        void finish(const grpc::Status &status)
        {
            mStatusCode = status.error_code();
            Finish(status);
        }

        std::shared_ptr<spdlog::logger> mLogger{nullptr};
        const std::string mRouteName{"GetStreams"};
        const std::chrono::time_point<std::chrono::steady_clock> mRPCStartTime
        {
            std::chrono::steady_clock::now()
        };
        EarthscopeClient::Response mEarthscopeResponse;
        int mStatusCode{grpc::StatusCode::UNKNOWN};
        std::string mRequestIdentifier; 
        EarthscopeClient::Response mPayload;
        std::vector<MiniSEED::Selection> mSelections;
        std::vector<UAPIV1::StreamIdentifier> mStreamIdentifiers;
        std::vector<UAPIV1::GetStreamsResponse> mPendingResponses;
        std::vector<MiniSEED::Selection>::const_iterator mNextSelectionIterator;
        std::vector<std::string> mUpstreamCacheKeys;
        NoDataCache *mNoDataCache{nullptr};
        std::function
        <
            void (std::expected<EarthscopeClient::Response, 
                                RequestQueue::Failure> &&)
        > mOnDataCallback
        {
            std::bind(&Reactor::onDataCallback, this, std::placeholders::_1)
        };
        std::function
        <
            void (const std::string &, const std::chrono::nanoseconds &)
        > mOnSuccessDurationCallback;
        std::stop_source mStopSource;
        size_t mPendingResponseIndex{0};
        size_t mSelectionIndex{0};
        size_t mMessagesWritten{0};
        size_t mBytesWritten{0};
        size_t mStreamsWithoutData{0};
        size_t mMaximumResponseMessageSize{4194304 - 65536};
    };

    return new Reactor(context,
                       *request,
                       *pImpl->mClient,
                       pImpl->mRateLimiter.get(),
                       pImpl->mNoDataCache.get(),
                       pImpl->mOptions,
                       pImpl->mLogger);
}

/// Constructor
GRPC::DataService::DataService(
    const DataServiceOptions &options,
    std::shared_ptr<RequestQueue> client,
    std::shared_ptr<NoDataCache> noDataCache,
    std::shared_ptr<spdlog::logger> logger) :
    pImpl(std::make_unique<DataServiceImpl>
         (
             options,
             std::move(client),
             std::move(noDataCache),
             std::move(logger)
         ))
{
}

/// Destructor
GRPC::DataService::~DataService() = default;
