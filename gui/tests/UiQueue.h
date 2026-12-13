#pragma once

#include <chrono>
#include <deque>
#include <functional>
#ifdef _WIN32
#include <windows.h>
#else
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
#else
        std::lock_guard<std::mutex> lk(mu_);
        q_.push_back(std::move(fn));
#endif
    }

    bool waitUntil(const std::function<bool()>& pred, int timeoutMs = 10000) {
        auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
        while (std::chrono::steady_clock::now() < deadline) {
            std::function<void()> fn;
            {
#ifdef _WIN32
                EnterCriticalSection(&cs_);
                if (!q_.empty()) {
                    fn = std::move(q_.front());
                    q_.pop_front();
                }
                LeaveCriticalSection(&cs_);
#else
                std::lock_guard<std::mutex> lk(mu_);
                if (!q_.empty()) {
                    fn = std::move(q_.front());
                    q_.pop_front();
                }
#endif
            }
            if (fn) {
                fn();
                if (pred()) return true;
            } else {
                if (pred()) return true;
#ifdef _WIN32
                Sleep(5);
#else
                usleep(5000);
#endif
            }
        }
        return pred();
    }

private:
    std::deque<std::function<void()>> q_;
#ifdef _WIN32
    CRITICAL_SECTION cs_{};
#else
    std::mutex mu_;
#endif
};

} // namespace unison
