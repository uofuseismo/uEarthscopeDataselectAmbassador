#include <cstddef>
#include <expected>
#include <stdexcept>
#include <utility>
#include <vector>
#include "uEarthscopeDataselectAmbassador/grpc/toResponses.hpp"
#include "uEarthscopeDataselectAmbassador/miniseed/packet.hpp"
#include <uEarthscopeDataselectAmbassadorAPI/v1/get_streams_response.pb.h>
#include <uEarthscopeDataselectAmbassadorAPI/v1/packet.pb.h>
#include <uEarthscopeDataselectAmbassadorAPI/v1/stream_identifier.pb.h>


std::vector<UEarthscopeDataselectAmbassadorAPI::V1::GetStreamsResponse>
UEarthscopeDataselectAmbassador::GRPC::toResponses(
    std::expected<MiniSEED::Packet::Extraction,
    MiniSEED::Packet::ExtractError> &&extraction,
    const UEarthscopeDataselectAmbassadorAPI::V1::StreamIdentifier &identifier,
    const size_t maximumMessageSize)
{
    namespace UAPIV1 = UEarthscopeDataselectAmbassadorAPI::V1;
    namespace UMiniSEED = UEarthscopeDataselectAmbassador::MiniSEED;
    using UResponse = UAPIV1::GetStreamsResponse;
    auto makeResponse = [&identifier](UResponse::ReturnCode code)
    {
         UResponse response;
         *response.mutable_stream()->mutable_stream_identifier()
             = identifier;
         response.set_return_code(code);
         return response;
    };

    // Handle error code
    if (!extraction.has_value())
    {
        if (extraction.error() == UMiniSEED::Packet::ExtractError::NoData)
        {
            return {makeResponse(UResponse::RETURN_CODE_NO_DATA_FOUND)};
        }
        else if (extraction.error() ==
                 UMiniSEED::Packet::ExtractError::TruncatedRecord)
        {
            return {makeResponse(UResponse::RETURN_CODE_INCOMPLETE_DATA)};
        }
        else if (extraction.error() ==
                 UMiniSEED::Packet::ExtractError::InvalidSelection)
        {
            return {makeResponse(UResponse::RETURN_CODE_INVALID_STREAM_IDENTIFIER)};
        }
        else
        {
            throw std::runtime_error("Unhandled extraction error");
        }
    }

    // Initialize the response with a stream
    std::vector<UResponse> responses;
    responses.push_back(makeResponse(UResponse::RETURN_CODE_SUCCESS));
    const auto headerSize = responses.back().ByteSizeLong();
    if (maximumMessageSize <= headerSize)
    {
        throw std::invalid_argument("Maximum message size is too small");
    }
    const auto budget = maximumMessageSize - headerSize;
    size_t used{0};
    for (auto &packet : extraction->packets)
    {
        auto packetMessage = packet.moveToMessage<UAPIV1::Packet>();
        const auto size = packetMessage.ByteSizeLong() + 16; // tag + length prefix
        // This should never happen - needs to map to a server error
        if (size > budget)
        {
            throw std::runtime_error("Packet exceeds maximum message size");
        }
        // We've exceed the budget - tag the message as a continuation,
        // reset our counter, and construct a new stream.
        if (used + size > budget)
        {
            responses.back().set_expect_continuation(true);
            responses.push_back(makeResponse(UResponse::RETURN_CODE_SUCCESS));
            used = 0;
        }
        // Append this packets to this stream
        *responses.back().mutable_stream()->add_packets()
            = std::move(packetMessage);
        used += size;
    }
    extraction->packets.clear();
    return responses;
}
