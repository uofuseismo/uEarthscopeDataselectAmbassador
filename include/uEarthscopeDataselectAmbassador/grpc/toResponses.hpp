#ifndef UEARTHSCOPE_DATASELECT_AMBASSADOR_GRPC_TO_RESPONSES_HPP
#define UEARTHSCOPE_DATASELECT_AMBASSADOR_GRPC_TO_RESPONSES_HPP
#include <cstddef>
#include <expected>
#include <vector>
#include <uEarthscopeDataselectAmbassador/miniseed/packet.hpp>
#include <uEarthscopeDataselectAmbassadorAPI/v1/get_streams_response.pb.h>
#include <uEarthscopeDataselectAmbassadorAPI/v1/stream_identifier.pb.h>
namespace UEarthscopeDataselectAmbassador::GRPC
{

/// @brief Converts the extracted packets to a gRPC response.
/// @param[in,out] extraction   The extracted packets from miniSEED for this
///                             request.
/// @param[in] identifier  The stream identifier.
/// @param[in] maximumMessageSize  The maximum message size in bytes.
///                                By default this is 4,128,768.
[[nodiscard]] std::vector<UEarthscopeDataselectAmbassadorAPI::V1::GetStreamsResponse>
toResponses(std::expected<MiniSEED::Packet::Extraction,
                          MiniSEED::Packet::ExtractError> &&extraction,
            const UEarthscopeDataselectAmbassadorAPI::V1::StreamIdentifier &identifier,
            size_t maximumMessageSize);

}
#endif
