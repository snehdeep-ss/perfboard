#include "perfboard/solvers/WallDistance.hpp"

#include "perfboard/core/Contracts.hpp"

#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <span>

namespace perfboard::solvers::wall_distance {

namespace {

__extension__ using Int128 = __int128;

// a × b, all 256 bits of it.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): a product, either order
Uint256 Multiply(const Uint128 a, const Uint128 b) noexcept
{
    constexpr Uint128 k_lowMask = std::numeric_limits<std::uint64_t>::max();
    const Uint128 a0 = a & k_lowMask;
    const Uint128 a1 = a >> 64U;
    const Uint128 b0 = b & k_lowMask;
    const Uint128 b1 = b >> 64U;
    const Uint128 low = a0 * b0;
    const Uint128 middleA = a1 * b0;
    const Uint128 middleB = a0 * b1;
    const Uint128 high = a1 * b1;
    // The middle column, with the carry out of the low half's top 64 bits.
    const Uint128 middle = (low >> 64U) + (middleA & k_lowMask) + (middleB & k_lowMask);
    Uint256 product;
    product.low = (low & k_lowMask) | (middle << 64U);
    product.high = high + (middleA >> 64U) + (middleB >> 64U) + (middle >> 64U);
    return product;
}

bool IsLess(const Uint256& a, const Uint256& b) noexcept
{
    return a.high != b.high ? a.high < b.high : a.low < b.low;
}

// `value` × 4 (it has room: a squared distance's top is below 2^131).
Uint256 TimesFour(const Uint256& value) noexcept
{
    return {(value.high << 2U) | (value.low >> 126U), value.low << 2U};
}

Uint128 Magnitude(const Int128 value) noexcept
{
    return value < 0 ? static_cast<Uint128>(-value) : static_cast<Uint128>(value);
}

double ToDouble(const Uint256& value) noexcept
{
    constexpr double k_two64 = 18446744073709551616.0;
    const auto part = [](const Uint128 v) {
        return (static_cast<double>(static_cast<std::uint64_t>(v >> 64U)) * k_two64) +
               static_cast<double>(static_cast<std::uint64_t>(v));
    };
    return (part(value.high) * k_two64 * k_two64) + part(value.low);
}

SquaredDistance Whole(const Uint128 value) noexcept
{
    return {{0, value}, 1};
}

Int128 Cross(const Int128 ax, const Int128 ay, const Int128 bx, const Int128 by) noexcept
{
    return (ax * by) - (ay * bx);
}

// The side of c from the line a-b: 1 left, -1 right, 0 on it.
int SideOf(const model::Point a, const model::Point b, const model::Point c) noexcept
{
    const Int128 value =
        Cross(Int128{b.x.GetValue()} - a.x.GetValue(), Int128{b.y.GetValue()} - a.y.GetValue(),
              Int128{c.x.GetValue()} - a.x.GetValue(), Int128{c.y.GetValue()} - a.y.GetValue());
    if (value == 0) {
        return 0;
    }
    return value > 0 ? 1 : -1;
}

// Whether c, on the line through a and b, lies between them.
bool IsWithin(const model::Point a, const model::Point b, const model::Point c) noexcept
{
    return std::min(a.x, b.x) <= c.x && c.x <= std::max(a.x, b.x) && std::min(a.y, b.y) <= c.y &&
           c.y <= std::max(a.y, b.y);
}

bool DoLinesMeet(const model::Point a, const model::Point b, const model::Point c,
                 const model::Point d) noexcept
{
    const int abc = SideOf(a, b, c);
    const int abd = SideOf(a, b, d);
    const int cda = SideOf(c, d, a);
    const int cdb = SideOf(c, d, b);
    if (abc * abd < 0 && cda * cdb < 0) {
        return true;
    }
    return (abc == 0 && IsWithin(a, b, c)) || (abd == 0 && IsWithin(a, b, d)) ||
           (cda == 0 && IsWithin(c, d, a)) || (cdb == 0 && IsWithin(c, d, b));
}

} // namespace

bool IsTwiceBelow(const SquaredDistance& distance, const std::int64_t twiceLimitNm) noexcept
{
    PB_PRECONDITION(twiceLimitNm >= 0, "IsTwiceBelow: a limit below 0");
    const auto limit = static_cast<Uint128>(twiceLimitNm);
    return IsLess(TimesFour(distance.num), Multiply(limit * limit, distance.den));
}

bool IsTwiceAtMost(const SquaredDistance& distance, const std::int64_t twiceLimitNm) noexcept
{
    PB_PRECONDITION(twiceLimitNm >= 0, "IsTwiceAtMost: a limit below 0");
    const auto limit = static_cast<Uint128>(twiceLimitNm);
    return !IsLess(Multiply(limit * limit, distance.den), TimesFour(distance.num));
}

std::int64_t TwiceFloor(const SquaredDistance& distance) noexcept
{
    const double guess = 2.0 * std::sqrt(ToDouble(distance.num) / static_cast<double>(distance.den));
    auto twice = static_cast<std::int64_t>(std::floor(guess));
    while (twice > 0 && IsTwiceBelow(distance, twice)) {
        --twice;
    }
    while (!IsTwiceBelow(distance, twice + 1)) {
        ++twice;
    }
    return twice;
}

SquaredDistance Nearer(const SquaredDistance& a, const SquaredDistance& b) noexcept
{
    // a.num / a.den < b.num / b.den, with both tops below 2^131 and both bottoms below 2^66: the products
    // need more than 256 bits only in theory, so compare a.num × b.den against b.num × a.den by halves.
    const Uint256 left = Multiply(a.num.low, b.den);
    const Uint256 right = Multiply(b.num.low, a.den);
    const Uint256 leftHigh = Multiply(a.num.high, b.den); // shifted up by 128 bits
    const Uint256 rightHigh = Multiply(b.num.high, a.den);
    // Sum each side as (high part << 128) + low part, in 384 bits: [top, middle, bottom].
    const auto sum = [](const Uint256& high, const Uint256& low) {
        const Uint128 middle = low.high + high.low;
        const Uint128 carry = middle < low.high ? 1 : 0;
        return std::array<Uint128, 3>{high.high + carry, middle, low.low};
    };
    const std::array<Uint128, 3> l = sum(leftHigh, left);
    const std::array<Uint128, 3> r = sum(rightHigh, right);
    return l < r ? a : b;
}

SquaredDistance LineToPoint(const model::Point a, const model::Point b, const model::Point p) noexcept
{
    const Int128 dx = Int128{b.x.GetValue()} - a.x.GetValue();
    const Int128 dy = Int128{b.y.GetValue()} - a.y.GetValue();
    const Int128 vx = Int128{p.x.GetValue()} - a.x.GetValue();
    const Int128 vy = Int128{p.y.GetValue()} - a.y.GetValue();
    const auto squared = [](const Int128 x, const Int128 y) {
        return Magnitude(x) * Magnitude(x) + Magnitude(y) * Magnitude(y);
    };
    const Int128 along = (vx * dx) + (vy * dy);
    const Uint128 length = squared(dx, dy);
    if (along <= 0) {
        return Whole(squared(vx, vy));
    }
    if (static_cast<Uint128>(along) >= length) {
        return Whole(
            squared(Int128{p.x.GetValue()} - b.x.GetValue(), Int128{p.y.GetValue()} - b.y.GetValue()));
    }
    const Uint128 cross = Magnitude(Cross(dx, dy, vx, vy));
    return {Multiply(cross, cross), length};
}

SquaredDistance LineToLine(const model::Point a, const model::Point b, const model::Point c,
                           const model::Point d) noexcept
{
    if (DoLinesMeet(a, b, c, d)) {
        return Whole(0);
    }
    const SquaredDistance first = Nearer(LineToPoint(a, b, c), LineToPoint(a, b, d));
    const SquaredDistance second = Nearer(LineToPoint(c, d, a), LineToPoint(c, d, b));
    return Nearer(first, second);
}

bool IsInside(const std::span<const model::Point> ring, const model::Point p) noexcept
{
    bool isInside = false;
    for (std::size_t k = 0; k < ring.size(); ++k) {
        const model::Point s = ring[k];
        const model::Point t = ring[(k + 1) % ring.size()];
        if ((s.y > p.y) == (t.y > p.y)) {
            continue; // this side doesn't cross the ray's row
        }
        // Whether the ray from p towards +x crosses the side: p.x < the side's x at p.y.
        const Int128 rise = Int128{t.y.GetValue()} - s.y.GetValue();
        const Int128 left = (Int128{p.x.GetValue()} - s.x.GetValue()) * rise;
        const Int128 right =
            (Int128{p.y.GetValue()} - s.y.GetValue()) * (Int128{t.x.GetValue()} - s.x.GetValue());
        if (rise > 0 ? left < right : left > right) {
            isInside = !isInside;
        }
    }
    return isInside;
}

SquaredDistance LineToPolygon(const model::Point a, const model::Point b,
                              const std::span<const model::Point> ring) noexcept
{
    PB_PRECONDITION(ring.size() >= 3, "LineToPolygon: fewer than 3 points");
    if (IsInside(ring, a)) {
        return Whole(0);
    }
    SquaredDistance nearest = LineToLine(a, b, ring[ring.size() - 1], ring[0]);
    for (std::size_t k = 0; k + 1 < ring.size(); ++k) {
        nearest = Nearer(nearest, LineToLine(a, b, ring[k], ring[k + 1]));
    }
    return nearest;
}

SquaredDistance LineToBox(const model::Point a, const model::Point b, const model::Box& box) noexcept
{
    const std::array<model::Point, 4> ring{
        {box.min, {box.max.x, box.min.y}, box.max, {box.min.x, box.max.y}}};
    return LineToPolygon(a, b, ring);
}

SquaredDistance LineToChain(const model::Point a, const model::Point b,
                            const std::span<const model::Point> points) noexcept
{
    PB_PRECONDITION(!points.empty(), "LineToChain: no point");
    SquaredDistance nearest = LineToPoint(a, b, points[0]);
    for (std::size_t k = 0; k + 1 < points.size(); ++k) {
        nearest = Nearer(nearest, LineToLine(a, b, points[k], points[k + 1]));
    }
    return nearest;
}

} // namespace perfboard::solvers::wall_distance
