#ifndef UEARTHSCOPE_DATASELECT_AMBASSADOR_GRPC_DATA_SERVICE_HPP
#define UEARTHSCOPE_DATASELECT_AMBASSADOR_GRPC_DATA_SERVICE_HPP
#include <memory>
#include <grpcpp/server_context.h>
#include <grpcpp/support/server_callback.h>
#include <spdlog/logger.h>
#include <uEarthscopeDataselectAmbassadorAPI/v1/service.grpc.pb.h>
#include "uEarthscopeDataselectAmbassador/earthscopeClient.hpp"
#include "uEarthscopeDataselectAmbassador/requestQueue.hpp"

namespace UEarthscopeDataselectAmbassador
{
 class EarthscopeClient;
 class RequestQueue;
 namespace GRPC
 {
  class DataServiceOptions;
 }
}

namespace UEarthscopeDataselectAmbassadorAPI::V1
{
 class GetStreamsRequest;
 class GetStreamsResponse;
}

namespace UEarthscopeDataselectAmbassador::GRPC
{
/// @class DataService dataService.hpp
/// @brief This is service is the intermediary for gRPC clients and
///        Earthscope's Dataselect.
/// @copyright Ben Baker (University of Utah) distributed under the
///            MIT NO AI license.
class DataService final :
    public UEarthscopeDataselectAmbassadorAPI::V1::DataService::CallbackService
{
public:
    /// @param[in] options       Data service options.
    /// @param[in] requestQueue  Manages requests to Earthscope in a
    ///                          thread-safe way.  This must be defined and
    ///                          isInitialized() must be true.
    /// @param[in] rateLimiter   Rate-limits client requests before they are
    ///                          propagated to Earthscope.  This can be null
    ///                          in which case there is no rate limiting.
    /// @param[in] logger   The application logger.  This can be null.
    DataService(const DataServiceOptions &options,
                std::shared_ptr<RequestQueue> requestQueue,
                std::shared_ptr<spdlog::logger> logger); 
 
    /// @brief RPC to stream data for selections.
    grpc::ServerWriteReactor
    <   
        UEarthscopeDataselectAmbassadorAPI::V1::GetStreamsResponse
    > *GetStreams(grpc::CallbackServerContext *context,
                  const UEarthscopeDataselectAmbassadorAPI::V1::GetStreamsRequest *request) override;
    
    /// @brief Destructor.
    ~DataService();

    DataService() = delete;
    DataService(const DataService &) = delete;
    DataService(DataService &&) noexcept = delete;
    DataService& operator=(const DataService &) = delete;
    DataService& operator=(DataService &&) noexcept = delete;
private:
    class DataServiceImpl;
    std::unique_ptr<DataServiceImpl> pImpl;
};
}

#endif
