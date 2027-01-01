#pragma once

// A thread-safe wakeup latch for an event-driven main loop (standard C++ only, no platform headers).
// Any thread may call notify(); a notify that arrives before wait_for() / wait_until() is retained
// so nothing queued between the loop's last drain and its sleep is missed.

#include <chrono>
#include <condition_variable>
#include <mutex>

namespace hailstone::core {

class LoopWake {
public:
    void notify() {
        {
            std::lock_guard lock(mutex_);
            pending_ = true;
        }
        cv_.notify_one();
    }

    // Waits until notify() has been called (consuming the pending flag) or `timeout` elapses.
    // Returns true if woken by notify(), false on timeout.
    template <class Rep, class Period>
    bool wait_for(std::chrono::duration<Rep, Period> timeout) {
        std::unique_lock lock(mutex_);
        const bool woken = cv_.wait_for(lock, timeout, [this] { return pending_; });
        if (woken) pending_ = false;
        return woken;
    }

    // Waits until notify() has been called (consuming the pending flag) or `deadline` passes.
    // Returns true if woken by notify(), false on timeout.
    template <class Clock, class Duration>
    bool wait_until(std::chrono::time_point<Clock, Duration> deadline) {
        std::unique_lock lock(mutex_);
        const bool woken = cv_.wait_until(lock, deadline, [this] { return pending_; });
        if (woken) pending_ = false;
        return woken;
    }

private:
    std::mutex mutex_;
    std::condition_variable cv_;
    bool pending_ = false;
};

} // namespace hailstone::core
