#include <chrono>
#include <exception>
#include <expected>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <type_traits>
#include <utility>
#include <variant>
#include <vector>
#include <spdlog/spdlog.h>
#include <spdlog/logger.h>
//NOLINTNEXTLINE(misc-include-cleaner)
#include <spdlog/sinks/stdout_color_sinks.h>
#include "uEarthscopeDataselectAmbassador/requestQueue.hpp"
#include "uEarthscopeDataselectAmbassador/bulkRequest.hpp"
#include "uEarthscopeDataselectAmbassador/earthscopeClient.hpp"
#include "uEarthscopeDataselectAmbassador/metricsSingleton.hpp"
#include "uEarthscopeDataselectAmbassador/request.hpp"
#include "uEarthscopeDataselectAmbassador/requestQueueOptions.hpp"
#include "boundedQueue.hpp"

using namespace UEarthscopeDataselectAmbassador;

namespace
{

using AnyRequest = std::variant<Request, BulkRequest>;

struct Job
{
    AnyRequest request;
    std::stop_token token;
    std::chrono::steady_clock::time_point deadline;
    std::function<void (RequestQueue::Result &&)> onComplete;
};

std::chrono::steady_clock::time_point 
    toDeadline(const std::chrono::milliseconds &waitDuration)
{
    return std::chrono::steady_clock::now() + waitDuration; 
}

}

class RequestQueue::RequestQueueImpl
{
public:
    RequestQueueImpl(const RequestQueueOptions &options,
                     std::shared_ptr<EarthscopeClient> client,
                     std::shared_ptr<spdlog::logger> logger) :
        mOptions(options),
        mClient(std::move(client)),
        mLogger(std::move(logger)),
        mBoundedQueue(options.getMaximumNumberOfRequests())
    {
        if (!mClient->isInitialized())
        {
            throw std::invalid_argument("Earthscope client not initialized");
        }

        if (mLogger == nullptr)
        {
            // NOLINTBEGIN(misc-include-cleaner)
            constexpr const char *loggerName{"RequestQueueConsole"};
            mLogger = spdlog::get(loggerName);
            if (mLogger == nullptr)
            {
                mLogger = spdlog::stdout_color_mt(loggerName);
            }
            // NOLINTEND(misc-include-cleaner)
        }

        const auto nWorkers = mOptions.getMaximumNumberOfRequestsInFlight();
        mWorkers.reserve(nWorkers);
        for (int i = 0; i < nWorkers; i++)
        {
            mWorkers.emplace_back([this]{ process(); });
        }
    }

    [[nodiscard]] 
    bool tryPush(const BulkRequest &request,
                 const std::stop_token &token,
                 const std::chrono::milliseconds &waitDuration,
                 const std::function<void (RequestQueue::Result &&)> &onComplete)
    {
        auto &metrics = Metrics::MetricsSingleton::getInstance();
        ::Job job{request, token, ::toDeadline(waitDuration), onComplete};
        metrics.incrementNumberOfQueuedRequests();
        return mBoundedQueue.tryPush(std::move(job));
    }

    [[nodiscard]] 
    bool tryPush(const Request &request,
                 const std::stop_token &token,
                 const std::chrono::milliseconds &waitDuration,
                 const std::function<void (RequestQueue::Result &&)> &onComplete)
    {
        auto &metrics = Metrics::MetricsSingleton::getInstance();
        ::Job job{request, token, ::toDeadline(waitDuration), onComplete};
        metrics.incrementNumberOfQueuedRequests();
        return mBoundedQueue.tryPush(std::move(job));
    }

    // If a thread gets work - it pops the queue and processes
    void process()
    {
        auto &metrics = Metrics::MetricsSingleton::getInstance();
        while (auto job = mBoundedQueue.waitAndPop())
        {
            metrics.decrementNumberOfQueuedRequests();
            auto result
                = std::visit([this, &token = job->token, &metrics]
                             (const auto &request) -> RequestQueue::Result
            {
                using T = std::decay_t<decltype(request)>;
                if constexpr (std::is_same_v<T, BulkRequest>)
                {
                    try
                    {
                        metrics.incrementNumberOfRequestsInFlight();
                        auto result = mClient->post(request);
                        metrics.decrementNumberOfRequestsInFlight();
                        return result;
                    }
                    catch (const std::exception &e)
                    {
                        SPDLOG_LOGGER_ERROR(mLogger,
                                            "POST request failed because {}",
                                            e.what());
                        return std::unexpected(Error::RequestError);
                    }
                }
                else
                {
                    try
                    {
                        metrics.incrementNumberOfRequestsInFlight();
                        auto result = mClient->get(request);
                        metrics.decrementNumberOfRequestsInFlight();
                        return result;
                    }
                    catch (const std::exception &e)
                    {
                        SPDLOG_LOGGER_ERROR(mLogger,
                                            "GET request failed because {}",
                                            e.what());
                        return std::unexpected(Error::RequestError);
                    }
                }
           },
           job->request);
        }
    }

    void shutdown()
    {
        mBoundedQueue.close();
        for (auto &worker : mWorkers)
        {
            if (worker.joinable()){worker.join();}
        }
    }

    ~RequestQueueImpl()
    {
        shutdown();
    }
//private:
    RequestQueueOptions mOptions;
    std::shared_ptr<EarthscopeClient> mClient;
    std::shared_ptr<spdlog::logger> mLogger;
    BoundedQueue<::Job> mBoundedQueue;
    // N.B. Destruction is reverse order of construction.  Want workers
    //      to join before the queue, client, and logger they used are
    //      destroyed.
    std::vector<std::jthread> mWorkers;
};

/// Constructor
RequestQueue::RequestQueue
(
    const RequestQueueOptions &options,
    std::shared_ptr<EarthscopeClient> client,
    std::shared_ptr<spdlog::logger> logger
) :
    pImpl(std::make_unique<RequestQueueImpl> (options,
                                              std::move(client),
                                              std::move(logger)))
{
}

/// Submit requests
bool RequestQueue::submit(const Request &request,
                          const std::stop_token &token,
                          const Callback &onComplete)
{
    auto duration = pImpl->mOptions.getQueuedRequestExpiration();
    return submit(request, token, duration, onComplete);
}

bool RequestQueue::submit(const Request &request,
                          const std::stop_token &token,
                          const std::chrono::milliseconds &duration,
                          const Callback &onComplete)
{
    if (duration < std::chrono::milliseconds {0})
    {
        throw std::invalid_argument("Request duration must be non-negative");
    }
    return pImpl->tryPush(request, token, duration, onComplete); 
}

/// Submit bulk requests
bool RequestQueue::submit(const BulkRequest &request,
                          const std::stop_token &token,
                          const Callback &onComplete)
{
    auto duration = pImpl->mOptions.getQueuedRequestExpiration();
    return submit(request, token, duration, onComplete);
}

bool RequestQueue::submit(const BulkRequest &request,
                          const std::stop_token &token,
                          const std::chrono::milliseconds &duration,
                          const Callback &onComplete)
{
    if (duration < std::chrono::milliseconds {0})
    {
        throw std::invalid_argument("Request duration must be non-negative");
    }
    return pImpl->tryPush(request, token, duration, onComplete); 
}

/// Destructor
RequestQueue::~RequestQueue() = default;

