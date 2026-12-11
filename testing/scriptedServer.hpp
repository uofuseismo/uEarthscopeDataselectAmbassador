#ifndef TESTING_SCRIPTED_SERVER_HPP
#define TESTING_SCRIPTED_SERVER_HPP
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <cerrno>
#include <cstdint>
#include <mutex>
#include <stdexcept>
#include <stop_token>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace Testing
{

/// A loopback stand-in for EarthScope.  Unlike FakeServer, each connection
/// is answered on its own thread with a configurable status and body, so
/// several requests can be in flight at once.  While held, requests are
/// read but not answered until release(), which pins them "in flight" for
/// queue, cancellation, and shutdown tests.  A held request whose client
/// hangs up (e.g., curl aborting on a stop token) is counted as abandoned.
/// N.B. The client gives up on a silent connection after 5 s (low-speed
///      limit), so keep holds well under that.
class ScriptedServer
{
public:
    ScriptedServer()
    {
        mSocket = ::socket(AF_INET, SOCK_STREAM, 0);
        if (mSocket < 0){throw std::runtime_error("socket failed");}
        constexpr int enable{1};
        ::setsockopt(mSocket, SOL_SOCKET, SO_REUSEADDR, &enable, sizeof(enable));
        sockaddr_in address{};
        address.sin_family = AF_INET;
        address.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        address.sin_port = 0;
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-reinterpret-cast)
        auto *generic = reinterpret_cast<sockaddr *> (&address);
        socklen_t length{sizeof(address)};
        if (::bind(mSocket, generic, sizeof(address)) != 0 ||
            ::listen(mSocket, 64) != 0 ||
            ::getsockname(mSocket, generic, &length) != 0)
        {
            ::close(mSocket);
            throw std::runtime_error("Could not start scripted server");
        }
        mPort = ntohs(address.sin_port);
        mAcceptThread = std::jthread([this](const std::stop_token &token)
        {
            acceptLoop(token);
        });
    }

    ScriptedServer(const ScriptedServer &) = delete;
    ScriptedServer& operator=(const ScriptedServer &) = delete;

    ~ScriptedServer()
    {
        mAcceptThread.request_stop();
        if (mAcceptThread.joinable()){mAcceptThread.join();}
        std::vector<std::jthread> handlers;
        {
        const std::scoped_lock lock{mMutex};
        mStopping = true;
        mHeld = false;
        handlers = std::move(mHandlers);
        }
        mCondition.notify_all();
        handlers.clear(); // Requests stop and joins
        ::close(mSocket);
    }

    [[nodiscard]] std::string endpoint() const
    {
        return "http://127.0.0.1:" + std::to_string(mPort)
             + "/fdsnws/dataselect/1";
    }

    /// @brief Every request from now on gets this status and body.
    void setResponse(const int status, std::string body)
    {
        const std::scoped_lock lock{mMutex};
        mStatus = status;
        mBody = std::move(body);
    }

    /// @brief How a scripted answer is delivered.
    enum class Delivery
    {
        Respond,           /*!< The whole response. */
        CloseWithoutReply, /*!< Hang up after reading the request. */
        CutBody            /*!< Promise the whole body, send half, hang up. */
    };

    /// @brief The next request gets this answer instead of the default;
    ///        queued answers are used in order, one per request.
    void enqueue(const int status, std::string body,
                 const Delivery delivery = Delivery::Respond)
    {
        const std::scoped_lock lock{mMutex};
        mScript.push_back(Scripted {status, std::move(body), delivery});
    }

    /// @brief Read requests but don't answer them until release().
    void hold()
    {
        const std::scoped_lock lock{mMutex};
        mHeld = true;
    }

    /// @brief Answer everything being held and stop holding.
    void release()
    {
        {
        const std::scoped_lock lock{mMutex};
        mHeld = false;
        }
        mCondition.notify_all();
    }

    /// @result Requests that were completely read.
    [[nodiscard]] int requests() const noexcept { return mRequests.load(); }
    /// @result Requests read but not yet answered.
    [[nodiscard]] int active() const noexcept { return mActive.load(); }
    /// @result Held requests whose client hung up before the answer.
    [[nodiscard]] int abandoned() const noexcept { return mAbandoned.load(); }
    /// @result The most requests that were ever active at once.
    [[nodiscard]] int peakActive() const noexcept { return mPeakActive.load(); }

    [[nodiscard]] std::string lastBody() const
    {
        const std::scoped_lock lock{mMutex};
        return mLastBody;
    }

    /// @result The Authorization header of every completely read request,
    ///         in arrival order (empty if absent).
    [[nodiscard]] std::vector<std::string> authorizations() const
    {
        const std::scoped_lock lock{mMutex};
        return mAuthorizations;
    }

    /// @result True if at least n requests became active within the timeout.
    [[nodiscard]] bool waitForAbandoned(const int n,
                                        const std::chrono::milliseconds &timeOut
                                            = std::chrono::seconds {3}) const
    {
        const auto deadline = std::chrono::steady_clock::now() + timeOut;
        while (std::chrono::steady_clock::now() < deadline)
        {
            if (mAbandoned.load() >= n){return true;}
            std::this_thread::sleep_for(std::chrono::milliseconds {5});
        }
        return mAbandoned.load() >= n;
    }

    [[nodiscard]] bool waitForActive(const int n,
                                     const std::chrono::milliseconds &timeOut
                                         = std::chrono::seconds {3}) const
    {
        const auto deadline = std::chrono::steady_clock::now() + timeOut;
        while (std::chrono::steady_clock::now() < deadline)
        {
            if (mActive.load() >= n){return true;}
            std::this_thread::sleep_for(std::chrono::milliseconds {5});
        }
        return mActive.load() >= n;
    }
private:
    void acceptLoop(const std::stop_token &token)
    {
        while (!token.stop_requested())
        {
            pollfd descriptor{mSocket, POLLIN, 0};
            if (::poll(&descriptor, 1, 50) <= 0){continue;}
            const int client = ::accept(mSocket, nullptr, nullptr);
            if (client < 0){continue;}
            const std::scoped_lock lock{mMutex};
            mHandlers.emplace_back([this, client](const std::stop_token &stop)
            {
                handle(client, stop);
            });
        }
    }

    [[nodiscard]] static std::string toLower(std::string text)
    {
        std::ranges::transform(text, text.begin(), [](const unsigned char c)
        {
            return static_cast<char> (std::tolower(c));
        });
        return text;
    }

    [[nodiscard]] static std::string headerValue(const std::string &headers,
                                                 const std::string &name)
    {
        const auto lower = toLower(headers);
        const auto key = "\r\n" + toLower(name) + ":";
        const auto start = lower.find(key);
        if (start == std::string::npos){return {};}
        auto first = start + key.size();
        const auto last = headers.find("\r\n", first);
        while (first < last && headers[first] == ' '){++first;}
        return headers.substr(first, last - first);
    }

    /// @result False if the peer went away or we are stopping.
    [[nodiscard]] static bool receive(const int client,
                                      const std::stop_token &token,
                                      std::string &request)
    {
        std::vector<char> buffer(16384);
        while (!token.stop_requested())
        {
            pollfd descriptor{client, POLLIN, 0};
            const auto ready = ::poll(&descriptor, 1, 50);
            if (ready < 0){return false;}
            if (ready == 0){continue;}
            const auto received
                = ::recv(client, buffer.data(), buffer.size(), 0);
            if (received <= 0){return false;}
            request.append(buffer.data(), static_cast<size_t> (received));
            return true;
        }
        return false;
    }

    [[nodiscard]] static bool peerClosed(const int client)
    {
        char byte{0};
        const auto n = ::recv(client, &byte, 1, MSG_PEEK | MSG_DONTWAIT);
        return n == 0 || (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK);
    }

    void handle(const int client, const std::stop_token &token)
    {
        std::string request;
        while (request.find("\r\n\r\n") == std::string::npos)
        {
            if (!receive(client, token, request)){::close(client); return;}
        }
        const auto headerEnd = request.find("\r\n\r\n") + 4;
        const auto contentLength
            = headerValue(request.substr(0, headerEnd), "Content-Length");
        const size_t bodyLength
            = contentLength.empty() ? 0 : std::stoul(contentLength);
        while (request.size() < headerEnd + bodyLength)
        {
            if (!receive(client, token, request)){::close(client); return;}
        }
        ++mRequests;
        const auto nowActive = ++mActive;
        auto peak = mPeakActive.load();
        while (nowActive > peak &&
               !mPeakActive.compare_exchange_weak(peak, nowActive))
        {
        }
        int status{200};
        std::string body;
        Delivery delivery{Delivery::Respond};
        {
        std::unique_lock lock{mMutex};
        mLastBody = request.substr(headerEnd, bodyLength);
        mAuthorizations.push_back(
            headerValue(request.substr(0, headerEnd), "Authorization"));
        while (mHeld && !mStopping)
        {
            mCondition.wait_for(lock, std::chrono::milliseconds {20});
            if (mHeld && !mStopping && peerClosed(client))
            {
                ++mAbandoned;
                --mActive;
                ::close(client);
                return;
            }
        }
        status = mStatus;
        body = mBody;
        if (!mScript.empty())
        {
            status = mScript.front().status;
            body = std::move(mScript.front().body);
            delivery = mScript.front().delivery;
            mScript.pop_front();
        }
        }
        if (delivery == Delivery::CloseWithoutReply)
        {
            --mActive;
            ::close(client);
            return;
        }
        std::string response
        {
            "HTTP/1.1 " + std::to_string(status) + " Scripted\r\n"
            "Content-Type: application/vnd.fdsn.mseed\r\n"
            "Content-Length: " + std::to_string(body.size()) + "\r\n"
            "Connection: close\r\n"
            "\r\n" + body
        };
        if (delivery == Delivery::CutBody)
        {
            response.resize(response.size() - body.size()/2);
        }
        size_t sent{0};
        while (sent < response.size())
        {
            const auto n = ::send(client, response.data() + sent,
                                  response.size() - sent, MSG_NOSIGNAL);
            if (n <= 0){break;}
            sent += static_cast<size_t> (n);
        }
        --mActive;
        ::close(client);
    }

    struct Scripted
    {
        int status;
        std::string body;
        Delivery delivery;
    };
    std::jthread mAcceptThread;
    std::deque<Scripted> mScript;
    mutable std::mutex mMutex;
    std::condition_variable mCondition;
    std::vector<std::jthread> mHandlers;
    std::string mBody;
    std::string mLastBody;
    std::vector<std::string> mAuthorizations;
    std::atomic<int> mRequests{0};
    std::atomic<int> mActive{0};
    std::atomic<int> mPeakActive{0};
    std::atomic<int> mAbandoned{0};
    int mStatus{200};
    int mSocket{-1};
    uint16_t mPort{0};
    bool mHeld{false};
    bool mStopping{false};
};

}
#endif
