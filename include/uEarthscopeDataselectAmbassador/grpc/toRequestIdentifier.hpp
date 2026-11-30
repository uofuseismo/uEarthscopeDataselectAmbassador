#ifndef UEARTHSCOPE_DATASELECT_AMBASSADOR_GRPC_TO_REQUEST_IDENTIFIER
#define UEARTHSCOPE_DATASELECT_AMBASSADOR_GRPC_TO_REQUEST_IDENTIFIER
#include <string>
#include <grpcpp/server_context.h>

namespace UEarthscopeDataselectAmbassador::GRPC
{
[[nodiscard]] std::string toRequestIdentifier(const grpc::CallbackServerContext &context);
}
#endif
