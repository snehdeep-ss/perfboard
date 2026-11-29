// api::BoardThread (M3-T5): jobs run on the owner's thread, one at a time; exceptions come back to the
// caller; after Stop() new jobs are refused and jobs already taken still run. No KiCad.

#include "perfboard/api/BoardThread.hpp"

#include <atomic>
#include <chrono>
#include <gtest/gtest.h>
#include <stdexcept>
#include <thread>

namespace {

using perfboard::api::BoardThread;
using namespace std::chrono_literals;

TEST(BoardThreadTest, JobsRunOnTheOwnersThread)
{
    BoardThread board;
    const std::thread::id owner = std::this_thread::get_id();
    std::thread::id ranOn;
    bool isPosted = false;
    std::thread caller([&] { isPosted = board.Run([&] { ranOn = std::this_thread::get_id(); }); });
    while (ranOn == std::thread::id()) {
        static_cast<void>(board.RunOne(10ms));
    }
    caller.join();
    EXPECT_TRUE(isPosted);
    EXPECT_EQ(ranOn, owner);
}

TEST(BoardThreadTest, AnExceptionComesBackToTheCaller)
{
    BoardThread board;
    std::atomic<bool> isCaught{false};
    std::thread caller([&] {
        try {
            static_cast<void>(board.Run([] { throw std::runtime_error("KiCad failed"); }));
        } catch (const std::runtime_error&) {
            isCaught = true;
        }
    });
    while (!isCaught) {
        static_cast<void>(board.RunOne(10ms));
    }
    caller.join();
    EXPECT_TRUE(isCaught);
}

TEST(BoardThreadTest, AfterStopNewJobsAreRefusedAndTakenJobsStillRun)
{
    BoardThread board;
    std::atomic<int> ran{0};
    std::thread first([&] { EXPECT_TRUE(board.Run([&] { ++ran; })); });
    while (board.GetPendingCount() == 0) { // the first job is taken, then stop
        std::this_thread::sleep_for(1ms);
    }
    board.Stop();
    EXPECT_FALSE(board.Run([&] { ran += 100; })); // refused: never runs
    while (board.RunOne(0ms)) {
    }
    first.join();
    EXPECT_EQ(ran, 1);
    EXPECT_FALSE(board.RunOne(0ms)); // stopped and empty
}

} // namespace
