#include <algorithm>
#include <chrono>
#include <cstddef>
#include <expected>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iterator>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>
#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>
#include <google/protobuf/util/time_util.h>
#include <uEarthscopeDataselectAmbassadorAPI/v1/get_streams_response.pb.h>
#include <uEarthscopeDataselectAmbassadorAPI/v1/packet.pb.h>
#include <uEarthscopeDataselectAmbassadorAPI/v1/stream_identifier.pb.h>
#include <uEarthscopeDataselectAmbassadorAPI/v1/stream_request.pb.h>
#include "uEarthscopeDataselectAmbassador/grpc/toResponses.hpp"
#include "uEarthscopeDataselectAmbassador/miniseed/packet.hpp"
#include "uEarthscopeDataselectAmbassador/miniseed/selection.hpp"

using namespace UEarthscopeDataselectAmbassador;
namespace UAPI = UEarthscopeDataselectAmbassadorAPI::V1;
using Response = UAPI::GetStreamsResponse;
using ExtractResult = std::expected<MiniSEED::Packet::Extraction,
                                    MiniSEED::Packet::ExtractError>;

namespace
{

/// 2026-11-25T16:00:00 to 16:02:00 UTC; matches testing/data/uuThreeStations.post
constexpr std::chrono::nanoseconds startTime{std::chrono::seconds{1795622400}};
constexpr std::chrono::nanoseconds endTime{startTime + std::chrono::minutes{2}};
/// Comfortably above anything the fixtures produce
constexpr size_t largeMessageSize{4*1024*1024 - 64*1024};

const std::filesystem::path dataDirectory{TESTING_DATA_DIRECTORY};

std::string readFile(const std::filesystem::path &path)
{
    std::ifstream file{path, std::ios::binary};
    REQUIRE(file.good());
    return {std::istreambuf_iterator<char>{file},
            std::istreambuf_iterator<char>{}};
}

UAPI::StreamRequest makeRequest()
{
    UAPI::StreamRequest request;
    auto *identifier = request.mutable_stream_identifier();
    identifier->set_network("UU");
    identifier->set_station("CTU");
    identifier->set_channel("HHZ");
    identifier->set_location_code("01");
    using google::protobuf::util::TimeUtil;
    *request.mutable_start_time()
        = TimeUtil::NanosecondsToTimestamp(startTime.count());
    *request.mutable_end_time()
        = TimeUtil::NanosecondsToTimestamp(endTime.count());
    return request;
}

/// @result The CTU extraction from the three station fixture.
ExtractResult extractCTU(const UAPI::StreamRequest &request)
{
    static const auto payload = readFile(dataDirectory/"uuThreeStations.mseed");
    auto extraction
        = MiniSEED::Packet::extract(payload, MiniSEED::Selection{request});
    REQUIRE(extraction.has_value());
    REQUIRE(extraction->packets.size() > 3);
    return extraction;
}

/// @result The packets as messages, computed before toResponses moves them.
std::vector<std::string> serializedPackets(const ExtractResult &extraction)
{
    std::vector<std::string> result;
    for (const auto &packet : extraction->packets)
    {
        result.push_back(packet.toMessage<UAPI::Packet>().SerializeAsString());
    }
    return result;
}

/// @result The size of a response carrying only the identifier and a code.
size_t headerSize(const UAPI::StreamIdentifier &identifier)
{
    Response response;
    *response.mutable_stream()->mutable_stream_identifier() = identifier;
    response.set_return_code(Response::RETURN_CODE_SUCCESS);
    return response.ByteSizeLong();
}

bool sameIdentifier(const UAPI::StreamIdentifier &lhs,
                    const UAPI::StreamIdentifier &rhs)
{
    return lhs.SerializeAsString() == rhs.SerializeAsString();
}

}

TEST_CASE("UEarthscopeDataselectAmbassador::GRPC::toResponses errors",
          "[grpc][toResponses]")
{
    const auto request = makeRequest();
    const auto &identifier = request.stream_identifier();
    using ExtractError = MiniSEED::Packet::ExtractError;

    SECTION("stream level errors become a single coded response")
    {
        for (const auto &[error, code] :
             std::vector<std::pair<ExtractError, Response::ReturnCode>>
             {
                 {ExtractError::NoData,
                  Response::RETURN_CODE_NO_DATA_FOUND},
                 {ExtractError::TruncatedRecord,
                  Response::RETURN_CODE_INCOMPLETE_DATA},
                 {ExtractError::InvalidSelection,
                  Response::RETURN_CODE_INVALID_STREAM_IDENTIFIER}
             })
        {
            CAPTURE(static_cast<int> (error));
            const auto responses
                = GRPC::toResponses(ExtractResult{std::unexpected(error)},
                                    identifier, largeMessageSize);
            REQUIRE(responses.size() == 1);
            const auto &response = responses.front();
            REQUIRE(response.return_code() == code);
            REQUIRE_FALSE(response.expect_continuation());
            REQUIRE(response.stream().packets_size() == 0);
            // Clients need the identifier to know which stream had no data
            REQUIRE(sameIdentifier(response.stream().stream_identifier(),
                                   identifier));
        }
    }

    SECTION("payload level errors throw")
    {
        for (const auto error : {ExtractError::MiniSEEDError,
                                 ExtractError::InvalidPacket,
                                 ExtractError::InvalidPayload})
        {
            CAPTURE(static_cast<int> (error));
            REQUIRE_THROWS_AS(
                GRPC::toResponses(ExtractResult{std::unexpected(error)},
                                  identifier, largeMessageSize),
                std::runtime_error);
        }
    }
}

TEST_CASE("UEarthscopeDataselectAmbassador::GRPC::toResponses packing",
          "[grpc][toResponses]")
{
    const auto request = makeRequest();
    const auto &identifier = request.stream_identifier();
    auto extraction = extractCTU(request);
    const auto reference = serializedPackets(extraction);

    SECTION("everything fits in one response")
    {
        const auto responses
            = GRPC::toResponses(std::move(extraction), identifier,
                                largeMessageSize);
        REQUIRE(responses.size() == 1);
        const auto &response = responses.front();
        REQUIRE(response.return_code() == Response::RETURN_CODE_SUCCESS);
        REQUIRE_FALSE(response.expect_continuation());
        REQUIRE(sameIdentifier(response.stream().stream_identifier(),
                               identifier));
        REQUIRE(response.stream().packets_size()
             == static_cast<int> (reference.size()));
        for (int i = 0; i < response.stream().packets_size(); ++i)
        {
            CAPTURE(i);
            REQUIRE(response.stream().packets(i).SerializeAsString()
                 == reference.at(static_cast<size_t> (i)));
        }
    }

    SECTION("a small limit splits the stream into continuations")
    {
        // Room for roughly three packets per message
        size_t largestPacket{0};
        for (const auto &packet : reference)
        {
            largestPacket = std::max(largestPacket, packet.size());
        }
        const auto maximumMessageSize
            = headerSize(identifier) + 3*(largestPacket + 16);
        const auto responses
            // Catch reruns the case per SECTION, so extraction is fresh here
            = GRPC::toResponses(std::move(extraction), identifier, // NOLINT(bugprone-use-after-move)
                                maximumMessageSize);
        REQUIRE(responses.size() > 1);

        std::vector<std::string> received;
        for (size_t i = 0; i < responses.size(); ++i)
        {
            CAPTURE(i);
            const auto &response = responses[i];
            REQUIRE(response.ByteSizeLong() <= maximumMessageSize);
            REQUIRE(response.return_code() == Response::RETURN_CODE_SUCCESS);
            REQUIRE(sameIdentifier(response.stream().stream_identifier(),
                                   identifier));
            // No empty chunks and only the last one ends the stream
            REQUIRE(response.stream().packets_size() > 0);
            REQUIRE(response.expect_continuation()
                 == (i + 1 < responses.size()));
            for (const auto &packet : response.stream().packets())
            {
                received.push_back(packet.SerializeAsString());
            }
        }
        // Nothing lost, duplicated, or reordered across the splits
        REQUIRE(received == reference);

        // Next-fit: a chunk is closed only when the following packet
        // would not have fit in it
        const auto budget = maximumMessageSize - headerSize(identifier);
        for (size_t i = 0; i + 1 < responses.size(); ++i)
        {
            CAPTURE(i);
            size_t used{0};
            for (const auto &packet : responses[i].stream().packets())
            {
                used = used + packet.ByteSizeLong() + 16;
            }
            const auto next
                = responses[i + 1].stream().packets(0).ByteSizeLong() + 16;
            REQUIRE(used <= budget);
            REQUIRE(used + next > budget);
        }
    }
}

TEST_CASE("UEarthscopeDataselectAmbassador::GRPC::toResponses limits",
          "[grpc][toResponses]")
{
    const auto request = makeRequest();
    const auto &identifier = request.stream_identifier();

    SECTION("a limit that cannot hold the header")
    {
        for (const size_t size : {size_t{0}, size_t{1}, headerSize(identifier)})
        {
            CAPTURE(size);
            REQUIRE_THROWS_AS(GRPC::toResponses(extractCTU(request),
                                                identifier, size),
                              std::invalid_argument);
        }
    }

    SECTION("a packet larger than the limit")
    {
        REQUIRE_THROWS_AS(GRPC::toResponses(extractCTU(request), identifier,
                                            headerSize(identifier) + 64),
                          std::runtime_error);
    }
}
