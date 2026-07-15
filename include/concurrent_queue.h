#pragma once

#include <condition_variable>
#include <deque>
#include <mutex>

// Multi-producer, single-consumer queue. The network thread pushes; the
// matching thread blocks on the condition variable until there is work.
template <typename T>
class ConcurrentQueue {
public:
    void push(T value) {
        {
            std::lock_guard<std::mutex> lock(mu_);
            if (closed_) return;
            q_.push_back(std::move(value));
        }
        cv_.notify_one();
    }

    // Blocks until an item is available. Returns false once the queue is
    // closed and fully drained, which is the consumer's signal to exit.
    bool pop(T& out) {
        std::unique_lock<std::mutex> lock(mu_);
        cv_.wait(lock, [this] { return !q_.empty() || closed_; });
        if (q_.empty()) return false;
        out = std::move(q_.front());
        q_.pop_front();
        return true;
    }

    void close() {
        {
            std::lock_guard<std::mutex> lock(mu_);
            closed_ = true;
        }
        cv_.notify_all();
    }

private:
    std::mutex mu_;
    std::condition_variable cv_;
    std::deque<T> q_;
    bool closed_ = false;
};
