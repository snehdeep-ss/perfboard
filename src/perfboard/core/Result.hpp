// Result<T>: either a value, or an ErrorCode saying why there is no value.
//
// Our own small version of C++23 std::expected (we target C++20). It never throws and never
// allocates, so it is safe in fast code (Zone A, docs/CODING_STANDARD.md §3.1).
// For functions that return no value, return a bare ErrorCode instead.
//
//   Result<Nm> FindWidth(...) {
//       if (!found) { return Result<Nm>::FromError(ErrorCode::k_NotFound); }
//       return Result<Nm>::FromValue(widthNm);
//   }
//   const Result<Nm> width = FindWidth(...);
//   if (!width.IsOk()) { return width.GetError(); }
//   Use(width.GetValueConst());

#pragma once

#include "perfboard/core/Contracts.hpp"
#include "perfboard/core/ErrorCode.hpp"

#include <optional>
#include <type_traits>
#include <utility>

namespace perfboard::core {

template <typename T> class [[nodiscard]] Result
{
    static_assert(!std::is_void_v<T>, "for no value, return a bare ErrorCode instead");
    static_assert(!std::is_reference_v<T>, "Result holds values; use a pointer type for references");
    static_assert(!std::is_same_v<std::remove_cv_t<T>, ErrorCode>, "Result<ErrorCode> is confusing; "
                                                                   "return a bare ErrorCode");

public:
    [[nodiscard]] static constexpr Result FromValue(T value) noexcept(std::is_nothrow_move_constructible_v<T>)
    {
        return Result(std::move(value));
    }

    // `code` must be a real error, not k_Ok.
    [[nodiscard]] static constexpr Result FromError(const ErrorCode code) noexcept
    {
        PB_PRECONDITION(code != ErrorCode::k_Ok, "Result::FromError needs a real error, not k_Ok");
        return Result(code);
    }

    [[nodiscard]] constexpr bool IsOk() const noexcept { return m_value.has_value(); }

    // k_Ok when the result holds a value.
    [[nodiscard]] constexpr ErrorCode GetError() const noexcept { return m_error; }

    // Only call when IsOk().
    [[nodiscard]] constexpr const T& GetValueConst() const& noexcept
    {
        PB_PRECONDITION(IsOk(), "Result::GetValueConst called on an error");
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access): IsOk() is this function's precondition.
        return *m_value;
    }

    // Not allowed on a temporary: the reference would point at a destroyed object.
    // Use std::move(result).TakeValue() instead.
    [[nodiscard]] const T& GetValueConst() const&& = delete;

    // Moves the value out. Only call when IsOk(), and only on a temporary or std::move(result).
    [[nodiscard]] constexpr T TakeValue() && noexcept(std::is_nothrow_move_constructible_v<T>)
    {
        PB_PRECONDITION(IsOk(), "Result::TakeValue called on an error");
        // NOLINTNEXTLINE(bugprone-unchecked-optional-access): IsOk() is this function's precondition.
        return std::move(*m_value);
    }

private:
    constexpr explicit Result(T value) noexcept(std::is_nothrow_move_constructible_v<T>)
        : m_value(std::move(value))
    {
    }

    constexpr explicit Result(const ErrorCode code) noexcept : m_error(code) {}

    std::optional<T> m_value;
    ErrorCode m_error = ErrorCode::k_Ok;
};

} // namespace perfboard::core
