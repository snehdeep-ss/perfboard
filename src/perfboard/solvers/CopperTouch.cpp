#include "perfboard/solvers/CopperTouch.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>

namespace perfboard::solvers {

namespace {

struct Vec
{
    std::int64_t x = 0;
    std::int64_t y = 0;
};

Vec ToVec(const model::Point& point) noexcept
{
    return {point.x.GetValue(), point.y.GetValue()};
}

// (a - o) x (b - o): its sign says on which side of the line o-a the point b lies. The products fit while no
// two points are more than 2^31 nm (2.1 m) apart along an axis: far more than any board.
std::int64_t Cross(const Vec o, const Vec a, const Vec b) noexcept
{
    return ((a.x - o.x) * (b.y - o.y)) - ((a.y - o.y) * (b.x - o.x));
}

int Sign(const std::int64_t value) noexcept
{
    if (value > 0) {
        return 1;
    }
    return value < 0 ? -1 : 0;
}

// Whether c lies on the line piece a-b, given that the three are on one line.
bool IsBetween(const Vec a, const Vec b, const Vec c) noexcept
{
    return std::min(a.x, b.x) <= c.x && c.x <= std::max(a.x, b.x) && std::min(a.y, b.y) <= c.y &&
           c.y <= std::max(a.y, b.y);
}

// Whether the line pieces a-b and c-d share a point.
bool Meet(const Vec a, const Vec b, const Vec c, const Vec d) noexcept
{
    const int abc = Sign(Cross(a, b, c));
    const int abd = Sign(Cross(a, b, d));
    const int cda = Sign(Cross(c, d, a));
    const int cdb = Sign(Cross(c, d, b));
    if (abc != abd && cda != cdb) {
        return true;
    }
    return (abc == 0 && IsBetween(a, b, c)) || (abd == 0 && IsBetween(a, b, d)) ||
           (cda == 0 && IsBetween(c, d, a)) || (cdb == 0 && IsBetween(c, d, b));
}

// The square of the distance from p to the line piece a-b.
double SquareToPiece(const Vec p, const Vec a, const Vec b) noexcept
{
    const auto abX = static_cast<double>(b.x - a.x);
    const auto abY = static_cast<double>(b.y - a.y);
    const auto apX = static_cast<double>(p.x - a.x);
    const auto apY = static_cast<double>(p.y - a.y);
    const double lengthSquare = (abX * abX) + (abY * abY);
    const double along =
        lengthSquare > 0.0 ? std::clamp(((apX * abX) + (apY * abY)) / lengthSquare, 0.0, 1.0) : 0.0;
    const double offX = apX - (along * abX);
    const double offY = apY - (along * abY);
    return (offX * offX) + (offY * offY);
}

// A point in doubles, for the spot between two centre lines.
struct Spot
{
    double x = 0.0;
    double y = 0.0;
};

// The point of the line piece a-b nearest to p.
Spot NearestOnPiece(const Vec p, const Vec a, const Vec b) noexcept
{
    const auto abX = static_cast<double>(b.x - a.x);
    const auto abY = static_cast<double>(b.y - a.y);
    const auto apX = static_cast<double>(p.x - a.x);
    const auto apY = static_cast<double>(p.y - a.y);
    const double lengthSquare = (abX * abX) + (abY * abY);
    const double along =
        lengthSquare > 0.0 ? std::clamp(((apX * abX) + (apY * abY)) / lengthSquare, 0.0, 1.0) : 0.0;
    return {static_cast<double>(a.x) + (along * abX), static_cast<double>(a.y) + (along * abY)};
}

// The square of the distance between the line pieces a-b and c-d.
double SquareBetween(const Vec a, const Vec b, const Vec c, const Vec d) noexcept
{
    if (Meet(a, b, c, d)) {
        return 0.0;
    }
    return std::min(
        {SquareToPiece(a, c, d), SquareToPiece(b, c, d), SquareToPiece(c, a, b), SquareToPiece(d, a, b)});
}

// The square of the distance from the line piece a-b to `box` (0 if they share a point).
double SquareToBox(const Vec a, const Vec b, const model::Box& box) noexcept
{
    if (BoxHolds(box, {core::Nm(a.x), core::Nm(a.y)}) || BoxHolds(box, {core::Nm(b.x), core::Nm(b.y)})) {
        return 0.0;
    }
    const Vec low = ToVec(box.min);
    const Vec high = ToVec(box.max);
    const Vec lowHigh{low.x, high.y};
    const Vec highLow{high.x, low.y};
    return std::min({SquareBetween(a, b, low, highLow), SquareBetween(a, b, highLow, high),
                     SquareBetween(a, b, high, lowHigh), SquareBetween(a, b, lowHigh, low)});
}

} // namespace

double CopperRadiusNm(const SearchCopper& piece) noexcept
{
    return static_cast<double>(piece.widthNm.GetValue()) / 2.0;
}

model::Box CopperBox(const SearchCopper& piece) noexcept
{
    const std::int64_t reach = (piece.widthNm.GetValue() + 1) / 2;
    const Vec a = ToVec(piece.a);
    const Vec b = ToVec(piece.b);
    return {{core::Nm(std::min(a.x, b.x) - reach), core::Nm(std::min(a.y, b.y) - reach)},
            {core::Nm(std::max(a.x, b.x) + reach), core::Nm(std::max(a.y, b.y) + reach)}};
}

bool CopperOverlaps(const SearchCopper& one, const SearchCopper& other) noexcept
{
    const double reach = CopperRadiusNm(one) + CopperRadiusNm(other);
    return SquareBetween(ToVec(one.a), ToVec(one.b), ToVec(other.a), ToVec(other.b)) < reach * reach;
}

bool CopperOverlapsBox(const SearchCopper& piece, const model::Box& box) noexcept
{
    const double reach = CopperRadiusNm(piece);
    return SquareToBox(ToVec(piece.a), ToVec(piece.b), box) < reach * reach;
}

bool CopperHolds(const SearchCopper& piece, const model::Point& point) noexcept
{
    const double reach = CopperRadiusNm(piece);
    return SquareToPiece(ToVec(point), ToVec(piece.a), ToVec(piece.b)) <= reach * reach;
}

double BetweenCentreLinesNm(const SearchCopper& one, const SearchCopper& other) noexcept
{
    return std::sqrt(SquareBetween(ToVec(one.a), ToVec(one.b), ToVec(other.a), ToVec(other.b)));
}

model::Point SpotBetween(const SearchCopper& one, const SearchCopper& other) noexcept
{
    const Vec a = ToVec(one.a);
    const Vec b = ToVec(one.b);
    const Vec c = ToVec(other.a);
    const Vec d = ToVec(other.b);
    // Each end with the point of the other line nearest to it: the nearest pair of two line pieces that
    // don't cross is always one of these four.
    struct Pair
    {
        Spot from;
        Spot to;
    };
    const auto toSpot = [](const Vec v) { return Spot{static_cast<double>(v.x), static_cast<double>(v.y)}; };
    const std::array<Pair, 4> pairs = {
        Pair{toSpot(a), NearestOnPiece(a, c, d)}, Pair{toSpot(b), NearestOnPiece(b, c, d)},
        Pair{toSpot(c), NearestOnPiece(c, a, b)}, Pair{toSpot(d), NearestOnPiece(d, a, b)}};
    const auto square = [](const Pair& pair) {
        return ((pair.from.x - pair.to.x) * (pair.from.x - pair.to.x)) +
               ((pair.from.y - pair.to.y) * (pair.from.y - pair.to.y));
    };
    Pair nearest = pairs[0];
    for (const Pair& pair : pairs) {
        if (square(pair) < square(nearest)) {
            nearest = pair;
        }
    }
    Spot spot{(nearest.from.x + nearest.to.x) / 2.0, (nearest.from.y + nearest.to.y) / 2.0};
    // Two lines that cross with no end on the other: the crossing point (the lines aren't parallel then).
    const std::int64_t across = ((b.x - a.x) * (d.y - c.y)) - ((b.y - a.y) * (d.x - c.x));
    if (square(nearest) > 0.0 && across != 0 && Meet(a, b, c, d)) {
        // a + along x (b - a) lies on c-d: along = ((c - a) x (d - c)) / ((b - a) x (d - c)).
        const double along = static_cast<double>(Cross(a, c, d)) / static_cast<double>(across);
        spot = {static_cast<double>(a.x) + (along * static_cast<double>(b.x - a.x)),
                static_cast<double>(a.y) + (along * static_cast<double>(b.y - a.y))};
    }
    return {core::Nm(std::llround(spot.x)), core::Nm(std::llround(spot.y))};
}

double DistanceToCopperNm(const SearchCopper& piece, const model::Point& point) noexcept
{
    const double toLine = std::sqrt(SquareToPiece(ToVec(point), ToVec(piece.a), ToVec(piece.b)));
    return std::max(0.0, toLine - CopperRadiusNm(piece));
}

double DistanceToBoxNm(const model::Box& box, const model::Point& point) noexcept
{
    const Vec at = ToVec(point);
    const auto x = static_cast<double>(
        std::max({box.min.x.GetValue() - at.x, at.x - box.max.x.GetValue(), std::int64_t{0}}));
    const auto y = static_cast<double>(
        std::max({box.min.y.GetValue() - at.y, at.y - box.max.y.GetValue(), std::int64_t{0}}));
    return std::hypot(x, y);
}

bool BoxHolds(const model::Box& box, const model::Point& point) noexcept
{
    return box.min.x <= point.x && point.x <= box.max.x && box.min.y <= point.y && point.y <= box.max.y;
}

bool BoxesMeet(const model::Box& one, const model::Box& other) noexcept
{
    return one.min.x <= other.max.x && other.min.x <= one.max.x && one.min.y <= other.max.y &&
           other.min.y <= one.max.y;
}

} // namespace perfboard::solvers
