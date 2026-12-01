#include <chrono>
#include <exception>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <queue>
#include <utility>
#include <vector>
#include <spdlog/spdlog.h>
#include <spdlog/logger.h>
#include <grpcpp/server_context.h>
#include <grpcpp/support/server_callback.h>
#include <grpcpp/support/status.h>
#include "grpcServer/dataService.hpp"
#include "uEarthscopeDataselectAmbassador/earthscopeClient.hpp"
#include "uEarthscopeDataselectAmbassador/bulkRequest.hpp"
#include "uEarthscopeDataselectAmbassador/metricsSingleton.hpp"
#include "uEarthscopeDataselectAmbassador/request.hpp"
#include "uEarthscopeDataselectAmbassador/grpc/toRequestIdentifier.hpp"
#include "uEarthscopeDataselectAmbassador/grpc/requestIdentifierInterceptor.hpp"
#include "uEarthscopeDataselectAmbassador/miniseed/packet.hpp"
#include "uEarthscopeDataselectAmbassador/miniseed/selection.hpp"
#include <uEarthscopeDataselectAmbassadorAPI/v1/get_streams_request.pb.h>
#include <uEarthscopeDataselectAmbassadorAPI/v1/get_streams_response.pb.h>

using namespace UEarthscopeDataselectAmbassador;

namespace UAPIV1 = UEarthscopeDataselectAmbassadorAPI::V1;

class DataService::DataServiceImpl
{
public:
    std::shared_ptr<EarthscopeClient> mClient{nullptr};
    std::shared_ptr<spdlog::logger> mLogger{nullptr};
};

/// 
grpc::ServerWriteReactor
<   
    UAPIV1::GetStreamsResponse
> 
*DataService::GetStreams( 
    grpc::CallbackServerContext *context,
    const UAPIV1::GetStreamsRequest *request)
{
    class Reactor final : public grpc::ServerWriteReactor<UAPIV1::GetStreamsResponse>
    {
    public:
        Reactor(grpc::CallbackServerContext *context,
                const UAPIV1::GetStreamsRequest &request,
                const EarthscopeClient &client,
                std::shared_ptr<spdlog::logger> logger) :
            mLogger(std::move(logger))
        {
            auto requestIdentifier = GRPC::toRequestIdentifier(*context);

            // Unpack the requests 
            auto nRequests = static_cast<int> (request.requests_size());
            if (nRequests < 1)
            {
                Finish({grpc::StatusCode::INVALID_ARGUMENT,
                        "Invalid request - no streams requested"});
                return;
            }
            std::vector<Request> requests;
            requests.reserve(nRequests);
            mSelections.reserve(nRequests);
            for (const auto &grpcStreamRequest : request.requests())
            {
                  
                try
                {
                    Request request;
                    request.fromMessage(grpcStreamRequest);
                    requests.push_back(std::move(request));

                    MiniSEED::Selection selection{grpcStreamRequest};
                    mSelections.push_back(std::move(selection)); 
                }
                catch (const std::invalid_argument &e)
                {
                    SPDLOG_LOGGER_WARN(
                        mLogger,
                        "{} request is invalid because {}",
                        requestIdentifier, e.what());
                    Finish({grpc::StatusCode::INVALID_ARGUMENT,
                            "Invalid request"});
                    return;
                }
                catch (const std::exception &e)
                {
                    SPDLOG_LOGGER_ERROR(
                        mLogger,
                        "Failed to unpack request for {} because {}",
                        requestIdentifier, e.what());
                    Finish({grpc::StatusCode::INTERNAL,
                            "Server error - contact maintainer"});
                    return;
                }
            }
            if (requests.empty())
            {
                SPDLOG_LOGGER_WARN(
                    mLogger,
                   "{} request is invalid because no streams were valid",
                   requestIdentifier);
                Finish({grpc::StatusCode::INVALID_ARGUMENT,
                        "Invalid request - no valid stream requests"});
                return;
            }
            // Package into a bulk request
            BulkRequest bulkRequest;
            try
            {
                bulkRequest.setRequests(std::move(requests));
            }
            catch (const std::exception &e)
            {
                SPDLOG_LOGGER_ERROR(
                    mLogger,
                    "Failed to package bulk request for {} because {}",
                    requestIdentifier, e.what());
                Finish({grpc::StatusCode::INTERNAL,
                        "Server error - contact maintainer"});
                return;
            }

            // Submit the request
            auto earthscopeResponse = client.post(bulkRequest);

            // Figure out what we got back
            if (earthscopeResponse.has_value())
            {
                mEarthscopeResponse = std::move(earthscopeResponse.value());
                nextWrite();
/*
                if (earthscopeResponse->status == 200)
                {
                    for (const auto &selection : selections)
                    {
                        // Extract the desired packets from the payload
                        try
                        {
                            auto extraction
                               = MiniSEED::Packet::extract(
                                    earthscopeResponse->payload, selection); 
                            if (extraction.has_value())
                            {

                            }
                            else if (extraction.error() ==
                                     MiniSEED::Packet::ExtractError::InvalidSelection)
                            {

                            }
                            else if (extraction.error() ==
                                     MiniSEED::Packet::ExtractError::InvalidPayload)
                            {

                            }
                            else if (extraction.error() ==
                                     MiniSEED::Packet::ExtractError::InvalidPacket)
                            {
                            }
                            else if (extraction.error() ==
                                     MiniSEED::Packet::ExtractError::TruncatedRecord)
                            {

                            }
                            else if (extraction.error() ==
                                     MiniSEED::Packet::ExtractError::MiniSEEDError)
                            {
                                SPDLOG_LOGGER_ERROR(mLogger,
                                   "Failed to extract miniSEED data for {}",
                                   requestIdentifier);
                            }
                            else if (extraction.error() ==
                                     MiniSEED::Packet::ExtractError::NoData)
                            {

                            }
                            else
                            {
                                SPDLOG_LOGGER_ERROR(mLogger,
                                   "Unhandled extration error for {}",
                                   requestIdentifier);
                                Finish({grpc::StatusCode::INTERNAL,
                                        "Server error - contact maintainer"});
                                return;
                            }
                        }
                        catch (const std::exception &e)
                        {
                            SPDLOG_LOGGER_WARN(
                               mLogger,
                               "Failed to catch error {} when processing {}",
                               e.what(), requestIdentifier); 
                        } 
                    }
                }
*/
            }
            else
            {

            }
 

            mSuccess = true;
            SPDLOG_LOGGER_DEBUG(
                mLogger,
                "{} successfully got data for for {}",
                mRouteName, requestIdentifier);
            Finish(grpc::Status::OK);
        }
    private:
        void OnDone() override
        {
            if (mLogger)
            {
                SPDLOG_LOGGER_DEBUG(mLogger,
                                    "{} RPC completed", mRouteName);
            }
            //auto &metrics = Metrics::Singleton::getInstance();
            if (mSuccess)
            {
                //metrics.incrementSuccessCounter(mRouteName);
                const auto endTime = std::chrono::steady_clock::now();
                auto elapsedTime
                    = std::chrono::duration<double>
                      (endTime - mRPCStartTime);
                //metrics.recordRouteDuration(elapsedTime, mRouteName);
            }
            delete this;
        }

        void OnCancel() override
        {
            if (mLogger)
            {
                SPDLOG_LOGGER_DEBUG(mLogger,
                                    "{} RPC canceled", mRouteName);
            }
        }

        void nextWrite()
        {
            while (mNextSelectionIterator != mSelections.end())
            {
                const auto &selection = *mNextSelectionIterator;
                mNextSelectionIterator++;
                try
                {
                    auto extraction
                        = MiniSEED::Packet::extract(
                            mEarthscopeResponse.payload, selection); 
                    if (extraction.has_value())
                    {

                    } 
                }
                catch (const std::exception &e)
                {

                }
                //StartWrite( );
                return;
            }
            // Didn't write anything, all is done.
            Finish(grpc::Status::OK);
        }

        std::shared_ptr<spdlog::logger> mLogger{nullptr};
        const std::string_view mRouteName{"GetStreams"};
        const std::chrono::time_point<std::chrono::steady_clock> mRPCStartTime
        {
            std::chrono::steady_clock::now()
        };
        EarthscopeClient::Response mEarthscopeResponse;
        std::vector<MiniSEED::Selection> mSelections;
        std::vector<MiniSEED::Selection>::const_iterator mNextSelectionIterator;
        bool mSuccess{false};
    };

    return new Reactor(context, *request, *pImpl->mClient, pImpl->mLogger);
}

/// Destructor
DataService::~DataService() = default;
