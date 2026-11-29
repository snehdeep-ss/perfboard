// WorkerProcess (M8b-T8) with small shell programs as workers: an echo, one that ends, one that never
// answers, one whose answer has no end. No KiCad, no schematic worker.

#include "perfboard/kernel/WorkerProcess.hpp"

#include "perfboard/core/EngineException.hpp"

#include <csignal>
#include <gtest/gtest.h>
#include <string>
#include <variant>
#include <vector>

namespace perfboard::kernel {
namespace {

constexpr std::int32_t k_timeLimitMs = 10'000;
constexpr std::size_t k_maxAnswerBytes = 1'000'000;

// A worker made of one shell script.
std::vector<std::string> Shell(const std::string& script)
{
    return {"/bin/sh", "-c", script};
}

constexpr const char* k_echo = R"(while IFS= read -r line; do printf '%s\n' "$line"; done)";

TEST(WorkerProcessTest, AnswersEachLineWithOneLine)
{
    WorkerProcess worker(Shell(k_echo));
    for (const std::string& line : std::vector<std::string>{"one", "two two", std::string(200'000, 'x')}) {
        const auto answer = worker.Exchange(line, k_timeLimitMs, k_maxAnswerBytes);
        ASSERT_TRUE(std::holds_alternative<std::string>(answer));
        EXPECT_EQ(std::get<std::string>(answer), line);
    }
    EXPECT_TRUE(worker.IsRunning());
    worker.Stop("", WorkerProcess::k_stopGraceMs); // its input ends, so it ends
    EXPECT_FALSE(worker.IsRunning());
    EXPECT_EQ(worker.DescribeEnd(), "it exited with code 0");
}

TEST(WorkerProcessTest, AWorkerThatEndsIsSeenAndEveryLaterExchangeFails)
{
    WorkerProcess worker(Shell("read -r line; exit 3"));
    const auto answer = worker.Exchange("hello", k_timeLimitMs, k_maxAnswerBytes);
    ASSERT_TRUE(std::holds_alternative<WorkerFailure>(answer));
    EXPECT_EQ(std::get<WorkerFailure>(answer).kind, WorkerFailure::Kind::k_Died);
    EXPECT_NE(std::get<WorkerFailure>(answer).detail.find("exited with code 3"), std::string::npos)
        << std::get<WorkerFailure>(answer).detail;
    const auto again = worker.Exchange("hello", k_timeLimitMs, k_maxAnswerBytes);
    ASSERT_TRUE(std::holds_alternative<WorkerFailure>(again));
    EXPECT_EQ(std::get<WorkerFailure>(again).kind, WorkerFailure::Kind::k_Died);
}

TEST(WorkerProcessTest, AWorkerKilledMidCallIsSeenWithItsSignal)
{
    WorkerProcess worker(Shell("read -r line; kill -9 $$"));
    const auto answer = worker.Exchange("hello", k_timeLimitMs, k_maxAnswerBytes);
    ASSERT_TRUE(std::holds_alternative<WorkerFailure>(answer));
    EXPECT_NE(std::get<WorkerFailure>(answer).detail.find("signal ended it (9)"), std::string::npos)
        << std::get<WorkerFailure>(answer).detail;
}

TEST(WorkerProcessTest, AWriteToAWorkerThatEndedNeverRaisesSigpipe)
{
    WorkerProcess worker(Shell("exit 0"));
    while (worker.IsRunning()) {
    }
    // A big line: the write fails (the pipe is closed), and the test program goes on.
    const auto answer = worker.Exchange(std::string(1'000'000, 'x'), k_timeLimitMs, k_maxAnswerBytes);
    ASSERT_TRUE(std::holds_alternative<WorkerFailure>(answer));
    EXPECT_EQ(std::get<WorkerFailure>(answer).kind, WorkerFailure::Kind::k_Died);
}

TEST(WorkerProcessTest, NoAnswerInTimeStopsTheWorker)
{
    WorkerProcess worker(Shell("read -r line; sleep 30"));
    const auto answer = worker.Exchange("hello", 200, k_maxAnswerBytes);
    ASSERT_TRUE(std::holds_alternative<WorkerFailure>(answer));
    EXPECT_EQ(std::get<WorkerFailure>(answer).kind, WorkerFailure::Kind::k_TimedOut);
    EXPECT_FALSE(worker.IsRunning());
}

TEST(WorkerProcessTest, AnAnswerWithNoEndPastItsLimitStopsTheWorker)
{
    WorkerProcess worker(Shell("read -r line; while :; do printf 'aaaaaaaaaaaaaaaa'; done"));
    const auto answer = worker.Exchange("hello", k_timeLimitMs, 100'000);
    ASSERT_TRUE(std::holds_alternative<WorkerFailure>(answer));
    EXPECT_EQ(std::get<WorkerFailure>(answer).kind, WorkerFailure::Kind::k_TooBig);
    EXPECT_FALSE(worker.IsRunning());
}

TEST(WorkerProcessTest, StopKillsAWorkerThatDoesNotEndByItself)
{
    WorkerProcess worker(Shell("trap '' TERM; while :; do sleep 1; done"));
    worker.Stop("quit", 100);
    EXPECT_FALSE(worker.IsRunning());
    EXPECT_EQ(worker.DescribeEnd(), "a signal ended it (9)");
}

TEST(WorkerProcessTest, AMissingProgramIsRefused)
{
    try {
        const WorkerProcess worker({"/no/such/program"});
        FAIL() << "started";
    } catch (const core::EngineException& error) {
        EXPECT_EQ(error.GetCode(), core::ErrorCode::k_NotFound);
    }
}

} // namespace
} // namespace perfboard::kernel
