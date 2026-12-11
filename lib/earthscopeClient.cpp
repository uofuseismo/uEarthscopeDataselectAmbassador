#include <exception>
#include <expected>
#include <memory>
#include <optional>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <utility>
#ifndef NDEBUG
#include <cassert>
#endif
#include <spdlog/spdlog.h>
#include <spdlog/logger.h>
//NOLINTNEXTLINE(misc-include-cleaner)
#include <spdlog/sinks/stdout_color_sinks.h>
#include "uEarthscopeDataselectAmbassador/bulkRequest.hpp"
#include "uEarthscopeDataselectAmbassador/earthscopeClient.hpp"
#include "uEarthscopeDataselectAmbassador/earthscopeClientOptions.hpp"
#include "uEarthscopeDataselectAmbassador/fileMonitor.hpp"
//NOLINTNEXTLINE(misc-include-cleaner)
#include "uEarthscopeDataselectAmbassador/fileMonitorOptions.hpp"
#include "uEarthscopeDataselectAmbassador/metricsSingleton.hpp"
#include "uEarthscopeDataselectAmbassador/request.hpp"
#include "uEarthscopeDataselectAmbassador/miniseed/packet.hpp"
#include "curl.hpp"

using namespace UEarthscopeDataselectAmbassador;

namespace
{
/// @result True if one more attempt could plausibly do better.
[[nodiscard]] bool isRetryable(const EarthscopeClient::Response &response)
{
    // CloudFront/origin hiccups; never 429 (the quota won't reset in time)
    if (response.status == 502 ||
        response.status == 503 ||
        response.status == 504)
    {
        return true;
    }
    // A 200 of miniSEED that doesn't parse to the end was cut or corrupted
    if (response.status == 200 &&
        response.contentType.starts_with("application/vnd.fdsn.mseed"))
    {
        return !MiniSEED::Packet::isComplete(response.payload);
    }
    return false;
}
}

class EarthscopeClient::EarthscopeClientImpl
{
public:
    EarthscopeClientImpl(const EarthscopeClientOptions &options,
                         const CURLGlobal &curlGlobal,
                         std::shared_ptr<spdlog::logger> logger) :
        mOptions(options),
        mCURLFactory(mOptions, curlGlobal),
        mLogger(std::move(logger))
    {
        if (!mOptions.hasAccessTokenFileMonitorOptions() &&
            !mOptions.hasAccessToken() &&
            !mOptions.hasLegacyCredentials())
        {
            throw std::invalid_argument(
               "Client needs a token file monitor, token, or credentials");
        }
        if (mLogger == nullptr)
        {
            // NOLINTBEGIN(misc-include-cleaner)
            constexpr const char *loggerName{"EarthscopeConsole"};
            mLogger = spdlog::get(loggerName);
            if (mLogger == nullptr)
            {
                mLogger = spdlog::stdout_color_mt(loggerName);
            }
            // NOLINTEND(misc-include-cleaner)
        }
        mEndpoint = mOptions.getEndpoint();
#ifndef NDEBUG
        assert(mEndpoint.back() != '?');
#endif
        if (mEndpoint.back() != '/'){mEndpoint.push_back('/');}
        // Figure out the auth mode
        if (mOptions.hasAccessTokenFileMonitorOptions())
        {
            try
            {
                mFileMonitor
                    = std::make_unique<FileMonitor>
                      (mOptions.getAccessTokenFileMonitorOptions(), mLogger);
                //mPollerThread = mFileMonitor->start();
            }
            catch (const std::exception &e)
            {
                SPDLOG_LOGGER_ERROR(
                   mLogger,
                   "Could not initialize access token file monitor because {}",
                   e.what());
                throw;
            }
            mEndpoint.append("query");
        }
        else if (mOptions.hasAccessToken())
        { 
            mEndpoint.append("query");
            //mUseToken = true;
        }
        else if (options.hasLegacyCredentials())
        {
            mEndpoint.append("queryauth");
            //mUseToken = false;
        }
        else
        {
            throw std::invalid_argument(
               "Must set either access token or legacy credentials");
        }
        mInitialized = true;   
    }

/*
    ~EarthscopeClientImpl()
    {
        if (mFileMonitor == nullptr){return;}
        mFileMonitor->stop();
        try
        {
            if (mPollerThread.valid()){mPollerThread.get();}
        }
        catch (const std::exception &e)
        {
            SPDLOG_LOGGER_ERROR(mLogger, "Token poller had exited: {}",
                                e.what());
        }
    }
*/

    [[nodiscard]] std::optional<std::string> bearerToken() const
    {
        if (mFileMonitor != nullptr){return mFileMonitor->get();}
        if (mOptions.hasAccessToken()){return mOptions.getAccessToken();}
        return std::nullopt;
    }

    /// GET Request
    [[nodiscard]]
    std::expected
    <
        EarthscopeClient::Response,
        EarthscopeClient::Error
    > get(const std::string &url, const std::stop_token &token) const
    {
        if (!mInitialized)
        {
            SPDLOG_LOGGER_ERROR(mLogger,
                                "Earthscope client not initialized");
            return std::unexpected(Error::ServerError);
        }
        if (url.empty())
        {
            return std::unexpected(Error::EmptyURL);
        } 
        auto &metrics
            = UEarthscopeDataselectAmbassador::Metrics::
              MetricsSingleton::getInstance();
        // Create the curl handle
        std::unique_ptr<CURLHandle> curlHandle{nullptr}; 
        try
        {
            constexpr bool isGet{true};
            curlHandle = mCURLFactory.create(mOptions, bearerToken(), isGet);
        }
        catch (const std::exception &e)
        {
            SPDLOG_LOGGER_ERROR(mLogger,
                "Failed to create curl GET handle; failed with {}",
                e.what());
            return std::unexpected(Error::ServerError);
        }
        // Handle retries
        int maximumAttempts{2};
        bool reloadedToken{false};
        for (int attempt = 1; attempt <= maximumAttempts; ++attempt)
        {
            // GET request and classify the output
            try
            {
                metrics.incrementEarthscopeRequestsCounter();
                if (attempt > 1){metrics.incrementEarthscopeRetriesCounter();}
                auto curlResponse = curlHandle->get(url, token, mLogger.get());
                if (curlResponse.has_value())
                {
                    Response response
                    {
                        std::move(curlResponse->body),
                        std::move(curlResponse->contentType),
                        static_cast<int> (curlResponse->status)
                    };
                    if (response.status == 401 || response.status == 403)
                    {
                        // Maybe sent a stale token
                        if (!reloadedToken &&
                            mFileMonitor != nullptr &&
                            mFileMonitor->reload())
                        {
                            reloadedToken = true;
                            maximumAttempts = maximumAttempts + 1;
                            SPDLOG_LOGGER_WARN(mLogger,
                               "Reloaded the access token after a {}; will retry",
                               response.status);
                            curlHandle->setBearerAuth(mFileMonitor->get());
                            continue;
                        }
                        metrics.incrementClientUnauthorizedCounter();
                        SPDLOG_LOGGER_CRITICAL(mLogger,
                           "Earthscope rejected our credentials ({})",
                           response.status);
                    }
                    if (attempt < maximumAttempts && ::isRetryable(response))
                    {
                        SPDLOG_LOGGER_WARN(mLogger,
                           "Earthscope GET returned an unusable {} ({} bytes); will retry",
                           response.status, response.payload.size());
                        continue;
                    }
                    metrics.incrementBytesDownloadedCounter(
                        response.payload.size());
                    return std::move(response);
                }
                else
                {
                    if ((curlResponse.error() == CURLHandle::Error::TimedOut ||
                         curlResponse.error() ==
                            CURLHandle::Error::ConnectionFailed) &&
                        attempt < maximumAttempts)
                    {
                        if (curlResponse.error() == CURLHandle::Error::TimedOut)
                        {
                            SPDLOG_LOGGER_WARN(
                                mLogger,
                               "Earthscope GET request timed out; will retry");
                        }
                        else
                        {
                            SPDLOG_LOGGER_WARN(
                                mLogger,
                               "Earthscope GET connection failed; will retry");
                        }
                        continue;
                    }
                    // Okay handle the error
                    return std::unexpected(checkError(curlResponse.error())); 
                }
            }
            catch (const std::exception &e)
            {
                SPDLOG_LOGGER_ERROR(mLogger,
                    "Failed to issue curl GET request; failed with {}",
                    e.what());
                return std::unexpected(Error::ServerError);
            }
        } // Loop on retries
        SPDLOG_LOGGER_ERROR(mLogger, "Failed to handle GET return logic");
        return std::unexpected(Error::ServerError);
    }

    /// GET Request
    [[nodiscard]]
    std::expected
    <
        EarthscopeClient::Response,
        EarthscopeClient::Error
    > 
    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
    post(const std::string &url, const std::string &postBody,
         const std::stop_token &token) const
    {   
        if (!mInitialized)
        {   
            SPDLOG_LOGGER_ERROR(mLogger,
                                "Earthscope client not initialized");
            return std::unexpected(Error::ServerError);
        }   
        if (url.empty())
        {
            return std::unexpected(Error::EmptyURL);
        }   
        auto &metrics
            = UEarthscopeDataselectAmbassador::Metrics::
              MetricsSingleton::getInstance();
        // Create the curl handle
        std::unique_ptr<CURLHandle> curlHandle{nullptr};
        try
        {
            constexpr bool isGet{false};
            curlHandle = mCURLFactory.create(mOptions, bearerToken(), isGet);
        }
        catch (const std::exception &e)
        {
            SPDLOG_LOGGER_ERROR(mLogger,
                "Failed to create curl POST handle; failed with {}",
                e.what());
            return std::unexpected(Error::ServerError);
        }
        // Handle retries
        int maximumAttempts{2};
        bool reloadedToken{false};
        for (int attempt = 1; attempt <= maximumAttempts; ++attempt)
        {
            // POST request and classify the output
            try
            {
                metrics.incrementEarthscopeRequestsCounter();
                if (attempt > 1){metrics.incrementEarthscopeRetriesCounter();}
                auto curlResponse
                    = curlHandle->post(url, postBody, token, mLogger.get());
                if (curlResponse.has_value())
                {
                    Response response
                    {
                        std::move(curlResponse->body),
                        std::move(curlResponse->contentType),
                        static_cast<int> (curlResponse->status)
                    };
                    // Rejected
                    if (response.status == 401 || response.status == 403)
                    {
                        // Maybe sent a stale token
                        if (!reloadedToken &&
                            mFileMonitor != nullptr &&
                            mFileMonitor->reload())
                        {
                            reloadedToken = true;
                            maximumAttempts = maximumAttempts + 1;
                            SPDLOG_LOGGER_WARN(mLogger,
                               "Reloaded the access token after a {}; will retry",
                               response.status);
                            curlHandle->setBearerAuth(mFileMonitor->get());
                            continue;
                        }
                        metrics.incrementClientUnauthorizedCounter();
                        SPDLOG_LOGGER_CRITICAL(mLogger,
                           "Earthscope rejected our credentials ({})",
                           response.status);
                    }
                    if (attempt < maximumAttempts && ::isRetryable(response))
                    {   
                        SPDLOG_LOGGER_WARN(mLogger,
                           "Earthscope POST returned an unusable {} ({} bytes); will retry",
                           response.status, response.payload.size());
                        continue;
                    }   
                    metrics.incrementBytesDownloadedCounter(
                        response.payload.size());
                    return std::move(response);
                }
                else
                {
                    // Quick check on timeout and retry
                    if ((curlResponse.error() == CURLHandle::Error::TimedOut ||
                         curlResponse.error() ==
                            CURLHandle::Error::ConnectionFailed) &&
                        attempt < maximumAttempts)
                    {
                        if (curlResponse.error() == CURLHandle::Error::TimedOut)
                        {
                            SPDLOG_LOGGER_WARN(
                                mLogger,
                               "Earthscope POST request timed out; will retry");
                        }
                        else
                        {
                            SPDLOG_LOGGER_WARN(
                                mLogger,
                               "Earthscope POST connection failed; will retry");
                        }
                        continue;
                    }
                    // Okay handle the error
                    return std::unexpected(checkError(curlResponse.error()));
                }
            }
            catch (const std::exception &e)
            {
                SPDLOG_LOGGER_ERROR(mLogger,
                    "Failed to issue curl POST request; failed with {}",
                    e.what());
                return std::unexpected(Error::ServerError);
            }
        }
        SPDLOG_LOGGER_ERROR(mLogger, "Failed to handle POST return logic");
        return std::unexpected(Error::ServerError);
    }

    [[nodiscard]] Error checkError(const CURLHandle::Error error) const noexcept
    {
        if (error == CURLHandle::Error::InvalidURL)
        {
            return Error::InvalidRequest;
        }
        else if (error == CURLHandle::Error::EmptyPOSTBody)
        {
            return Error::InvalidRequest;
        }
        else if (error == CURLHandle::Error::InvalidCURLOption)
        {
            return Error::ServerError;
        }
        else if (error == CURLHandle::Error::Uninitialized)
        {
            return Error::ServerError;
        }
        else if (error == CURLHandle::Error::TimedOut)
        {
            return Error::TimedOut;
        }
        else if (error == CURLHandle::Error::ConnectionFailed)
        {
            return Error::ConnectionFailure;
        }
        else if (error == CURLHandle::Error::TLSFailed)
        {
            return Error::ServerError;
        }
        else if (error == CURLHandle::Error::TooLarge)
        {
            return Error::TooLarge;
        }
        else if (error == CURLHandle::Error::Other)
        {
            return Error::ServerError;
        }
        else if (error == CURLHandle::Error::Cancelled)
        {
            return Error::Cancelled;
        }
        else
        {
            SPDLOG_LOGGER_ERROR(mLogger, "Unhandled cURL error");
        }
        return Error::ServerError;
    }

    EarthscopeClientOptions mOptions;
    CURLFactory mCURLFactory;
    std::shared_ptr<spdlog::logger> mLogger{nullptr};
    std::unique_ptr<FileMonitor> mFileMonitor{nullptr};
    //std::future<void> mPollerThread;
    std::string mEndpoint;
    bool mInitialized{false};
    //bool mUseFileMonitorToken{false};
    //bool mUseToken{true};
};

/// Constructor
EarthscopeClient::EarthscopeClient
(
    const EarthscopeClientOptions &options,
    const CURLGlobal &curlGlobal,
    std::shared_ptr<spdlog::logger> logger
) :
    pImpl(std::make_unique<EarthscopeClientImpl> (
            options, curlGlobal, std::move(logger)))
{
}

/// Initialized?
bool EarthscopeClient::isInitialized() const noexcept
{
    return pImpl->mInitialized;
}

/// GET request
std::expected<EarthscopeClient::Response, EarthscopeClient::Error>
EarthscopeClient::get(const Request &request)  const
{
    return get(request, {});
}

std::expected<EarthscopeClient::Response, EarthscopeClient::Error>
EarthscopeClient::get(const Request &request,
                      const std::stop_token &token)  const
{
    if (!isInitialized())
    {
        SPDLOG_LOGGER_ERROR(pImpl->mLogger,
                            "Earthscope client not initialized");
        return std::unexpected(Error::ServerError);
    }    
    std::string url{pImpl->mEndpoint};
    url.append("?");
    try
    {
        url.append(request.toString());
    }
    catch (const std::exception &e)
    {
        SPDLOG_LOGGER_WARN(pImpl->mLogger,
                           "Could not generate request URL because {}",
                           e.what());
        return std::unexpected(Error::InvalidRequest);
    }
    return pImpl->get(url, token);
}

/// POST request
std::expected<EarthscopeClient::Response, EarthscopeClient::Error>
EarthscopeClient::post(const BulkRequest &request) const
{
    return post(request, {});
}

std::expected<EarthscopeClient::Response, EarthscopeClient::Error>
EarthscopeClient::post(const BulkRequest &request,
                       const std::stop_token &token) const
{
    if (!isInitialized())
    {
        SPDLOG_LOGGER_ERROR(pImpl->mLogger,
                            "Earthscope client not initialized");
        return std::unexpected(Error::ServerError);
    }
    if (request.empty())
    {
        SPDLOG_LOGGER_WARN(pImpl->mLogger,
                           "No requests is bulk request");
        return std::unexpected(Error::InvalidRequest);
    }
    const std::string url{pImpl->mEndpoint};
    std::string postBody;
    try
    {
        postBody = request.toString();
    }
    catch (const std::exception &e)
    {
        SPDLOG_LOGGER_ERROR(pImpl->mLogger,
                            "Could not generate post body because {}",
                            e.what());
        return std::unexpected(Error::ServerError);
    }
    return pImpl->post(url, postBody, token);
}

/// Destructor
EarthscopeClient::~EarthscopeClient() = default;
