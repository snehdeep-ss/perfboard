// LastResortStop (B601): the engine must end when it is asked to stop. After a stop request (SIGTERM or
// SIGINT in `serve`), the server stops taking calls, a running place or route job is cancelled, and the
// board thread finishes the job it runs (any other call runs on to its end). A job stuck in a call that never
// returns (B601: KiCad's zone fill waited forever) would keep the process alive for ever, and only SIGKILL
// would end it. So this watch waits for the stop request, then gives the engine `grace` to end on its own; if
// it is still there, the watch calls `onOverdue` once, from its own thread (the server ends the process
// there). Destroying the watch (the engine ended in time) ends it at once, with no call.
//
// No KiCad: unit-tested in tests/unit/api. `stopRequested` must outlive the watch.

#pragma once

#include <atomic>
#include <chrono>
#include <functional>
#include <thread>

namespace perfboard::api {

class LastResortStop
{
public:
    LastResortStop(const std::atomic<bool>& stopRequested, std::chrono::milliseconds grace,
                   std::function<void()> onOverdue);
    ~LastResortStop() = default; // std::jthread asks the watch to stop, then waits for it

    LastResortStop(const LastResortStop&) = delete;
    LastResortStop& operator=(const LastResortStop&) = delete;
    LastResortStop(LastResortStop&&) = delete;
    LastResortStop& operator=(LastResortStop&&) = delete;

private:
    std::jthread m_watch;
};

} // namespace perfboard::api
