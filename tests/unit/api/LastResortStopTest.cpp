// api::LastResortStop (B601): no call without a stop request, no call when the engine ends within the grace
// after one, and exactly one call when it doesn't. No KiCad.

#include "perfboard/api/LastResortStop.hpp"

#include <atomic>
#include <chrono>
#include <future>
#include <gtest/gtest.h>
#include <thread>

namespace {

using perfboard::api::LastResortStop;
using namespace std::chrono_literals;

TEST(LastResortStopTest, NoStopRequestNoCall)
{
    const std::atomic<bool> stopRequested{false};
    std::atomic<int> calls{0};
    {
        const LastResortStop watch(stopRequested, 1ms, [&calls] { ++calls; });
        std::this_thread::sleep_for(300ms); // three looks at the flag
    }
    EXPECT_EQ(calls.load(), 0);
}

TEST(LastResortStopTest, AnEngineThatEndsWithinTheGraceGetsNoCall)
{
    const std::atomic<bool> stopRequested{true};
    std::atomic<int> calls{0};
    const auto start = std::chrono::steady_clock::now();
    {
        const LastResortStop watch(stopRequested, 1h, [&calls] { ++calls; });
    }
    EXPECT_EQ(calls.load(), 0);
    EXPECT_LT(std::chrono::steady_clock::now() - start, 10s); // the watch ends at once, not after its grace
}

TEST(LastResortStopTest, AnEngineStillThereAfterTheGraceGetsOneCall)
{
    std::atomic<bool> stopRequested{false};
    std::atomic<int> calls{0};
    std::promise<void> called;
    const std::future<void> isCalled = called.get_future();
    const LastResortStop watch(stopRequested, 50ms, [&calls, &called] {
        if (++calls == 1) {
            called.set_value();
        }
    });
    stopRequested = true;
    ASSERT_EQ(isCalled.wait_for(30s), std::future_status::ready); // its own limit: a missing call fails here
    std::this_thread::sleep_for(200ms);                           // time for a wrong second call
    EXPECT_EQ(calls.load(), 1);
}

} // namespace
