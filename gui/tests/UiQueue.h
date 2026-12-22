#pragma once

#include <chrono>
#include <deque>
#include <functional>
#ifdef _WIN32
#include <windows.h>
#else
#include <condition_variable>
#include <mutex>
#include <unistd.h>
#endif

namespace unison {

class UiQueue {
public:
    UiQueue() {
#ifdef _WIN32
        InitializeCriticalSection(&cs_);
#endif
    }
    ~UiQueue() {
#ifdef _WIN32
        DeleteCriticalSection(&cs_);
#endif
    }

    void post(std::function<void()> fn) {
#ifdef _WIN32
        EnterCriticalSection(&cs_);
        q_.push_back(std::move(fn));
        LeaveCriticalSection(&cs_);
        WakeConditionVariable(&posted_);
#else
        std::lock_guard<std::mutex> lk(mu_);
        q_.push_back(std::move(fn));
        posted_.notify_one();
#endif
    }

    // Wakes as soon as a callback is posted. Sleeping instead would round
    // benchmark timings up to the 15.6 ms Windows timer tick. The short
    // timeout is for predicates that do not depend on a callback.
    bool waitUntil(const std::function<bool()>& pred, int timeoutMs = 10000) {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (std::chrono::steady_clock::now() < deadline) {
            if (pred()) return true;
            if (auto fn = next(5)) fn();
        }
        return pred();
    }

private:
    // The next callback, or an empty function if none arrives in time.
    std::function<void()> next(int waitMs) {
        std::function<void()> fn;
#ifdef _WIN32
        EnterCriticalSection(&cs_);
        if (q_.empty()) SleepConditionVariableCS(&posted_, &cs_, waitMs);
#else
        std::unique_lock<std::mutex> lk(mu_);
        if (q_.empty()) posted_.wait_for(lk, std::chrono::milliseconds(waitMs));
#endif
        if (!q_.empty()) {
            fn = std::move(q_.front());
            q_.pop_front();
        }
#ifdef _WIN32
        LeaveCriticalSection(&cs_);
#endif
        return fn;
    }

    std::deque<std::function<void()>> q_;
#ifdef _WIN32
    CRITICAL_SECTION cs_{};
    CONDITION_VARIABLE posted_ = CONDITION_VARIABLE_INIT;
#else
    std::mutex mu_;
    std::condition_variable posted_;
#endif
};

} // namespace unison
