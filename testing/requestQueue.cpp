#include <chrono>
#include <future>
#include <memory>
#include <optional>
#include <stop_token>
#include <string>
#include <utility>
#include <variant>
#include <catch2/catch_test_macros.hpp>
#include "uEarthscopeDataselectAmbassador/curlGlobal.hpp"
#include "uEarthscopeDataselectAmbassador/earthscopeClient.hpp"
#include "uEarthscopeDataselectAmbassador/earthscopeClientOptions.hpp"
#include "uEarthscopeDataselectAmbassador/request.hpp"
#include "uEarthscopeDataselectAmbassador/requestQueue.hpp"
#include "uEarthscopeDataselectAmbassador/requestQueueOptions.hpp"
#include "scriptedServer.hpp"

// Shutdown as the HTTP server sees it: jobs carry no stop token of their
// own, so only the queue can abort a transfer that EarthScope is sitting on.

using namespace UEarthscopeDataselectAmbassador;

namespace
{

[[nodiscard]] Request makeRequest()
{
    return Request{"net=UU&sta=CTU&loc=01&cha=HHZ"
                   "&start=2026-11-25T16:00:00&end=2026-11-25T16:02:00"};
}

/// @brief Collects one job's result on the worker thread.
struct Outcome
{
    std::promise<RequestQueue::Result> promise;
    std::future<RequestQueue::Result> future{promise.get_future()};
    RequestQueue::Callback callback()
    {
        return [this](RequestQueue::Result &&result)
        {
            promise.set_value(std::move(result));
        };
    }
};

template<typename T>
[[nodiscard]] bool failedWith(const RequestQueue::Result &result, const T error)
{
    if (result.has_value()){return false;}
    const auto *actual = std::get_if<T> (&result.error());
    return actual != nullptr && *actual == error;
}

}

TEST_CASE("UEarthscopeDataselectAmbassador::RequestQueue - shutdown",
          "[requestQueue][shutdown]")
{
    Testing::ScriptedServer upstream;
    upstream.setResponse(200, "abcd");
    upstream.hold();

    const CURLGlobal curlGlobal;
    EarthscopeClientOptions clientOptions;
    clientOptions.setEndpoint(upstream.endpoint());
    clientOptions.setAccessToken("fake.jwt.token");
    clientOptions.setGetRequestTimeOut(std::chrono::seconds {30});
    auto client
        = std::make_shared<EarthscopeClient>(clientOptions, curlGlobal, nullptr);

    RequestQueueOptions queueOptions;
    queueOptions.setMaximumNumberOfRequests(4);
    queueOptions.setMaximumNumberOfRequestsInFlight(1);
    RequestQueue queue{queueOptions, client, nullptr};

    Outcome inFlight;
    Outcome queued;
    const std::stop_token noStop; // What the HTTP routes pass
    REQUIRE(queue.submit(makeRequest(), noStop, std::nullopt,
                         inFlight.callback()));
    REQUIRE(upstream.waitForActive(1));
    REQUIRE(queue.submit(makeRequest(), noStop, std::nullopt,
                         queued.callback()));

    const auto start = std::chrono::steady_clock::now();
    queue.shutdown();
    const auto elapsed = std::chrono::steady_clock::now() - start;

    // Well before EarthScope answers, the 5 s stall detector, or the timeout
    REQUIRE(elapsed < std::chrono::milliseconds {2500});
    REQUIRE(upstream.waitForAbandoned(1));
    REQUIRE(upstream.requests() == 1);
    // Every job still gets exactly one callback
    REQUIRE(failedWith(inFlight.future.get(), EarthscopeClient::Error::Cancelled));
    REQUIRE(failedWith(queued.future.get(), RequestQueue::Error::Cancelled));
    REQUIRE_FALSE(queue.submit(makeRequest(), noStop, std::nullopt,
                               [](RequestQueue::Result &&){}));
}
