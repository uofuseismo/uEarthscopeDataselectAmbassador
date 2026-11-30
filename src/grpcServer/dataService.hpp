#ifndef GRPC_DATA_SERVICE_HPP
#define GRPC_DATA_SERVICE_HPP
#include <memory>
#include <grpcpp/server_context.h>
#include <grpcpp/support/server_callback.h>
#include <spdlog/logger.h>
#include <uEarthscopeDataselectAmbassadorAPI/v1/service.grpc.pb.h>
#include "uEarthscopeDataselectAmbassador/earthscopeClient.hpp"

namespace UEarthscopeDataselectAmbassador
{
 class EarthscopeClient;
}

namespace UEarthscopeDataselectAmbassadorAPI::V1
{
 class GetStreamsRequest;
 class GetStreamsResponse;
}

namespace UEarthscopeDataselectAmbassador
{

class DataService final :
    public UEarthscopeDataselectAmbassadorAPI::V1::DataService::CallbackService
{
public:
    DataService(std::shared_ptr<EarthscopeClient> earthscopeClient,
                std::shared_ptr<spdlog::logger> logger); 
    
    grpc::ServerWriteReactor
    <
        UEarthscopeDataselectAmbassadorAPI::V1::GetStreamsResponse
    > *GetStreams(grpc::CallbackServerContext *context,
                  const UEarthscopeDataselectAmbassadorAPI::V1::GetStreamsRequest *request) override;
                                
    ~DataService();
    DataService() = delete;
private:
    class DataServiceImpl;
    std::unique_ptr<DataServiceImpl> pImpl;
};

}
#endif
