// Tests for Result<T> (perfboard/core/Result.hpp).

#include "perfboard/core/Result.hpp"

#include "perfboard/core/ErrorCode.hpp"
#include "perfboard/core/Units.hpp"

#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <utility>

namespace {

using perfboard::core::ErrorCode;
using perfboard::core::Nm;
using perfboard::core::Result;

static_assert([] {
    const auto result = Result<int>::FromValue(42);
    return result.IsOk() && result.GetError() == ErrorCode::k_Ok && result.GetValueConst() == 42;
}());
static_assert([] {
    const auto result = Result<int>::FromError(ErrorCode::k_NotFound);
    return !result.IsOk() && result.GetError() == ErrorCode::k_NotFound;
}());
static_assert(Result<Nm>::FromValue(Nm(7)).TakeValue() == Nm(7));

// Result is for fast code (Zone A): none of it may throw.
static_assert(noexcept(Result<int>::FromValue(1)));
static_assert(noexcept(Result<int>::FromError(ErrorCode::k_NotFound)));
static_assert(noexcept(std::declval<const Result<int>&>().IsOk()));
static_assert(noexcept(std::declval<const Result<int>&>().GetError()));
static_assert(noexcept(std::declval<const Result<int>&>().GetValueConst()));
static_assert(noexcept(std::declval<Result<int>>().TakeValue()));

// Reading a reference out of a temporary Result would dangle, so it must not compile.
template <typename T>
concept CanReadTemporary = requires { std::declval<Result<T>>().GetValueConst(); };
static_assert(!CanReadTemporary<int>);

TEST(ResultTest, KeepsANonTrivialValue)
{
    const auto text = Result<std::string>::FromValue(std::string(100, 'x'));
    ASSERT_TRUE(text.IsOk());
    EXPECT_EQ(text.GetError(), ErrorCode::k_Ok);
    EXPECT_EQ(text.GetValueConst().size(), 100U);
}

TEST(ResultTest, KeepsItsError)
{
    const auto failed = Result<std::string>::FromError(ErrorCode::k_Conflict);
    EXPECT_FALSE(failed.IsOk());
    EXPECT_EQ(failed.GetError(), ErrorCode::k_Conflict);
}

TEST(ResultTest, TakeValueMovesAnOwnedValueOut)
{
    auto owned = Result<std::unique_ptr<int>>::FromValue(std::make_unique<int>(5));
    ASSERT_TRUE(owned.IsOk());
    const std::unique_ptr<int> taken = std::move(owned).TakeValue();
    ASSERT_NE(taken, nullptr);
    EXPECT_EQ(*taken, 5);
}

} // namespace
