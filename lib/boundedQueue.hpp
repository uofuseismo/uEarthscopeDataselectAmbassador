#ifndef PRIVATE_BOUNDED_QUEUE_HPP
#define PRIVATE_BOUNDED_QUEUE_HPP
#include <condition_variable>
#include <mutex>
#include <optional>
#include <queue>

namespace UEarthscopeDataselectAmbassador
{

template<typename T>
class BoundedQueue
{
public:
    explicit BoundedQueue(size_t capacity) :
        mCapacity(capacity)
    {
        if (mCapacity < 1)
        {
            throw std::invalid_argument("Capacity must be positive");
        }
    }

    /// @result False if the queue is full or closed.
    [[nodiscard]] bool tryPush(T &&item)
    {
        {
        std::scoped_lock lock{mMutex};
        if (mClosed || mQueue.size() >= mCapacity){return false;}
        mQueue.push(std::move(item));
        }
        mCondition.notify_one();   // outside the lock so the woken worker doesn't block on it
        return true;
    }

    /// @result The next item, or std::nullopt once the queue is empty AND closed.
    [[nodiscard]] std::optional<T> waitAndPop()
    {
        std::unique_lock lock{mMutex};
        mCondition.wait(lock, [this]
                        {
                            return !mQueue.empty() || mClosed;
                        });
        if (mQueue.empty()){return std::nullopt;}
        auto item = std::make_optional<T> (std::move(mQueue.front()));
        mQueue.pop();
        return item;
    }

    /// @brief Rejects further pushes and wakes every waiting worker.
    void close()
    {
        {
        std::scoped_lock lock{mMutex};
        mClosed = true;
        }
        mCondition.notify_all();
    }

private:
    size_t mCapacity;
    mutable std::mutex mMutex;
    std::condition_variable mCondition;
    std::queue<T> mQueue;
    bool mClosed{false};
};

}
#endif
