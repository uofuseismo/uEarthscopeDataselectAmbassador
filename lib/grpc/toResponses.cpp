#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <expected>
#include <stdexcept>
#include <utility>
#include <vector>
#include <google/protobuf/util/time_util.h>
#include "uEarthscopeDataselectAmbassador/grpc/toResponses.hpp"
#include "uEarthscopeDataselectAmbassador/miniseed/packet.hpp"
#include <uEarthscopeDataselectAmbassadorAPI/v1/get_streams_response.pb.h>
#include <uEarthscopeDataselectAmbassadorAPI/v1/packet.pb.h>
#include <uEarthscopeDataselectAmbassadorAPI/v1/stream_request.pb.h>


std::vector<UEarthscopeDataselectAmbassadorAPI::V1::GetStreamsResponse>
UEarthscopeDataselectAmbassador::GRPC::toResponses(
    std::expected<MiniSEED::Packet::Extraction,
    MiniSEED::Packet::ExtractError> &&extraction,
    const UEarthscopeDataselectAmbassadorAPI::V1::StreamRequest &request,
    const size_t maximumMessageSize)
{
    namespace UAPIV1 = UEarthscopeDataselectAmbassadorAPI::V1;
    namespace UMiniSEED = UEarthscopeDataselectAmbassador::MiniSEED;
    using UResponse = UAPIV1::GetStreamsResponse;
    auto makeResponse = [&request](UResponse::ReturnCode code)
    {
         UResponse response;
         *response.mutable_stream()->mutable_stream_identifier()
             = request.stream_identifier();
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

    auto &packets = extraction->packets;
    auto code = UResponse::RETURN_CODE_SUCCESS;
    // Part of the repsonse was truncated - determine if it is relevant to
    // this requested stream.
    if (extraction->payloadTruncated)
    {
        const auto requestedEnd
            = google::protobuf::util::TimeUtil
                    ::TimestampToNanoseconds(request.end_time());
        const auto lastEnd
            = std::ranges::max(packets, {},
                               &MiniSEED::Packet::endTime).endTime();
        const auto rate = packets.back().samplingRate();
        const std::chrono::nanoseconds period
            {rate > 0 ? std::llround(1.e9/rate) : 0};
        // Complete if the next sample would fall outside the window
        if (lastEnd + period <= std::chrono::nanoseconds{requestedEnd})
        {
            code = UResponse::RETURN_CODE_INCOMPLETE_DATA;
        }
    }

    // Build the (streaming) response
    std::vector<UResponse> responses;
    responses.push_back(makeResponse(code));
    const auto budget = maximumMessageSize - responses.back().ByteSizeLong();
    size_t used{0};
    for (auto &packet : packets)
    {
        auto message = packet.moveToMessage<UAPIV1::Packet>();
        const auto size = message.ByteSizeLong() + 16; // tag + length prefix
        if (used > 0 && used + size > budget)
        {
            responses.back().set_expect_continuation(true);
            responses.push_back(makeResponse(code));
            used = 0;
        }
        *responses.back().mutable_stream()->add_packets() = std::move(message);
        used += size;
    }
    packets.clear();
    return responses;
}
