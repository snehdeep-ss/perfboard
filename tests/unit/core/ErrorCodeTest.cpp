// Tests for ErrorCode and its names (perfboard/core/ErrorCode.hpp).

#include "perfboard/core/ErrorCode.hpp"

#include <gtest/gtest.h>

namespace {

using perfboard::core::ErrorCode;
using perfboard::core::ToString;

static_assert(sizeof(ErrorCode) == 1);
static_assert(static_cast<int>(ErrorCode::k_Ok) == 0);

TEST(ErrorCodeTest, NamesAreStable)
{
    // These names are part of the API contract (ErrorCode.hpp), so every one is pinned here.
    EXPECT_EQ(ToString(ErrorCode::k_Ok), "ok");
    EXPECT_EQ(ToString(ErrorCode::k_InvalidArgument), "invalid_argument");
    EXPECT_EQ(ToString(ErrorCode::k_NotFound), "not_found");
    EXPECT_EQ(ToString(ErrorCode::k_OutOfRange), "out_of_range");
    EXPECT_EQ(ToString(ErrorCode::k_Conflict), "conflict");
    EXPECT_EQ(ToString(ErrorCode::k_BudgetExceeded), "budget_exceeded");
    EXPECT_EQ(ToString(ErrorCode::k_IoError), "io_error");
    EXPECT_EQ(ToString(ErrorCode::k_Internal), "internal");
}

TEST(ErrorCodeTest, UnknownValueHasAName)
{
    // Only reachable by casting a raw number; it must still not crash or return garbage.
    EXPECT_EQ(ToString(static_cast<ErrorCode>(200)), "unknown");
}

} // namespace
