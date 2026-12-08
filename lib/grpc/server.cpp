#include <atomic>
#include <chrono>
#include <cstddef>
#include <future>
#include <map>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#ifndef NDEBUG
#include <cassert>
#endif
#include <spdlog/spdlog.h>
#include <spdlog/logger.h>
#include <grpcpp/security/server_credentials.h>
#include <grpcpp/server_builder.h>
#include <grpcpp/support/interceptor.h>
#include <grpcpp/support/server_interceptor.h>
#include <grpcpp/impl/channel_argument_option.h>
#include <grpcpp/impl/service_type.h>
//#include <grpcpp/support/string_ref.h>
#include <grpcpp/support/time.h> //NOLINT
#include "uEarthscopeDataselectAmbassador/grpc/server.hpp"
#include "uEarthscopeDataselectAmbassador/grpc/serverOptions.hpp"
#include "uEarthscopeDataselectAmbassador/grpc/requestIdentifierInterceptor.hpp"

using namespace UEarthscopeDataselectAmbassador::GRPC;

namespace
{

class RequestIdentifierInterceptorFactory :
    public grpc::experimental::ServerInterceptorFactoryInterface
{
public:
    explicit RequestIdentifierInterceptorFactory
    (
        const size_t maximumRequestIdentifierSize
    ) :
        grpc::experimental::ServerInterceptorFactoryInterface {},
        mMaximumRequestIdentifierSize{maximumRequestIdentifierSize}
    {
        if (mMaximumRequestIdentifierSize < 1 ||
            mMaximumRequestIdentifierSize > 8192)
        {
            throw std::invalid_argument(
               "Max request identifier must be between 1 and 8192 bytes");
        }
    }

    grpc::experimental::Interceptor *
    CreateServerInterceptor(grpc::experimental::ServerRpcInfo *) override
    {
        return new RequestIdentifierInterceptor(
            mMaximumRequestIdentifierSize); // gRPC takes ownership
    }
    size_t mMaximumRequestIdentifierSize{128};
};

}

class Server::ServerImpl
{
public:
    ServerImpl
    (
        const ServerOptions &serverOptions,
        std::map<std::string, std::unique_ptr<grpc::Service>> &&servicesMap,
        std::shared_ptr<spdlog::logger> logger
    ) :
        mServerOptions(serverOptions),
        mServicesMap(std::move(servicesMap)),
        mLogger(std::move(logger))
    {
        if (mServicesMap.empty())
        {
            throw std::invalid_argument("No services");
        }
        for (auto &service : mServicesMap)
        {
            if (service.second == nullptr)
            {
                throw std::invalid_argument(service.first + " is null");
            }
        }
        mInitialized = true;
    }

    /// Run during construction
    void start()
    {
        if (!mInitialized)
        {
            throw std::runtime_error("Server not initialized");
        }

        // Interceptors
        std::vector
        <
            std::unique_ptr
            <
                grpc::experimental::ServerInterceptorFactoryInterface
            >
        > creators;
        creators.push_back(
             std::make_unique<::RequestIdentifierInterceptorFactory>
                 (mServerOptions.getMaximumRequestIdentifierSizeInBytes())
        );

        grpc::ServerBuilder builder;
        builder.experimental().SetInterceptorCreators(std::move(creators));
        // TODO add global rules like messages size limits etc and GRPC_ARG_MAX_METADATA_SIZE.
        builder.SetOption(grpc::MakeChannelArgumentOption(
               "GRPC_ARG_MAX_CONNECTION_AGE_MS",
               static_cast<int>
                   (mServerOptions.getMaximumConnectionAge().count())));
        builder.SetOption(grpc::MakeChannelArgumentOption(
               "GRPC_ARG_MAX_CONNECTION_AGE_GRACE_MS",
               static_cast<int>
                   (mServerOptions.getMaximumConnectionAgeGracePeriod().count())));
        auto address = mServerOptions.getAddress();
        if (mServerOptions.hasServerCertificate() &&
            mServerOptions.hasServerKey())
        {
            auto serverCertificate = mServerOptions.getServerCertificate();
            auto serverKey = mServerOptions.getServerKey();
            SPDLOG_LOGGER_INFO(mLogger, "Initiating secured backend");
            const grpc::SslServerCredentialsOptions::PemKeyCertPair keyCertPair
            {
                serverKey,
                serverCertificate
            };
            grpc::SslServerCredentialsOptions sslOptions;
            sslOptions.pem_key_cert_pairs.emplace_back(keyCertPair);
            builder.AddListeningPort(address,
                                     grpc::SslServerCredentials(sslOptions));
        }
        else
        {
            SPDLOG_LOGGER_INFO(mLogger, "Initiating non-secured backend");
            builder.AddListeningPort(address,
                                     grpc::InsecureServerCredentials());
        }
        // Register before start
        for (auto &service : mServicesMap)
        {
            SPDLOG_LOGGER_DEBUG(mLogger, "Registering {}", service.first);
            builder.RegisterService(service.second.get());
        }
        SPDLOG_LOGGER_INFO(mLogger,
                           "Registered {} services.  Bound gRPC server to {}",
                           mServicesMap.size(),
                           address);

        { 
        const std::scoped_lock lock{mStartStopMutex};
        if (mStopRequested){return;}
        mServer = builder.BuildAndStart();
        if (mServer == nullptr)
        {
            throw std::runtime_error("Failed to start server");
        }
        //mServerStarted.store(true);
        }
        mServer->Wait();
        //mServerStarted.store(false);
    }


    void stop()
    {
        const std::scoped_lock lock{mStartStopMutex};
        mStopRequested = true;
        if (mServer != nullptr && !mAlreadyShutdown.exchange(true))
        {
            SPDLOG_LOGGER_INFO(mLogger, "Shutting down service");
            mServer->Shutdown(std::chrono::system_clock::now()
                            + std::chrono::seconds {1});
/*
            constexpr int64_t timeOutSeconds{1};
            constexpr int64_t timeOutNanoSeconds{0};
            const gpr_timespec deadline // NOLINT
            {
                timeOutSeconds,
                timeOutNanoSeconds,
                GPR_TIMESPAN // NOLINT
            };
            mServer->Shutdown(deadline);
*/
            SPDLOG_LOGGER_INFO(mLogger, "Service shut down");
        }
    }

    ~ServerImpl()
    {
        stop();
    }
//private:
    ServerOptions mServerOptions;
    // N.B. Services must outlive mServer (RegisterService keeps only a raw
    //      pointer).  This is guaranteed by declaration order: mServicesMap is
    //      declared before mServer, so it is destroyed after it.
    //      DO NOT reorder this map and the server.
    std::map<std::string, std::unique_ptr<grpc::Service>> mServicesMap;
    std::shared_ptr<spdlog::logger> mLogger{nullptr};
    // After mServicesMap
    std::unique_ptr<grpc::Server> mServer{nullptr};
    std::mutex mStartStopMutex;
    std::atomic<bool> mAlreadyShutdown{false};
    bool mStopRequested{false};
    bool mInitialized{false};
};

/// Constructor
Server::Server(
        const ServerOptions &serverOptions,
        std::map<std::string, std::unique_ptr<grpc::Service>> &&servicesMap,
        std::shared_ptr<spdlog::logger> logger
    ) :
    pImpl(std::make_unique<ServerImpl> (serverOptions,
                                        std::move(servicesMap),
                                        std::move(logger)))
{
}

/// Initialized?
bool Server::isInitialized() const noexcept
{
    return pImpl->mInitialized;
}

/// Start the server
std::future<void> Server::start()
{
    if (!isInitialized())
    {
        throw std::runtime_error("gRPC server not initialized");
    }
    return std::async(std::launch::async,
                      &ServerImpl::start,
                      &*pImpl);
}

/// Stop the server
void Server::stop()
{
    pImpl->stop();
}

/// Destructor
Server::~Server() = default;

