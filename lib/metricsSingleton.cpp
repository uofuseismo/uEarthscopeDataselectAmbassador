#include <chrono>
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include "uEarthscopeDataselectAmbassador/metricsSingleton.hpp"

using namespace UEarthscopeDataselectAmbassador::Metrics;

MetricsSingleton &MetricsSingleton::getInstance()
{
    static MetricsSingleton instance;
    return instance;
}

/// Server error counts 
void MetricsSingleton::incrementServerErrorCounter(
    const std::string &route)
{
    if (route.empty()){return;}
    {
    const std::scoped_lock lock{mMutex};
    auto it = mServerErrorCounterMap.find(route);
    if (it != mServerErrorCounterMap.end())
    {
        it->second = it->second + 1;
        return;
    }
    mServerErrorCounterMap.insert( {route, 1} );
    }
}

std::map<std::string, int64_t> MetricsSingleton::getServerErrorCounters() const
{
    const std::scoped_lock lock{mMutex};
    return mServerErrorCounterMap;
}

/// Client error counts 
void MetricsSingleton::incrementClientErrorCounter(
    const std::string &route)
{
    if (route.empty()){return;}
    {
    const std::scoped_lock lock{mMutex};
    auto it = mClientErrorCounterMap.find(route);
    if (it != mClientErrorCounterMap.end())
    {
        it->second = it->second + 1;
        return;
    }
    mClientErrorCounterMap.insert( {route, 1} );
    }
}

std::map<std::string, int64_t> MetricsSingleton::getClientErrorCounters() const
{
    const std::scoped_lock lock{mMutex};
    return mClientErrorCounterMap;
}

/// Success counts 
void MetricsSingleton::incrementSuccessCounter(
    const std::string &route)
{
    if (route.empty()){return;}
    {   
    const std::scoped_lock lock{mMutex};
    auto it = mSuccessCounterMap.find(route);
    if (it != mSuccessCounterMap.end())
    {   
        it->second = it->second + 1;
        return;
    }   
    mSuccessCounterMap.insert( {route, 1} );
    }   
}

std::map<std::string, int64_t> MetricsSingleton::getSuccessCounters() const
{
    const std::scoped_lock lock{mMutex};
    return mSuccessCounterMap;
}

/// Unauthorized 
void MetricsSingleton::incrementClientUnauthorizedCounter() noexcept
{
    mClientUnauthorizedCounter.fetch_add(1, std::memory_order_relaxed);        
}

int64_t MetricsSingleton::getClientUnauthorizedCounts() const noexcept
{
    return mClientUnauthorizedCounter.load(std::memory_order_relaxed);
}

/// 204 cache hit
void MetricsSingleton::increment204CacheHitCounter()
{
    m204CacheHitCounter.fetch_add(1, std::memory_order_relaxed);
}

int64_t MetricsSingleton::get204CacheHitCount() const noexcept
{
    return m204CacheHitCounter.load(std::memory_order_relaxed);
}

/*
/// Unauthenticated
void MetricsSingleton::incrementUnauthenticatedCounter() noexcept
{
    mUnauthenticatedCounter.fetch_add(1, std::memory_order_relaxed);
}

int64_t MetricsSingleton::getUnauthenticatedCounts() const noexcept
{
    return mUnauthenticatedCounter.load(std::memory_order_relaxed);
}
*/

/// Number of bytes downloaded from Earthscope
void MetricsSingleton::incrementBytesDownloadedCounter(const uint32_t nBytes)
{
    mBytesDownloadedCounter.fetch_add(nBytes, std::memory_order_relaxed);
}

int64_t MetricsSingleton::getBytesDownloadedCount() const noexcept
{
    return mBytesDownloadedCounter.load(std::memory_order_relaxed);
}

// Earthscope request counter
void MetricsSingleton::incrementEarthscopeRequestsCounter() noexcept
{
    mEarthscopeRequestsCounter.fetch_add(1, std::memory_order_relaxed);
}

int64_t MetricsSingleton::getEarthscopeRequestsCount() const noexcept
{
    return mEarthscopeRequestsCounter.load(std::memory_order_relaxed);
}

// Earthscope 204 response counts
void MetricsSingleton::incrementEarthscope204ResponseCounter() noexcept
{
    mEarthscope204ResponseCounter.fetch_add(1, std::memory_order_relaxed);
}

int64_t MetricsSingleton::getEarthscope204ResponseCounts() const noexcept
{
    return mEarthscope204ResponseCounter.load(std::memory_order_relaxed);
}

// Earthscope retry counter
void MetricsSingleton::incrementEarthscopeRetriesCounter() noexcept
{
    mEarthscopeRetriesCounter.fetch_add(1, std::memory_order_relaxed);
}

int64_t MetricsSingleton::getEarthscopeRetriesCount() const noexcept
{
    return mEarthscopeRetriesCounter.load(std::memory_order_relaxed);
}

/// Rate limits
void MetricsSingleton::incrementRateLimitedRequests() noexcept
{
    mRateLimitedRequestsCounter.fetch_add(1, std::memory_order_relaxed);     
}

int64_t MetricsSingleton::getRateLimitedRequestsCount() const noexcept
{
    return mRateLimitedRequestsCounter.load(std::memory_order_relaxed);
}

/// Cancelled requests
void MetricsSingleton::incrementNumberOfCancelledRequests() noexcept
{
    mNumberOfCancelledRequests.fetch_add(1, std::memory_order_relaxed);
}

int64_t MetricsSingleton::getNumberOfCancelledRequests() const noexcept
{
    return mNumberOfCancelledRequests.load(std::memory_order_relaxed);
}

/// Expired requests
void MetricsSingleton::incrementNumberOfExpiredRequests() noexcept
{
    mNumberOfExpiredRequests.fetch_add(1, std::memory_order_relaxed);
}

int64_t MetricsSingleton::getNumberOfExpiredRequests() const noexcept
{
    return mNumberOfExpiredRequests.load(std::memory_order_relaxed);
}

/// Number of queued requests
void MetricsSingleton::incrementNumberOfQueuedRequests() noexcept
{
    mNumberOfQueuedRequests.fetch_add(1, std::memory_order_relaxed);
}

void MetricsSingleton::decrementNumberOfQueuedRequests() noexcept
{
    auto current
        = mNumberOfQueuedRequests.fetch_sub(1, std::memory_order_relaxed);
    if (current < 0)
    {   
        mNumberOfQueuedRequests.store(0, std::memory_order_relaxed);
    }
}

int64_t MetricsSingleton::getNumberOfQueuedRequests() const noexcept
{
    return mNumberOfQueuedRequests.load(std::memory_order_relaxed);
}

/// Number of requests in flight
void MetricsSingleton::incrementNumberOfRequestsInFlight() noexcept
{
    mNumberOfRequestsInFlight.fetch_add(1, std::memory_order_relaxed);
}

void MetricsSingleton::decrementNumberOfRequestsInFlight() noexcept
{
    auto current
        = mNumberOfRequestsInFlight.fetch_sub(1, std::memory_order_relaxed);
    if (current < 0)
    {
        mNumberOfRequestsInFlight.store(0, std::memory_order_relaxed);
    }
}

int64_t MetricsSingleton::getNumberOfRequestsInFlight() const noexcept
{
    return mNumberOfRequestsInFlight.load(std::memory_order_relaxed);
}


/// Reset
void MetricsSingleton::resetMetrics() noexcept
{
    const std::scoped_lock lock{mMutex};
    mClientUnauthorizedCounter.store(0);
    mBytesDownloadedCounter.store(0);
    mEarthscope204ResponseCounter.store(0);
    mEarthscopeRequestsCounter.store(0);
    mEarthscopeRetriesCounter.store(0);
    mRateLimitedRequestsCounter.store(0);
    m204CacheHitCounter.store(0);
    mNumberOfCancelledRequests.store(0);
    mNumberOfExpiredRequests.store(0);
    mNumberOfQueuedRequests.store(0);
    mNumberOfRequestsInFlight.store(0);
    for (auto &counter : mServerErrorCounterMap)
    {
        counter.second = 0;
    }
    for (auto &counter : mClientErrorCounterMap)
    {
        counter.second = 0;
    }
    for (auto &counter : mSuccessCounterMap)
    {
        counter.second = 0;
    }
}

/// Initialize
void UEarthscopeDataselectAmbassador::Metrics::initializeMetricsSingleton()
{
    MetricsSingleton::getInstance();
}
