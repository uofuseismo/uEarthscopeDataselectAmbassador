#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <filesystem>
#include <fstream>
#include <ios>
#include <future>
#include <iterator>
#include <map>
#include <mutex>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <google/protobuf/util/time_util.h>
#include <grpcpp/client_context.h>
#include <grpcpp/create_channel.h>
#include <grpcpp/security/credentials.h>
#include <grpcpp/security/server_credentials.h>
#include <grpcpp/server.h>
#include <grpcpp/server_builder.h>
#include <grpcpp/support/interceptor.h>
#include <grpcpp/support/server_interceptor.h>
#include <grpcpp/support/status.h>
#include "uEarthscopeDataselectAmbassador/curlGlobal.hpp"
#include "uEarthscopeDataselectAmbassador/earthscopeClient.hpp"
#include "uEarthscopeDataselectAmbassador/earthscopeClientOptions.hpp"
#include "uEarthscopeDataselectAmbassador/metricsSingleton.hpp"
#include "uEarthscopeDataselectAmbassador/noDataCache.hpp"
#include "uEarthscopeDataselectAmbassador/noDataCacheOptions.hpp"
#include "uEarthscopeDataselectAmbassador/requestQueue.hpp"
#include "uEarthscopeDataselectAmbassador/requestQueueOptions.hpp"
#include "uEarthscopeDataselectAmbassador/grpc/dataService.hpp"
#include "uEarthscopeDataselectAmbassador/grpc/dataServiceOptions.hpp"
#include "uEarthscopeDataselectAmbassador/grpc/requestIdentifierInterceptor.hpp"
#include <uEarthscopeDataselectAmbassadorAPI/v1/service.grpc.pb.h>
#include <uEarthscopeDataselectAmbassadorAPI/v1/stream_request.pb.h>
#include "../scriptedServer.hpp"

// End-to-end tests of the GetStreams reactor: a real gRPC server on a
// loopback port, the real RequestQueue and EarthscopeClient, and a scripted
// stand-in for EarthScope.  Access tokens are not covered here because the
// application only enables them with a server certificate.

using namespace UEarthscopeDataselectAmbassador;
namespace UAPI = UEarthscopeDataselectAmbassadorAPI::V1;
using Code = UAPI::GetStreamsResponse;

namespace
{

/// 2026-11-25T16:00:00 and 16:02:00 UTC; matches testing/data/uu*.post
constexpr std::chrono::nanoseconds START{std::chrono::seconds {1795622400}};
constexpr std::chrono::nanoseconds END{START + std::chrono::minutes {2}};

[[nodiscard]] std::string readFixture(const std::string &name)
{
    const std::filesystem::path path
        = std::filesystem::path {TESTING_DATA_DIRECTORY} / name;
    std::ifstream file{path, std::ios::binary};
    if (!file){throw std::runtime_error("Could not open " + path.string());}
    return {std::istreambuf_iterator<char> {file},
            std::istreambuf_iterator<char> {}};
}

[[nodiscard]] UAPI::StreamRequest makeStream(const std::string &station, // NOLINT(bugprone-easily-swappable-parameters)
                                             const std::string &channel)
{
    using google::protobuf::util::TimeUtil;
    UAPI::StreamRequest stream;
    auto *identifier = stream.mutable_stream_identifier();
    identifier->set_network("UU");
    identifier->set_station(station);
    identifier->set_channel(channel);
    identifier->set_location_code("01");
    *stream.mutable_start_time() = TimeUtil::NanosecondsToTimestamp(START.count());
    *stream.mutable_end_time() = TimeUtil::NanosecondsToTimestamp(END.count());
    return stream;
}

/// @brief The three selections in testing/data/uuThreeStations.post.
[[nodiscard]] UAPI::GetStreamsRequest threeStations()
{
    UAPI::GetStreamsRequest request;
    *request.add_requests() = makeStream("CWU", "EHZ");
    *request.add_requests() = makeStream("CTU", "HHZ");
    *request.add_requests() = makeStream("BMUT", "HHZ");
    return request;
}

struct CallResult
{
    grpc::Status status;
    std::vector<UAPI::GetStreamsResponse> responses;
};

struct Settings
{
    int queueCapacity{8};
    int requestsInFlight{2};
    std::optional<int> requestsPerSecond{std::nullopt};
    std::function<void (const std::string &, const std::chrono::nanoseconds &)>
        routeDurationCallback{nullptr};
    std::shared_ptr<NoDataCache> noDataCache{nullptr};
};

class InterceptorFactory :
    public grpc::experimental::ServerInterceptorFactoryInterface
{
public:
    grpc::experimental::Interceptor *
    CreateServerInterceptor(grpc::experimental::ServerRpcInfo *) override
    {
        return new GRPC::RequestIdentifierInterceptor(128);
    }
};

/// @brief Wires the service the way main does.  Members are declared so
///        that destruction runs server -> service -> queue -> client ->
///        curl -> upstream.
class Fixture
{
public:
    explicit Fixture(const Settings &settings = {})
    {
        EarthscopeClientOptions clientOptions;
        clientOptions.setEndpoint(upstream.endpoint());
        clientOptions.setAccessToken("fake.jwt.token");
        clientOptions.setConnectTimeOut(std::chrono::seconds {2});
        clientOptions.setGetRequestTimeOut(std::chrono::seconds {10});
        clientOptions.setPostRequestTimeOut(std::chrono::seconds {10});
        mClient = std::make_shared<EarthscopeClient>
                  (clientOptions, mCurlGlobal, nullptr);

        RequestQueueOptions queueOptions;
        queueOptions.setMaximumNumberOfRequests(settings.queueCapacity);
        queueOptions.setMaximumNumberOfRequestsInFlight(
            settings.requestsInFlight);
        mQueue = std::make_shared<RequestQueue>(queueOptions, mClient, nullptr);

        GRPC::DataServiceOptions serviceOptions;
        if (settings.requestsPerSecond)
        {
            serviceOptions.setMaximumRequestsPerSecond(
                *settings.requestsPerSecond);
        }
        if (settings.routeDurationCallback)
        {
            serviceOptions.setRouteDurationCallback(
                settings.routeDurationCallback);
        }
        mService = std::make_unique<GRPC::DataService>
                   (serviceOptions, mQueue, settings.noDataCache, nullptr);

        grpc::ServerBuilder builder;
        int port{0};
        builder.AddListeningPort("127.0.0.1:0",
                                 grpc::InsecureServerCredentials(), &port);
        builder.RegisterService(mService.get());
        std::vector
        <
            std::unique_ptr<grpc::experimental::ServerInterceptorFactoryInterface>
        > creators;
        creators.push_back(std::make_unique<InterceptorFactory> ());
        builder.experimental().SetInterceptorCreators(std::move(creators));
        mServer = builder.BuildAndStart();
        if (mServer == nullptr || port == 0)
        {
            throw std::runtime_error("Could not start the gRPC server");
        }
        mStub = UAPI::DataService::NewStub(
            grpc::CreateChannel("127.0.0.1:" + std::to_string(port),
                                grpc::InsecureChannelCredentials()));
    }

    ~Fixture()
    {
        upstream.release();
    }

    Fixture(const Fixture &) = delete;
    Fixture& operator=(const Fixture &) = delete;

    /// @brief Makes a call with a caller-owned context (e.g., to cancel it).
    CallResult call(grpc::ClientContext &context,
                    const UAPI::GetStreamsRequest &request)
    {
        context.AddMetadata("x-request-id", "dataServiceTest");
        auto reader = mStub->GetStreams(&context, request);
        CallResult result;
        UAPI::GetStreamsResponse response;
        while (reader->Read(&response))
        {
            result.responses.push_back(response);
        }
        result.status = reader->Finish();
        return result;
    }

    CallResult call(const UAPI::GetStreamsRequest &request,
                    const std::chrono::milliseconds &deadline
                        = std::chrono::seconds {15})
    {
        grpc::ClientContext context;
        context.set_deadline(std::chrono::system_clock::now() + deadline);
        return call(context, request);
    }

    std::future<CallResult> callAsync(const UAPI::GetStreamsRequest &request)
    {
        return std::async(std::launch::async,
                          [this, request] { return call(request); });
    }

    void shutdown(const std::chrono::milliseconds &deadline)
    {
        mServer->Shutdown(std::chrono::system_clock::now() + deadline);
    }

    Testing::ScriptedServer upstream;
private:
    const CURLGlobal mCurlGlobal;
    std::shared_ptr<EarthscopeClient> mClient;
    std::shared_ptr<RequestQueue> mQueue;
    std::unique_ptr<GRPC::DataService> mService;
    std::unique_ptr<grpc::Server> mServer;
    std::unique_ptr<UAPI::DataService::Stub> mStub;
};

void requireStreams(const CallResult &result,
                    const std::vector<std::pair<std::string,
                                                Code::ReturnCode>> &expected)
{
    INFO(result.status.error_message());
    REQUIRE(result.status.ok());
    REQUIRE(result.responses.size() == expected.size());
    for (size_t i = 0; i < expected.size(); ++i)
    {
        const auto &response = result.responses[i];
        INFO("Stream " << i);
        REQUIRE(response.stream().stream_identifier().station()
             == expected[i].first);
        REQUIRE(response.return_code() == expected[i].second);
        REQUIRE_FALSE(response.expect_continuation());
        if (expected[i].second == Code::RETURN_CODE_SUCCESS)
        {
            REQUIRE(response.stream().packets_size() > 0);
        }
        else
        {
            REQUIRE(response.stream().packets_size() == 0);
        }
    }
}

const std::vector<std::pair<std::string, Code::ReturnCode>> ALL_THREE
{
    {"CWU",  Code::RETURN_CODE_SUCCESS},
    {"CTU",  Code::RETURN_CODE_SUCCESS},
    {"BMUT", Code::RETURN_CODE_SUCCESS}
};

/// @result The route's count in a per-route counter map (0 if absent).
[[nodiscard]] int64_t routeCount(const std::map<std::string, int64_t> &counters)
{
    const auto it = counters.find("GetStreams");
    return it == counters.end() ? 0 : it->second;
}

/// @brief OnDone runs after the client already has its status, so poll.
template<typename Condition>
[[nodiscard]] bool eventually(Condition &&condition)
{
    const auto deadline
        = std::chrono::steady_clock::now() + std::chrono::seconds {3};
    while (std::chrono::steady_clock::now() < deadline)
    {
        if (condition()){return true;}
        std::this_thread::sleep_for(std::chrono::milliseconds {5});
    }
    return condition();
}

}

TEST_CASE("UEarthscopeDataselectAmbassador::GRPC::DataService - data",
          "[grpc][dataService]")
{
    Fixture fixture;

    SECTION("Every stream is returned in request order")
    {
        fixture.upstream.setResponse(200, readFixture("uuThreeStations.mseed"));
        const auto result = fixture.call(threeStations());
        requireStreams(result, ALL_THREE);
        REQUIRE(fixture.upstream.requests() == 1);
        const auto body = fixture.upstream.lastBody();
        REQUIRE(body.find("UU CWU 01 EHZ") != std::string::npos);
        REQUIRE(body.find("UU CTU 01 HHZ") != std::string::npos);
        REQUIRE(body.find("UU BMUT 01 HHZ") != std::string::npos);
        using google::protobuf::util::TimeUtil;
        for (const auto &response : result.responses)
        {
            for (const auto &packet : response.stream().packets())
            {
                REQUIRE(TimeUtil::TimestampToNanoseconds(packet.start_time())
                      < END.count());
            }
        }
    }

    SECTION("A stream absent from the payload is NO_DATA_FOUND")
    {
        fixture.upstream.setResponse(200, readFixture("uuMissingChannel.mseed"));
        UAPI::GetStreamsRequest request;
        *request.add_requests() = makeStream("CWU", "HHZ");
        *request.add_requests() = makeStream("CTU", "HHZ");
        *request.add_requests() = makeStream("BMUT", "HHZ");
        requireStreams(fixture.call(request),
                       {{"CWU",  Code::RETURN_CODE_NO_DATA_FOUND},
                        {"CTU",  Code::RETURN_CODE_SUCCESS},
                        {"BMUT", Code::RETURN_CODE_SUCCESS}});
    }

    SECTION("Upstream no data is NO_DATA_FOUND for every stream")
    {
        // EarthScope ignores nodata=404 on POST, but either can arrive
        const auto status = GENERATE(204, 404);
        fixture.upstream.setResponse(status, "");
        requireStreams(fixture.call(threeStations()),
                       {{"CWU",  Code::RETURN_CODE_NO_DATA_FOUND},
                        {"CTU",  Code::RETURN_CODE_NO_DATA_FOUND},
                        {"BMUT", Code::RETURN_CODE_NO_DATA_FOUND}});
    }
}

TEST_CASE("UEarthscopeDataselectAmbassador::GRPC::DataService - upstream errors",
          "[grpc][dataService]")
{
    const auto [httpStatus, expected] = GENERATE(
        std::pair {400, grpc::StatusCode::INVALID_ARGUMENT},
        std::pair {401, grpc::StatusCode::INTERNAL},
        std::pair {403, grpc::StatusCode::INTERNAL},
        std::pair {413, grpc::StatusCode::RESOURCE_EXHAUSTED},
        std::pair {429, grpc::StatusCode::UNAVAILABLE},
        std::pair {500, grpc::StatusCode::UNAVAILABLE},
        std::pair {503, grpc::StatusCode::UNAVAILABLE});
    Fixture fixture;
    fixture.upstream.setResponse(httpStatus, "Upstream error body");
    const auto result = fixture.call(threeStations());
    INFO("HTTP " << httpStatus << ": " << result.status.error_message());
    REQUIRE(result.status.error_code() == expected);
    REQUIRE(result.responses.empty());
}

TEST_CASE("UEarthscopeDataselectAmbassador::GRPC::DataService - invalid requests",
          "[grpc][dataService]")
{
    Fixture fixture;
    fixture.upstream.setResponse(200, readFixture("uuThreeStations.mseed"));

    SECTION("No streams")
    {
        const auto result = fixture.call(UAPI::GetStreamsRequest {});
        REQUIRE(result.status.error_code() == grpc::StatusCode::INVALID_ARGUMENT);
    }

    SECTION("The client is told which stream is bad")
    {
        auto request = threeStations();
        request.mutable_requests(1)->mutable_stream_identifier()
                                   ->set_station("TOOLONG");
        const auto result = fixture.call(request);
        REQUIRE(result.status.error_code() == grpc::StatusCode::INVALID_ARGUMENT);
        REQUIRE(result.status.error_message()
             == "Stream 1: Station code exceeds 5 characters");
    }

    SECTION("Duplicate streams")
    {
        auto request = threeStations();
        *request.add_requests() = makeStream("CTU", "HHZ");
        const auto result = fixture.call(request);
        REQUIRE(result.status.error_code() == grpc::StatusCode::INVALID_ARGUMENT);
        REQUIRE(result.status.error_message() == "Duplicate request detected");
    }

    REQUIRE(fixture.upstream.requests() == 0);
}

TEST_CASE("UEarthscopeDataselectAmbassador::GRPC::DataService - rate limit",
          "[grpc][dataService]")
{
    Fixture fixture{Settings {.requestsPerSecond = 1}};
    // The limiter runs before validation, so even a bad request spends a token
    const auto first = fixture.call(UAPI::GetStreamsRequest {});
    REQUIRE(first.status.error_code() == grpc::StatusCode::INVALID_ARGUMENT);
    const auto second = fixture.call(threeStations());
    REQUIRE(second.status.error_code() == grpc::StatusCode::RESOURCE_EXHAUSTED);
    REQUIRE(fixture.upstream.requests() == 0);
}

TEST_CASE("UEarthscopeDataselectAmbassador::GRPC::DataService - queue limits",
          "[grpc][dataService][queue]")
{
    SECTION("No more than requestsInFlight reach EarthScope at once")
    {
        Fixture fixture{Settings {.queueCapacity = 8, .requestsInFlight = 2}};
        fixture.upstream.setResponse(200, readFixture("uuThreeStations.mseed"));
        fixture.upstream.hold();
        std::vector<std::future<CallResult>> calls;
        calls.reserve(4);
        for (int i = 0; i < 4; ++i)
        {
            calls.push_back(fixture.callAsync(threeStations()));
        }
        REQUIRE(fixture.upstream.waitForActive(2));
        std::this_thread::sleep_for(std::chrono::milliseconds {250});
        REQUIRE(fixture.upstream.active() == 2);
        fixture.upstream.release();
        for (auto &call : calls){requireStreams(call.get(), ALL_THREE);}
        REQUIRE(fixture.upstream.peakActive() == 2);
        REQUIRE(fixture.upstream.requests() == 4);
    }

    SECTION("A full queue rejects with RESOURCE_EXHAUSTED")
    {
        Fixture fixture{Settings {.queueCapacity = 1, .requestsInFlight = 1}};
        fixture.upstream.setResponse(200, readFixture("uuThreeStations.mseed"));
        fixture.upstream.hold();
        auto inFlight = fixture.callAsync(threeStations());
        REQUIRE(fixture.upstream.waitForActive(1));
        auto queued = fixture.callAsync(threeStations());
        std::this_thread::sleep_for(std::chrono::milliseconds {250});
        const auto rejected = fixture.call(threeStations());
        REQUIRE(rejected.status.error_code()
             == grpc::StatusCode::RESOURCE_EXHAUSTED);
        fixture.upstream.release();
        requireStreams(inFlight.get(), ALL_THREE);
        requireStreams(queued.get(), ALL_THREE);
        REQUIRE(fixture.upstream.requests() == 2);
    }
}

TEST_CASE("UEarthscopeDataselectAmbassador::GRPC::DataService - cancellation",
          "[grpc][dataService][cancel]")
{
    Fixture fixture{Settings {.queueCapacity = 4, .requestsInFlight = 1}};
    fixture.upstream.setResponse(200, readFixture("uuThreeStations.mseed"));

    SECTION("A cancelled queued request never reaches EarthScope")
    {
        fixture.upstream.hold();
        auto inFlight = fixture.callAsync(threeStations());
        REQUIRE(fixture.upstream.waitForActive(1));
        grpc::ClientContext context;
        auto queued = std::async(std::launch::async, [&]
        {
            return fixture.call(context, threeStations());
        });
        std::this_thread::sleep_for(std::chrono::milliseconds {250});
        context.TryCancel();
        REQUIRE(queued.get().status.error_code() == grpc::StatusCode::CANCELLED);
        fixture.upstream.release();
        requireStreams(inFlight.get(), ALL_THREE);
        // The worker now dequeues the cancelled job; it must not go upstream
        requireStreams(fixture.call(threeStations()), ALL_THREE);
        REQUIRE(fixture.upstream.requests() == 2);
    }

    SECTION("A deadline that expires in flight aborts the upstream request")
    {
        fixture.upstream.hold();
        const auto expired
            = fixture.call(threeStations(), std::chrono::milliseconds {300});
        REQUIRE(expired.status.error_code()
             == grpc::StatusCode::DEADLINE_EXCEEDED);
        // curl notices the stop within about a second, while still held
        REQUIRE(fixture.upstream.waitForAbandoned(1));
        fixture.upstream.release();
        requireStreams(fixture.call(threeStations()), ALL_THREE);
        REQUIRE(fixture.upstream.requests() == 2);
    }

    SECTION("Cancelling an in-flight request frees the worker")
    {
        fixture.upstream.hold();
        grpc::ClientContext context;
        auto inFlight = std::async(std::launch::async, [&]
        {
            return fixture.call(context, threeStations());
        });
        REQUIRE(fixture.upstream.waitForActive(1));
        auto next = fixture.callAsync(threeStations());
        context.TryCancel();
        REQUIRE(inFlight.get().status.error_code()
             == grpc::StatusCode::CANCELLED);
        REQUIRE(fixture.upstream.waitForAbandoned(1));
        // With one worker, the next request only reaches EarthScope once
        // the cancelled transfer has been aborted, and nothing was released
        REQUIRE(fixture.upstream.waitForActive(1));
        REQUIRE(fixture.upstream.requests() == 2);
        fixture.upstream.release();
        requireStreams(next.get(), ALL_THREE);
    }
}

TEST_CASE("UEarthscopeDataselectAmbassador::GRPC::DataService - shutdown",
          "[grpc][dataService][shutdown]")
{
    Fixture fixture{Settings {.queueCapacity = 4, .requestsInFlight = 1}};
    fixture.upstream.setResponse(200, readFixture("uuThreeStations.mseed"));
    fixture.upstream.hold();
    auto inFlight = fixture.callAsync(threeStations());
    REQUIRE(fixture.upstream.waitForActive(1));

    // Shutdown cancels the call at its deadline; the cancel aborts the
    // upstream transfer, so Shutdown finishes while EarthScope is still silent
    const auto start = std::chrono::steady_clock::now();
    fixture.shutdown(std::chrono::milliseconds {200});
    const auto elapsed = std::chrono::steady_clock::now() - start;
    REQUIRE(elapsed < std::chrono::milliseconds {2500});
    REQUIRE(fixture.upstream.waitForAbandoned(1));
    const auto result = inFlight.get();
    INFO(result.status.error_message());
    REQUIRE_FALSE(result.status.ok());
}

TEST_CASE("UEarthscopeDataselectAmbassador::GRPC::DataService - metrics",
          "[grpc][dataService][metrics]")
{
    auto &metrics = Metrics::MetricsSingleton::getInstance();
    metrics.resetMetrics();
    const auto successes = [&]{ return routeCount(metrics.getSuccessCounters()); };
    const auto clientErrors
        = [&]{ return routeCount(metrics.getClientErrorCounters()); };
    const auto serverErrors
        = [&]{ return routeCount(metrics.getServerErrorCounters()); };

    SECTION("Each RPC is counted once by outcome")
    {
        Fixture fixture;
        fixture.upstream.setResponse(200, readFixture("uuThreeStations.mseed"));
        requireStreams(fixture.call(threeStations()), ALL_THREE);
        REQUIRE(fixture.call(UAPI::GetStreamsRequest {}).status.error_code()
             == grpc::StatusCode::INVALID_ARGUMENT);
        fixture.upstream.setResponse(500, "Upstream error body");
        REQUIRE(fixture.call(threeStations()).status.error_code()
             == grpc::StatusCode::UNAVAILABLE);
        REQUIRE(eventually([&]
        {
            return successes() == 1 && clientErrors() == 1 && serverErrors() == 1;
        }));
        REQUIRE(metrics.getRateLimitedRequestsCount() == 0);
        // A caller's problems are not our EarthScope credentials' problems
        REQUIRE(metrics.getClientUnauthorizedCounts() == 0);
    }

    SECTION("Only successful RPCs report a duration")
    {
        std::mutex mutex;
        std::vector<std::pair<std::string, std::chrono::nanoseconds>> durations;
        Fixture fixture{Settings
        {
            .routeDurationCallback = [&](const std::string &route,
                                         const std::chrono::nanoseconds &duration)
            {
                const std::scoped_lock lock{mutex};
                durations.emplace_back(route, duration);
            }
        }};
        fixture.upstream.setResponse(200, readFixture("uuThreeStations.mseed"));
        const auto start = std::chrono::steady_clock::now();
        requireStreams(fixture.call(threeStations()), ALL_THREE);
        const auto upperBound = std::chrono::steady_clock::now() - start;
        REQUIRE(fixture.call(UAPI::GetStreamsRequest {}).status.error_code()
             == grpc::StatusCode::INVALID_ARGUMENT);
        fixture.upstream.setResponse(500, "Upstream error body");
        REQUIRE(fixture.call(threeStations()).status.error_code()
             == grpc::StatusCode::UNAVAILABLE);
        REQUIRE(eventually([&]
        {
            return successes() == 1 && clientErrors() == 1 && serverErrors() == 1;
        }));
        const std::scoped_lock lock{mutex};
        REQUIRE(durations.size() == 1);
        REQUIRE(durations.front().first == "GetStreams");
        REQUIRE(durations.front().second > std::chrono::nanoseconds::zero());
        // OnDone can trail the client's Finish by a little
        REQUIRE(durations.front().second < upperBound + std::chrono::seconds {1});
    }

    SECTION("EarthScope rejecting our credentials is a server error")
    {
        Fixture fixture;
        fixture.upstream.setResponse(401, "Unauthorized");
        REQUIRE(fixture.call(threeStations()).status.error_code()
             == grpc::StatusCode::INTERNAL);
        REQUIRE(eventually([&]{ return serverErrors() == 1; }));
        REQUIRE(metrics.getClientUnauthorizedCounts() == 1);
        REQUIRE(clientErrors() == 0);
    }

    SECTION("A rate-limited RPC is a client error and a rate-limit rejection")
    {
        Fixture fixture{Settings {.requestsPerSecond = 1}};
        fixture.upstream.setResponse(200, readFixture("uuThreeStations.mseed"));
        requireStreams(fixture.call(threeStations()), ALL_THREE);
        REQUIRE(fixture.call(threeStations()).status.error_code()
             == grpc::StatusCode::RESOURCE_EXHAUSTED);
        REQUIRE(eventually([&]
        {
            return successes() == 1 && clientErrors() == 1;
        }));
        REQUIRE(metrics.getRateLimitedRequestsCount() == 1);
        REQUIRE(serverErrors() == 0);
    }

    SECTION("A queued RPC cancelled by the caller is counted as cancelled once")
    {
        Fixture fixture{Settings {.queueCapacity = 4, .requestsInFlight = 1}};
        fixture.upstream.setResponse(200, readFixture("uuThreeStations.mseed"));
        fixture.upstream.hold();
        auto inFlight = fixture.callAsync(threeStations());
        REQUIRE(fixture.upstream.waitForActive(1));
        grpc::ClientContext context;
        auto queued = std::async(std::launch::async, [&]
        {
            return fixture.call(context, threeStations());
        });
        std::this_thread::sleep_for(std::chrono::milliseconds {250});
        context.TryCancel();
        REQUIRE(queued.get().status.error_code() == grpc::StatusCode::CANCELLED);
        fixture.upstream.release();
        requireStreams(inFlight.get(), ALL_THREE);
        REQUIRE(eventually([&]
        {
            return successes() == 1 && clientErrors() == 1;
        }));
        REQUIRE(metrics.getNumberOfCancelledRequests() == 1);
        REQUIRE(serverErrors() == 0);
    }
    metrics.resetMetrics();
}

TEST_CASE("UEarthscopeDataselectAmbassador::GRPC::DataServiceOptions - route duration callback",
          "[grpc][dataServiceOptions]")
{
    GRPC::DataServiceOptions options;
    // The default is a callable no-op, so the reactor never checks it
    const auto defaultCallback = options.getRouteDurationCallback();
    REQUIRE(static_cast<bool> (defaultCallback));
    REQUIRE_NOTHROW(defaultCallback("GetStreams", std::chrono::seconds {1}));

    REQUIRE_THROWS_AS(options.setRouteDurationCallback({}),
                      std::invalid_argument);
    REQUIRE(static_cast<bool> (options.getRouteDurationCallback()));

    int calls{0};
    options.setRouteDurationCallback(
        [&calls](const std::string &, const std::chrono::nanoseconds &)
        {
            ++calls;
        });
    options.getRouteDurationCallback()("GetStreams", std::chrono::seconds {1});
    REQUIRE(calls == 1);
}

namespace
{
[[nodiscard]] std::shared_ptr<NoDataCache> makeNoDataCache()
{
    NoDataCacheOptions options;
    options.setMaximumNumberOfEntries(100);
    options.setTimeToLive(std::chrono::minutes {1});
    return std::make_shared<NoDataCache> (options);
}
}

TEST_CASE("UEarthscopeDataselectAmbassador::GRPC::DataService - no data cache",
          "[grpc][dataService][noDataCache]")
{
    auto &metrics = Metrics::MetricsSingleton::getInstance();
    metrics.resetMetrics();
    Fixture fixture{Settings {.noDataCache = makeNoDataCache()}};
    const std::vector<std::pair<std::string, Code::ReturnCode>> NONE_OF_THREE
    {
        {"CWU",  Code::RETURN_CODE_NO_DATA_FOUND},
        {"CTU",  Code::RETURN_CODE_NO_DATA_FOUND},
        {"BMUT", Code::RETURN_CODE_NO_DATA_FOUND}
    };

    SECTION("A repeated no-data request never goes upstream")
    {
        const auto status = GENERATE(204, 404);
        fixture.upstream.setResponse(status, "");
        requireStreams(fixture.call(threeStations()), NONE_OF_THREE);
        REQUIRE(fixture.upstream.requests() == 1);
        requireStreams(fixture.call(threeStations()), NONE_OF_THREE);
        REQUIRE(fixture.upstream.requests() == 1);
        REQUIRE(metrics.get204CacheHitCount() == 3);
        REQUIRE(metrics.getEarthscope204ResponseCounts() == 1);
        REQUIRE(eventually([&]{ return routeCount(metrics.getSuccessCounters()) == 2; }));
    }

    SECTION("Only uncached streams go upstream and order is kept")
    {
        fixture.upstream.setResponse(204, "");
        UAPI::GetStreamsRequest first;
        *first.add_requests() = makeStream("CWU", "HHZ");
        requireStreams(fixture.call(first),
                       {{"CWU", Code::RETURN_CODE_NO_DATA_FOUND}});
        // The fake answers with whatever it holds, so hold no CWU HHZ, as
        // EarthScope wouldn't when it isn't asked for it
        fixture.upstream.setResponse(200, readFixture("uuMissingChannel.mseed"));
        UAPI::GetStreamsRequest request;
        *request.add_requests() = makeStream("CWU", "HHZ");
        *request.add_requests() = makeStream("CTU", "HHZ");
        *request.add_requests() = makeStream("BMUT", "HHZ");
        requireStreams(fixture.call(request),
                       {{"CWU",  Code::RETURN_CODE_NO_DATA_FOUND},
                        {"CTU",  Code::RETURN_CODE_SUCCESS},
                        {"BMUT", Code::RETURN_CODE_SUCCESS}});
        REQUIRE(fixture.upstream.requests() == 2);
        const auto body = fixture.upstream.lastBody();
        REQUIRE(body.find("CWU") == std::string::npos);
        REQUIRE(body.find("UU CTU 01 HHZ") != std::string::npos);
        REQUIRE(body.find("UU BMUT 01 HHZ") != std::string::npos);
        REQUIRE(metrics.get204CacheHitCount() == 1);
        REQUIRE(metrics.getEarthscope204ResponseCounts() == 1);
    }

    SECTION("A stream missing from a 200 is not cached")
    {
        fixture.upstream.setResponse(200, readFixture("uuMissingChannel.mseed"));
        UAPI::GetStreamsRequest request;
        *request.add_requests() = makeStream("CWU", "HHZ");
        *request.add_requests() = makeStream("CTU", "HHZ");
        *request.add_requests() = makeStream("BMUT", "HHZ");
        const std::vector<std::pair<std::string, Code::ReturnCode>> expected
        {
            {"CWU",  Code::RETURN_CODE_NO_DATA_FOUND},
            {"CTU",  Code::RETURN_CODE_SUCCESS},
            {"BMUT", Code::RETURN_CODE_SUCCESS}
        };
        requireStreams(fixture.call(request), expected);
        requireStreams(fixture.call(request), expected);
        REQUIRE(fixture.upstream.requests() == 2);
        REQUIRE(fixture.upstream.lastBody().find("UU CWU 01 HHZ")
             != std::string::npos);
        REQUIRE(metrics.get204CacheHitCount() == 0);
        REQUIRE(metrics.getEarthscope204ResponseCounts() == 0);
    }

    SECTION("Duplicates are rejected even when every stream is cached")
    {
        fixture.upstream.setResponse(204, "");
        UAPI::GetStreamsRequest single;
        *single.add_requests() = makeStream("CTU", "HHZ");
        requireStreams(fixture.call(single),
                       {{"CTU", Code::RETURN_CODE_NO_DATA_FOUND}});
        auto duplicate = single;
        *duplicate.add_requests() = makeStream("CTU", "HHZ");
        const auto result = fixture.call(duplicate);
        REQUIRE(result.status.error_code() == grpc::StatusCode::INVALID_ARGUMENT);
        REQUIRE(fixture.upstream.requests() == 1);
        REQUIRE(metrics.get204CacheHitCount() == 0);
    }

    SECTION("Upstream errors are not cached")
    {
        fixture.upstream.setResponse(503, "Busy");
        REQUIRE(fixture.call(threeStations()).status.error_code()
             == grpc::StatusCode::UNAVAILABLE);
        REQUIRE(fixture.upstream.requests() == 2); // The client retries a 503
        fixture.upstream.setResponse(200, readFixture("uuThreeStations.mseed"));
        requireStreams(fixture.call(threeStations()), ALL_THREE);
        REQUIRE(fixture.upstream.requests() == 3);
        REQUIRE(metrics.get204CacheHitCount() == 0);
    }
    metrics.resetMetrics();
}

TEST_CASE("UEarthscopeDataselectAmbassador::GRPC::DataService - upstream retry",
          "[grpc][dataService][retry]")
{
    // The client retries before the reactor streams anything, so the caller
    // never sees the bad first attempt
    using Delivery = Testing::ScriptedServer::Delivery;
    Fixture fixture;
    const auto good = readFixture("uuThreeStations.mseed");
    fixture.upstream.setResponse(200, good);

    SECTION("A truncated first payload")
    {
        fixture.upstream.enqueue(200, good.substr(0, good.size() - 100));
        requireStreams(fixture.call(threeStations()), ALL_THREE);
        REQUIRE(fixture.upstream.requests() == 2);
    }

    SECTION("A dropped first connection")
    {
        fixture.upstream.enqueue(200, good, Delivery::CutBody);
        requireStreams(fixture.call(threeStations()), ALL_THREE);
        REQUIRE(fixture.upstream.requests() == 2);
    }

    SECTION("A payload truncated twice is passed on with what survived")
    {
        // By design (no end-time heuristic) a stream that still has whole
        // records is SUCCESS; INCOMPLETE_DATA is only for a stream with none
        const auto full = fixture.call(threeStations());
        fixture.upstream.setResponse(200, good.substr(0, good.size() - 100));
        const auto cut = fixture.call(threeStations());
        requireStreams(cut, ALL_THREE);
        int fewer{0};
        for (size_t i = 0; i < cut.responses.size(); ++i)
        {
            if (cut.responses[i].stream().packets_size() <
                full.responses[i].stream().packets_size())
            {
                ++fewer;
            }
        }
        REQUIRE(fewer == 1);
        REQUIRE(fixture.upstream.requests() == 3);
    }
}
