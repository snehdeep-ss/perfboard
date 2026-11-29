// Quantity: a whole number with a unit attached, so units can't be mixed by mistake.
//
// Adding nanometres to tenths of a degree is a compile error, and a plain number never turns
// into a Quantity by itself (the constructor is explicit, docs/CODING_STANDARD.md S-7).
// The concrete unit types (Nm, Ddeg) are in Units.hpp.
//
// Only the maths that makes sense for a unit is allowed: add and subtract two of the same
// unit, scale by a plain number, compare. A Quantity is as cheap as the plain integer inside it.

#pragma once

#include <compare>
#include <concepts>

namespace perfboard::core {

// TTag is an empty struct that only makes each unit a different type.
template <typename TTag, std::signed_integral TRep> class Quantity
{
public:
    using Rep = TRep;

    constexpr Quantity() noexcept = default;
    constexpr explicit Quantity(const TRep value) noexcept : m_value(value) {}

    [[nodiscard]] constexpr TRep GetValue() const noexcept { return m_value; }

    [[nodiscard]] friend constexpr Quantity operator+(const Quantity a, const Quantity b) noexcept
    {
        return Quantity(static_cast<TRep>(a.m_value + b.m_value));
    }

    [[nodiscard]] friend constexpr Quantity operator-(const Quantity a, const Quantity b) noexcept
    {
        return Quantity(static_cast<TRep>(a.m_value - b.m_value));
    }

    [[nodiscard]] constexpr Quantity operator-() const noexcept
    {
        return Quantity(static_cast<TRep>(-m_value));
    }

    [[nodiscard]] friend constexpr Quantity operator*(const Quantity a, const TRep factor) noexcept
    {
        return Quantity(static_cast<TRep>(a.m_value * factor));
    }

    [[nodiscard]] friend constexpr Quantity operator*(const TRep factor, const Quantity a) noexcept
    {
        return a * factor;
    }

    constexpr Quantity& operator+=(const Quantity other) noexcept
    {
        m_value = static_cast<TRep>(m_value + other.m_value);
        return *this;
    }

    constexpr Quantity& operator-=(const Quantity other) noexcept
    {
        m_value = static_cast<TRep>(m_value - other.m_value);
        return *this;
    }

    friend constexpr bool operator==(Quantity a, Quantity b) noexcept = default;
    friend constexpr auto operator<=>(Quantity a, Quantity b) noexcept = default;

private:
    TRep m_value = 0;
};

} // namespace perfboard::core
