// BoardThread: runs every job on ONE thread, the "board thread" (ADR-0013). KiCad keeps per-thread state
// (its item-ID generator is thread_local and seeded on the loading thread, ADR-0012), so all KiCad and
// kernel::Session work must stay on the thread that loaded the board. gRPC runs each call on a thread of
// its own pool; a handler posts its work here with Run() and waits for it. The owner (the server's main
// thread) calls RunOne() in a loop.
//
// After Stop(), Run() refuses new jobs (returns false, so the handler answers UNAVAILABLE), and jobs taken
// before still run: no handler can wait for a job nobody runs. An exception from a job comes back to the
// caller of Run(). No KiCad: unit-tested in tests/unit/api. Thread-safe.

#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <functional>
#include <future>
#include <mutex>

namespace perfboard::api {

class BoardThread
{
public:
    // From any thread but the board thread: runs `work` on the board thread and waits until it is done.
    // False if the board thread is stopping (then `work` is not run). Rethrows what `work` throws.
    [[nodiscard]] bool Run(const std::function<void()>& work);

    // On the board thread: runs one job if one arrives within `wait`. False once stopped and empty.
    [[nodiscard]] bool RunOne(std::chrono::milliseconds wait);

    // Stops taking jobs. Jobs already taken still run (keep calling RunOne until it returns false).
    void Stop();

    // Jobs waiting to run (for tests).
    [[nodiscard]] std::size_t GetPendingCount();

private:
    // The board thread owns the job (and its promise) while it runs it; the waiting caller holds only the
    // future, so it can return the moment the job is done without destroying anything still in use.
    struct Job
    {
        const std::function<void()>* work; // lives in the waiting caller's frame until the job is done
        std::promise<void> done;
    };

    std::mutex m_mutex;
    std::condition_variable m_wake;
    std::deque<Job> m_jobs;
    bool m_isStopped = false;
};

} // namespace perfboard::api
