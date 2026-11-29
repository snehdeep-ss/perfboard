// Death tests for the contract checks switched ON. This file and core's own .cpp files are built
// into their own program with -UNDEBUG (see CMakeLists.txt), so PB_PRECONDITION and PB_INVARIANT
// are on even in Release.
//
// A death test runs the statement in a child process and checks that it stops the program with
// the expected message on stderr.

#include "perfboard/core/Contracts.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/ErrorCode.hpp"
#include "perfboard/core/Result.hpp"

#include <gtest/gtest.h>

#ifdef NDEBUG
#error "this file must be built with contracts on (-UNDEBUG)"
#endif

namespace {

using perfboard::core::ErrorCode;
using perfboard::core::Result;

TEST(ContractsDeathTest, BrokenPreconditionStopsTheProgram)
{
    EXPECT_DEATH(PB_PRECONDITION(2 < 1, "two is less than one"),
                 "precondition failed: 2 < 1.*message: two is less than one");
}

TEST(ContractsDeathTest, BrokenInvariantStopsTheProgram)
{
    EXPECT_DEATH(PB_INVARIANT(false, "state went bad"), "invariant failed: false.*message: state went bad");
}

TEST(ContractsDeathTest, FailureNamesTheFileAndLine)
{
    EXPECT_DEATH(PB_PRECONDITION(false, "where am I"), "at: .*ContractsDeathTest\\.cpp:[0-9]+");
}

TEST(ContractsDeathTest, ReadingTheValueOfAnErrorResultStopsTheProgram)
{
    const auto failed = Result<int>::FromError(ErrorCode::k_NotFound);
    EXPECT_DEATH(static_cast<void>(failed.GetValueConst()), "precondition failed: IsOk\\(\\)");
}

TEST(ContractsDeathTest, TakingTheValueOfAnErrorResultStopsTheProgram)
{
    EXPECT_DEATH(static_cast<void>(Result<int>::FromError(ErrorCode::k_NotFound).TakeValue()),
                 "precondition failed: IsOk\\(\\)");
}

TEST(ContractsDeathTest, EngineExceptionRejectsOk)
{
    // This check is in EngineException.cpp, which this program compiles with contracts on.
    // The constructor stops the program before the throw can happen.
    EXPECT_DEATH(
        { throw perfboard::core::EngineException(ErrorCode::k_Ok, "no error"); },
        "needs a real error, not k_Ok");
}

TEST(ContractsDeathTest, ResultFromErrorRejectsOk)
{
    EXPECT_DEATH(static_cast<void>(Result<int>::FromError(ErrorCode::k_Ok)), "needs a real error, not k_Ok");
}

} // namespace
