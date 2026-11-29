// Tests for the contract checks as they behave in THIS build (perfboard/core/Contracts.hpp).
//
// In a Release build (NDEBUG), PB_PRECONDITION and PB_INVARIANT are off and PB_ASSERT_ALWAYS is
// on. ContractsDeathTest.cpp covers the checks switched on.

#include "perfboard/core/Contracts.hpp"

#include <gtest/gtest.h>

namespace {

// Suites with death tests are named ...DeathTest, so GoogleTest runs them first.
TEST(ContractsAlwaysDeathTest, AssertAlwaysStopsTheProgramInEveryBuild)
{
    EXPECT_DEATH(PB_ASSERT_ALWAYS(1 + 1 == 3, "maths is broken"),
                 "assertion failed: 1 \\+ 1 == 3.*message: maths is broken");
}

TEST(ContractsTest, PassingChecksDoNothing)
{
    PB_ASSERT_ALWAYS(true, "never fails");
    PB_PRECONDITION(true, "never fails");
    PB_INVARIANT(true, "never fails");
    SUCCEED();
}

TEST(ContractsTest, DebugOnlyChecksDontRunTheirConditionInRelease)
{
#ifdef NDEBUG
    // Not const on purpose: the conditions below would increment it if they ever ran.
    int calls = 0; // NOLINT(misc-const-correctness): only touched in unevaluated conditions.
    PB_PRECONDITION(++calls > 0, "condition must not run in Release");
    PB_INVARIANT(++calls > 0, "condition must not run in Release");
    EXPECT_EQ(calls, 0);
#else
    GTEST_SKIP() << "Debug build: these checks are on here";
#endif
}

} // namespace
