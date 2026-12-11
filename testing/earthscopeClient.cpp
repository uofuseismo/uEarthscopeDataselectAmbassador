#include <chrono>
#include <filesystem>
#include <fstream>
#include <ios>
#include <iterator>
#include <stdexcept>
#include <stop_token>
#include <thread>
#include <string>
#include <tuple>
#include <utility>
#include <vector>
#include <catch2/catch_message.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include "uEarthscopeDataselectAmbassador/bulkRequest.hpp"
#include "uEarthscopeDataselectAmbassador/curlGlobal.hpp"
#include "uEarthscopeDataselectAmbassador/earthscopeClient.hpp"
#include "uEarthscopeDataselectAmbassador/earthscopeClientOptions.hpp"
#include "uEarthscopeDataselectAmbassador/fileMonitorOptions.hpp"
#include "uEarthscopeDataselectAmbassador/metricsSingleton.hpp"
#include "uEarthscopeDataselectAmbassador/request.hpp"
#include "fakeServer.hpp"
#include "scriptedServer.hpp"
#include "temporaryDirectory.hpp"

using namespace UEarthscopeDataselectAmbassador;

namespace
{
[[nodiscard]] EarthscopeClientOptions makeOptions()
{
    EarthscopeClientOptions options;
    // Port 1 on loopback: nothing listens, so connect is refused immediately
    options.setEndpoint("http://127.0.0.1:1/fdsnws/dataselect/1");
    options.setLegacyCredentials(std::pair {std::string {"fake.user"},
                                            std::string {"notARealPassword"}});
    options.setConnectTimeOut(std::chrono::seconds {2});
    options.setGetRequestTimeOut(std::chrono::seconds {2});
    options.setPostRequestTimeOut(std::chrono::seconds {2});
    return options;
}

[[nodiscard]] BulkRequest makeBulkRequest()
{
    return BulkRequest{"quality=B\n"
                       "IU ANMO 00 BHZ 2024-01-01T00:00:00 2024-01-01T00:10:00\n"
                       "UU CTU 01 HHZ 2024-01-01T00:00:00 2024-01-01T00:10:00\n"};
}

[[nodiscard]] std::string readFile(const std::filesystem::path &path)
{
    std::ifstream file{path, std::ios::binary};
    if (!file){throw std::runtime_error("Could not open " + path.string());}
    return {std::istreambuf_iterator<char> {file},
            std::istreambuf_iterator<char> {}};
}

[[nodiscard]] Request makeRequest()
{
    return Request{"net=IU&sta=ANMO&loc=00&cha=BHZ"
                   "&start=2024-01-01T00:00:00&end=2024-01-01T00:10:00"};
}
}

TEST_CASE("UEarthscopeDataselectAmbassador::EarthscopeClient", "[client]")
{
    const CURLGlobal curlGlobal;

    SECTION("Requires credentials")
    {
        const EarthscopeClientOptions options;
        REQUIRE_THROWS_AS(EarthscopeClient(options, curlGlobal, nullptr),
                          std::invalid_argument);
    }

    SECTION("Initialized client attempts the transfer")
    {
        const EarthscopeClient client{makeOptions(), curlGlobal, nullptr};
        REQUIRE(client.isInitialized());
        const auto result = client.get(makeRequest());
        REQUIRE_FALSE(result.has_value());
        REQUIRE(result.error() == EarthscopeClient::Error::ConnectionFailure);
    }

    SECTION("Token mode attempts the transfer too")
    {
        auto options = makeOptions();
        options.setAccessToken("fake.jwt.token");
        const EarthscopeClient client{options, curlGlobal, nullptr};
        const auto result = client.get(makeRequest());
        REQUIRE_FALSE(result.has_value());
        REQUIRE(result.error() == EarthscopeClient::Error::ConnectionFailure);
    }
}

// EarthScope's origin sometimes sits ~21 s before the first byte.  The
// low-speed limit (no bytes for 5 s) should end each stalled attempt well
// before the request timeout, and the client should retry once.
TEST_CASE("UEarthscopeDataselectAmbassador::EarthscopeClient - stalls",
          "[client][stall]")
{
    using Testing::FakeServer;
    const CURLGlobal curlGlobal;
    auto options = makeOptions();
    options.setGetRequestTimeOut(std::chrono::seconds {30});
    options.setPostRequestTimeOut(std::chrono::seconds {30});

    SECTION("A stalled attempt is retried and the retry succeeds")
    {
        const FakeServer server{FakeServer::Mode::StallThenRespond};
        options.setEndpoint(server.endpoint());
        const EarthscopeClient client{options, curlGlobal, nullptr};
        const auto start = std::chrono::steady_clock::now();
        const auto result = client.get(makeRequest());
        const auto elapsed = std::chrono::steady_clock::now() - start;
        REQUIRE(result.has_value());
        REQUIRE(result->status == 200);
        REQUIRE(result->payload == FakeServer::PAYLOAD);
        REQUIRE(server.connections() == 2);
        REQUIRE(elapsed < std::chrono::seconds {10});
    }

    SECTION("A stalled POST is retried and the retry succeeds")
    {
        // Token auth is single pass; digest would add a probe connection
        const FakeServer server{FakeServer::Mode::StallThenRespond};
        options.setEndpoint(server.endpoint());
        options.setAccessToken("fake.jwt.token");
        const EarthscopeClient client{options, curlGlobal, nullptr};
        const auto result = client.post(makeBulkRequest());
        REQUIRE(result.has_value());
        REQUIRE(result->status == 200);
        REQUIRE(server.connections() == 2);
        REQUIRE(server.lastRequest().body == makeBulkRequest().toString());
    }

    SECTION("Two stalls give up as timed out, well before the request timeout")
    {
        const FakeServer server{FakeServer::Mode::Stall};
        options.setEndpoint(server.endpoint());
        const EarthscopeClient client{options, curlGlobal, nullptr};
        const auto start = std::chrono::steady_clock::now();
        const auto result = client.get(makeRequest());
        const auto elapsed = std::chrono::steady_clock::now() - start;
        REQUIRE_FALSE(result.has_value());
        REQUIRE(result.error() == EarthscopeClient::Error::TimedOut);
        REQUIRE(server.connections() == 2);
        REQUIRE(elapsed < std::chrono::seconds {15});
    }
}

// What actually goes over the wire to EarthScope.
TEST_CASE("UEarthscopeDataselectAmbassador::EarthscopeClient - wire",
          "[client][wire]")
{
    using Testing::FakeServer;
    const CURLGlobal curlGlobal;
    auto options = makeOptions();
    const FakeServer server{FakeServer::Mode::Respond};
    options.setEndpoint(server.endpoint());
    const std::string path{"/fdsnws/dataselect/1/"};
    const std::string query{makeRequest().toString()};

    SECTION("Legacy credentials GET /queryauth with the canonical query")
    {
        const EarthscopeClient client{options, curlGlobal, nullptr};
        const auto result = client.get(makeRequest());
        REQUIRE(result.has_value());
        REQUIRE(result->status == 200);
        REQUIRE(result->payload == FakeServer::PAYLOAD);
        const auto request = server.lastRequest();
        REQUIRE(request.method == "GET");
        REQUIRE(request.target == path + "queryauth?" + query);
        REQUIRE(request.body.empty());
    }

    SECTION("A token GETs /query with the canonical query")
    {
        options.setAccessToken("fake.jwt.token");
        const EarthscopeClient client{options, curlGlobal, nullptr};
        const auto result = client.get(makeRequest());
        REQUIRE(result.has_value());
        const auto request = server.lastRequest();
        REQUIRE(request.method == "GET");
        REQUIRE(request.target == path + "query?" + query);
    }
}

TEST_CASE("UEarthscopeDataselectAmbassador::EarthscopeClient - POST wire",
          "[client][wire]")
{
    using Testing::FakeServer;
    const CURLGlobal curlGlobal;
    auto options = makeOptions();
    const FakeServer server{FakeServer::Mode::Respond};
    options.setEndpoint(server.endpoint());
    const std::string path{"/fdsnws/dataselect/1/"};
    const auto bulk = makeBulkRequest();

    SECTION("Legacy credentials POST the canonical body to /queryauth")
    {
        const EarthscopeClient client{options, curlGlobal, nullptr};
        const auto result = client.post(bulk);
        REQUIRE(result.has_value());
        REQUIRE(result->status == 200);
        REQUIRE(result->payload == FakeServer::PAYLOAD);
        const auto request = server.lastRequest();
        REQUIRE(request.method == "POST");
        REQUIRE(request.target == path + "queryauth");
        REQUIRE(request.body == bulk.toString());
        // Digest is multi-pass: curl probes with an empty POST before
        // sending the body, so the body isn't sent twice after a 401
        REQUIRE(server.connections() == 2);
        // Retired options never go upstream
        REQUIRE(request.body.find("quality") == std::string::npos);
    }

    SECTION("A token POSTs to /query")
    {
        options.setAccessToken("fake.jwt.token");
        const EarthscopeClient client{options, curlGlobal, nullptr};
        const auto result = client.post(bulk);
        REQUIRE(result.has_value());
        const auto request = server.lastRequest();
        REQUIRE(request.method == "POST");
        REQUIRE(request.target == path + "query");
        REQUIRE(request.body == bulk.toString());
        REQUIRE(server.connections() == 1);
    }

    SECTION("A GET after a POST on a new handle is still a GET")
    {
        const EarthscopeClient client{options, curlGlobal, nullptr};
        REQUIRE(client.post(bulk).has_value());
        REQUIRE(client.get(makeRequest()).has_value());
        const auto request = server.lastRequest();
        REQUIRE(request.method == "GET");
        REQUIRE(request.body.empty());
    }

    SECTION("An empty bulk request never reaches the server")
    {
        const EarthscopeClient client{options, curlGlobal, nullptr};
        const auto result = client.post(BulkRequest{});
        REQUIRE_FALSE(result.has_value());
        REQUIRE(result.error() == EarthscopeClient::Error::InvalidRequest);
        REQUIRE(server.connections() == 0);
    }
}

// A stop token aborts a transfer that is stuck waiting on the origin.
TEST_CASE("UEarthscopeDataselectAmbassador::EarthscopeClient - cancellation",
          "[client][cancel]")
{
    using Testing::FakeServer;
    const CURLGlobal curlGlobal;
    auto options = makeOptions();
    options.setAccessToken("fake.jwt.token");
    options.setGetRequestTimeOut(std::chrono::seconds {30});
    options.setPostRequestTimeOut(std::chrono::seconds {30});

    SECTION("A stop mid-transfer aborts promptly and is not retried")
    {
        const FakeServer server{FakeServer::Mode::Stall};
        options.setEndpoint(server.endpoint());
        const EarthscopeClient client{options, curlGlobal, nullptr};
        std::stop_source stopSource;
        const std::jthread stopper{[&stopSource]
        {
            std::this_thread::sleep_for(std::chrono::milliseconds {300});
            stopSource.request_stop();
        }};
        const auto start = std::chrono::steady_clock::now();
        const auto result = client.post(makeBulkRequest(),
                                        stopSource.get_token());
        const auto elapsed = std::chrono::steady_clock::now() - start;
        REQUIRE_FALSE(result.has_value());
        REQUIRE(result.error() == EarthscopeClient::Error::Cancelled);
        // Well before the 5 s stall detector or the 30 s timeout
        REQUIRE(elapsed < std::chrono::milliseconds {2500});
        REQUIRE(server.connections() == 1);
    }

    SECTION("An already stopped token never connects")
    {
        const FakeServer server{FakeServer::Mode::Respond};
        options.setEndpoint(server.endpoint());
        const EarthscopeClient client{options, curlGlobal, nullptr};
        const std::stop_source stopSource;
        stopSource.request_stop();
        const auto result = client.get(makeRequest(), stopSource.get_token());
        REQUIRE_FALSE(result.has_value());
        REQUIRE(result.error() == EarthscopeClient::Error::Cancelled);
        REQUIRE(server.connections() == 0);
    }

    SECTION("An unstopped token doesn't change a normal transfer")
    {
        const FakeServer server{FakeServer::Mode::Respond};
        options.setEndpoint(server.endpoint());
        const EarthscopeClient client{options, curlGlobal, nullptr};
        const std::stop_source stopSource;
        const auto result = client.get(makeRequest(), stopSource.get_token());
        REQUIRE(result.has_value());
        REQUIRE(result->payload == FakeServer::PAYLOAD);
    }
}

TEST_CASE("UEarthscopeDataselectAmbassador::EarthscopeClient - unauthorized metric",
          "[client][metrics]")
{
    // Counted here, in the library, so the HTTP and gRPC servers both see it
    const auto status = GENERATE(200, 401, 403);
    const bool isGet = GENERATE(true, false);
    Testing::ScriptedServer upstream;
    // A 200 has to be real miniSEED or the client retries it
    upstream.setResponse(status, status == 200 ?
                         readFile(std::filesystem::path {TESTING_DATA_DIRECTORY}
                                  /"uuThreeStations.mseed") : "");
    const CURLGlobal curlGlobal;
    auto options = makeOptions();
    options.setEndpoint(upstream.endpoint());
    options.setAccessToken("fake.jwt.token");
    const EarthscopeClient client{options, curlGlobal, nullptr};

    auto &metrics = Metrics::MetricsSingleton::getInstance();
    metrics.resetMetrics();
    const auto result = isGet ? client.get(makeRequest())
                              : client.post(makeBulkRequest());
    INFO((isGet ? "GET " : "POST ") << status);
    REQUIRE(result.has_value());
    REQUIRE(result->status == status);
    REQUIRE(upstream.requests() == 1);
    REQUIRE(metrics.getClientUnauthorizedCounts() == (status == 200 ? 0 : 1));
    metrics.resetMetrics();
}

TEST_CASE("UEarthscopeDataselectAmbassador::EarthscopeClient - retries",
          "[client][retry]")
{
    using Delivery = Testing::ScriptedServer::Delivery;
    const auto good = readFile(std::filesystem::path {TESTING_DATA_DIRECTORY}
                              /"uuThreeStations.mseed");
    Testing::ScriptedServer upstream;
    upstream.setResponse(200, good);
    const CURLGlobal curlGlobal;
    auto options = makeOptions();
    options.setEndpoint(upstream.endpoint());
    options.setAccessToken("fake.jwt.token");
    const EarthscopeClient client{options, curlGlobal, nullptr};
    auto &metrics = Metrics::MetricsSingleton::getInstance();
    metrics.resetMetrics();
    const bool isGet = GENERATE(true, false);
    const auto fetch = [&]
    {
        return isGet ? client.get(makeRequest()) : client.post(makeBulkRequest());
    };

    SECTION("One bad first attempt is retried and the second is returned")
    {
        auto truncated = good;
        truncated.resize(truncated.size() - 100);
        const auto [status, body, delivery] = GENERATE_COPY(
            std::tuple {502, std::string {"Bad gateway"}, Delivery::Respond},
            std::tuple {503, std::string {"Busy"}, Delivery::Respond},
            std::tuple {504, std::string {"Gateway timeout"}, Delivery::Respond},
            std::tuple {200, truncated, Delivery::Respond},
            std::tuple {200, good, Delivery::CutBody},
            std::tuple {200, good, Delivery::CloseWithoutReply});
        upstream.enqueue(status, body, delivery);
        const auto result = fetch();
        INFO((isGet ? "GET " : "POST ") << status << " "
             << static_cast<int> (delivery));
        REQUIRE(result.has_value());
        REQUIRE(result->status == 200);
        REQUIRE(result->payload == good);
        REQUIRE(upstream.requests() == 2);
        REQUIRE(metrics.getEarthscopeRequestsCount() == 2);
        REQUIRE(metrics.getEarthscopeRetriesCount() == 1);
    }

    SECTION("Only one retry; the second answer stands")
    {
        upstream.enqueue(503, "Busy");
        upstream.enqueue(503, "Still busy");
        const auto result = fetch();
        REQUIRE(result.has_value());
        REQUIRE(result->status == 503);
        REQUIRE(upstream.requests() == 2);
        REQUIRE(metrics.getEarthscopeRetriesCount() == 1);
    }

    SECTION("A still truncated second attempt is passed on")
    {
        auto truncated = good;
        truncated.resize(truncated.size() - 100);
        upstream.setResponse(200, truncated);
        const auto result = fetch();
        REQUIRE(result.has_value());
        REQUIRE(result->status == 200);
        REQUIRE(result->payload == truncated);
        REQUIRE(upstream.requests() == 2);
    }

    SECTION("Answers that a retry won't fix are returned at once")
    {
        const auto status = GENERATE(204, 400, 404, 413, 429, 500);
        upstream.setResponse(status, "");
        const auto result = fetch();
        INFO((isGet ? "GET " : "POST ") << status);
        REQUIRE(result.has_value());
        REQUIRE(result->status == status);
        REQUIRE(upstream.requests() == 1);
        REQUIRE(metrics.getEarthscopeRetriesCount() == 0);
    }

    SECTION("Garbage labelled miniSEED is retried once, then passed on")
    {
        // The fake always says application/vnd.fdsn.mseed
        upstream.setResponse(200, "not miniSEED");
        const auto result = fetch();
        REQUIRE(result.has_value());
        REQUIRE(result->payload == "not miniSEED");
        REQUIRE(upstream.requests() == 2);
    }
    metrics.resetMetrics();
}

TEST_CASE("UEarthscopeDataselectAmbassador::EarthscopeClient - reloadable token",
          "[client][token]")
{
    const auto good = readFile(std::filesystem::path {TESTING_DATA_DIRECTORY}
                              /"uuThreeStations.mseed");
    const Testing::TemporaryDirectory directory;
    const auto tokenFile = directory.write("token", "first.jwt.token\n");
    // What the external refresher does: write elsewhere, rename over
    const auto refresh = [&](const std::string &token)
    {
        const auto temporary = directory.write("token.tmp", token + "\n");
        std::filesystem::rename(temporary, tokenFile);
    };
    Testing::ScriptedServer upstream;
    upstream.setResponse(200, good);
    const CURLGlobal curlGlobal;
    EarthscopeClientOptions options;
    options.setEndpoint(upstream.endpoint());
    options.setGetRequestTimeOut(std::chrono::seconds {2});
    options.setPostRequestTimeOut(std::chrono::seconds {2});
    FileMonitorOptions monitorOptions;
    monitorOptions.setFile(tokenFile);
    options.setAccessTokenFileMonitorOptions(monitorOptions);
    const EarthscopeClient client{options, curlGlobal, nullptr};
    auto &metrics = Metrics::MetricsSingleton::getInstance();
    metrics.resetMetrics();
    const bool isGet = GENERATE(true, false);
    INFO((isGet ? "GET" : "POST"));
    const auto fetch = [&]
    {
        return isGet ? client.get(makeRequest()) : client.post(makeBulkRequest());
    };
    using Tokens = std::vector<std::string>;

    SECTION("The token is read at startup and sent to /query")
    {
        const auto result = fetch();
        REQUIRE(result.has_value());
        REQUIRE(result->status == 200);
        REQUIRE(upstream.authorizations() == Tokens {"Bearer first.jwt.token"});
    }

    SECTION("A refresh is not seen until EarthScope rejects the old token")
    {
        // No poller: the old token keeps going out while it still works
        refresh("second.jwt.token");
        REQUIRE(fetch().has_value());
        REQUIRE(upstream.authorizations() == Tokens {"Bearer first.jwt.token"});
    }

    SECTION("Rejected, reloaded, retried with the new token")
    {
        const auto status = GENERATE(401, 403);
        INFO(status);
        refresh("second.jwt.token");
        upstream.enqueue(status, "expired");
        const auto result = fetch();
        REQUIRE(result.has_value());
        REQUIRE(result->status == 200);
        REQUIRE(result->payload == good);
        REQUIRE(upstream.authorizations()
             == Tokens {"Bearer first.jwt.token", "Bearer second.jwt.token"});
        // A routine expiry is not an alarm
        REQUIRE(metrics.getClientUnauthorizedCounts() == 0);
        // The handle keeps the new token; the next request uses it at once
        REQUIRE(fetch().has_value());
        REQUIRE(upstream.authorizations().back() == "Bearer second.jwt.token");
        REQUIRE(upstream.requests() == 3);
    }

    SECTION("Rejected with nothing new in the file is not retried")
    {
        upstream.setResponse(401, "expired");
        const auto result = fetch();
        REQUIRE(result.has_value());
        REQUIRE(result->status == 401);
        REQUIRE(upstream.requests() == 1);
        REQUIRE(metrics.getClientUnauthorizedCounts() == 1);
        REQUIRE(metrics.getEarthscopeRetriesCount() == 0);
    }

    SECTION("Rejected, reloaded, rejected again: only one reload")
    {
        upstream.setResponse(401, "expired");
        refresh("second.jwt.token");
        const auto result = fetch();
        REQUIRE(result.has_value());
        REQUIRE(result->status == 401);
        REQUIRE(upstream.authorizations()
             == Tokens {"Bearer first.jwt.token", "Bearer second.jwt.token"});
        REQUIRE(metrics.getClientUnauthorizedCounts() == 1);
    }

    SECTION("The reload retry does not use up the transient retry")
    {
        refresh("second.jwt.token");
        upstream.enqueue(401, "expired");
        upstream.enqueue(503, "Busy");
        const auto result = fetch();
        REQUIRE(result.has_value());
        REQUIRE(result->status == 200);
        REQUIRE(upstream.authorizations()
             == Tokens {"Bearer first.jwt.token",
                        "Bearer second.jwt.token",
                        "Bearer second.jwt.token"});
        REQUIRE(metrics.getEarthscopeRetriesCount() == 2);
    }

    SECTION("A transient retry then a rejection still gets the reload")
    {
        refresh("second.jwt.token");
        upstream.enqueue(503, "Busy");
        upstream.enqueue(401, "expired");
        const auto result = fetch();
        REQUIRE(result.has_value());
        REQUIRE(result->status == 200);
        REQUIRE(upstream.requests() == 3);
        REQUIRE(upstream.authorizations().back() == "Bearer second.jwt.token");
    }

    SECTION("A token file can't buy extra transient retries")
    {
        upstream.enqueue(503, "Busy");
        upstream.enqueue(503, "Still busy");
        const auto result = fetch();
        REQUIRE(result.has_value());
        REQUIRE(result->status == 503);
        REQUIRE(upstream.requests() == 2);
    }

    SECTION("A vanished token file keeps the old token and is not retried")
    {
        std::filesystem::remove(tokenFile);
        upstream.setResponse(401, "expired");
        const auto result = fetch();
        REQUIRE(result.has_value());
        REQUIRE(result->status == 401);
        REQUIRE(upstream.requests() == 1);
        REQUIRE(metrics.getClientUnauthorizedCounts() == 1);
    }
    metrics.resetMetrics();
}

TEST_CASE("UEarthscopeDataselectAmbassador::EarthscopeClient - static token "
          "is never reloaded", "[client][token]")
{
    Testing::ScriptedServer upstream;
    upstream.setResponse(401, "expired");
    const CURLGlobal curlGlobal;
    auto options = makeOptions();
    options.setEndpoint(upstream.endpoint());
    options.setAccessToken("fake.jwt.token");
    const EarthscopeClient client{options, curlGlobal, nullptr};
    const bool isGet = GENERATE(true, false);
    const auto result = isGet ? client.get(makeRequest())
                              : client.post(makeBulkRequest());
    REQUIRE(result.has_value());
    REQUIRE(result->status == 401);
    REQUIRE(upstream.requests() == 1);
}

TEST_CASE("UEarthscopeDataselectAmbassador::EarthscopeClient - token file "
          "must be readable at startup", "[client][token]")
{
    const Testing::TemporaryDirectory directory;
    const auto tokenFile = directory.write("token", "first.jwt.token");
    const CURLGlobal curlGlobal;
    EarthscopeClientOptions options;
    FileMonitorOptions monitorOptions;
    monitorOptions.setFile(tokenFile);
    options.setAccessTokenFileMonitorOptions(monitorOptions);
    std::filesystem::remove(tokenFile);
    REQUIRE_THROWS(EarthscopeClient{options, curlGlobal, nullptr});
}
