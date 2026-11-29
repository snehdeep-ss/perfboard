#include "perfboard/api/LastResortStop.hpp"

#include <condition_variable>
#include <mutex>
#include <stop_token>
#include <utility>

namespace perfboard::api {

namespace {

// How soon the watch sees a stop request: the flag is set by a signal handler, which can't wake a waiting
// thread, so the watch looks at it this often (as the server's own loop does).
constexpr auto k_lookEvery = std::chrono::milliseconds(100);

void Watch(const std::stop_token& done, const std::atomic<bool>& stopRequested,
           const std::chrono::milliseconds grace, const std::function<void()>& onOverdue)
{
    // Only to sleep in a way the watch's end can wake at once: nothing is ever signalled on it.
    std::mutex mutex;
    std::condition_variable_any sleeper;
    std::unique_lock<std::mutex> lock(mutex);
    const auto never = [] { return false; };
    while (!stopRequested.load()) {
        static_cast<void>(sleeper.wait_for(lock, done, k_lookEvery, never));
        if (done.stop_requested()) {
            return;
        }
    }
    static_cast<void>(sleeper.wait_for(lock, done, grace, never));
    if (!done.stop_requested()) {
        onOverdue();
    }
}

} // namespace

LastResortStop::LastResortStop(const std::atomic<bool>& stopRequested, const std::chrono::milliseconds grace,
                               std::function<void()> onOverdue)
    : m_watch([&stopRequested, grace, onOverdue = std::move(onOverdue)](const std::stop_token& done) {
          Watch(done, stopRequested, grace, onOverdue);
      })
{
}

} // namespace perfboard::api
