#ifndef UEARTHSCOPE_DATASELECT_AMBASSADOR_GRPC_SERVER_HPP
#define UEARTHSCOPE_DATASELECT_AMBASSADOR_GRPC_SERVER_HPP
#include <future>
#include <map>
#include <memory>
#include <string>
#include <spdlog/logger.h>
#include <grpcpp/impl/service_type.h>

namespace UEarthscopeDataselectAmbassador::GRPC
{
 class ServerOptions;
}

namespace UEarthscopeDataselectAmbassador::GRPC
{
/// @class Server server.hpp
/// @brief This is the server that runs all services.
/// @copyright Ben Baker (University of Utah) distributed under the
///            MIT NO AI license. 
class Server
{
public:
    Server(const ServerOptions &options,
           std::map<std::string, std::unique_ptr<grpc::Service>> &&servicesMap,
           std::shared_ptr<spdlog::logger> logger);

    /// @result True indicates the service is initialized.
    [[nodiscard]] bool isInitialized() const noexcept;

    /// @brief Starts the service.
    [[nodiscard]] std::future<void> start();

    /// @brief Stops the service.
    void stop();

    /// @brief Destructor.
    ~Server();

    Server(const Server &) = delete;
    Server(Server &&) noexcept = delete;
    Server& operator=(const Server &) = delete;
    Server& operator=(Server &&) noexcept = delete;
private:
    class ServerImpl;
    std::unique_ptr<ServerImpl> pImpl;
};
}
#endif
