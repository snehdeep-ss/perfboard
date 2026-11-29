// WallDistance (internal, M7b-T7): exact distances between a straight line (a point when its ends meet) and a
// wall's core shape, in whole numbers with no rounding: what WallShapes.hpp's checks stand on.
//
// A distance is kept as its square, a fraction (num / den) of whole numbers: the square of a point's distance
// to a line's middle is cross² / |d|² (cross the cross product of the line's direction d and the point's
// offset), which can need up to 130 bits for KiCad's 32-bit coordinates, so the fraction's top is a 256-bit
// number. Two questions are asked of it, both exactly: whether twice the distance is below a whole number K
// (4 num < K² den), and twice the distance rounded down.
//
// The core shapes: a point, a line, a box and a polygon's inside (with its ring). A wall's width is added by
// the caller (WallShapes.cpp): a circle is a point with a width, an oval a line with a width.
//
// Coordinates must be whole nanometres within KiCad's 32-bit range (|x|, |y| < 2^31).

#pragma once

#include "perfboard/model/Geometry.hpp"

#include <cstdint>
#include <span>

namespace perfboard::solvers::wall_distance {

__extension__ using Uint128 = unsigned __int128;

// A 256-bit whole number, as two 128-bit halves.
struct Uint256
{
    Uint128 high = 0;
    Uint128 low = 0;
};

// A squared distance: num / den (den > 0).
struct SquaredDistance
{
    Uint256 num;
    Uint128 den = 1;
};

// Whether twice the distance is below `twiceLimitNm` (a whole number, not below 0): exact.
[[nodiscard]] bool IsTwiceBelow(const SquaredDistance& distance, std::int64_t twiceLimitNm) noexcept;

// Whether twice the distance is at most `twiceLimitNm` (a whole number, not below 0): exact.
[[nodiscard]] bool IsTwiceAtMost(const SquaredDistance& distance, std::int64_t twiceLimitNm) noexcept;

// Twice the distance, rounded down: exact.
[[nodiscard]] std::int64_t TwiceFloor(const SquaredDistance& distance) noexcept;

// The smaller of two distances: exact.
[[nodiscard]] SquaredDistance Nearer(const SquaredDistance& a, const SquaredDistance& b) noexcept;

// The distance from the line a-b (a point when a == b) to the point p.
[[nodiscard]] SquaredDistance LineToPoint(model::Point a, model::Point b, model::Point p) noexcept;

// The distance between the lines a-b and c-d (0 if they touch or cross).
[[nodiscard]] SquaredDistance LineToLine(model::Point a, model::Point b, model::Point c,
                                         model::Point d) noexcept;

// Whether p is inside the closed ring (the even-odd rule; a point on the ring may go either way: its
// distance to the ring is 0 then anyway).
[[nodiscard]] bool IsInside(std::span<const model::Point> ring, model::Point p) noexcept;

// The distance between the line a-b and the filled closed ring (0 if they touch or the line is inside).
[[nodiscard]] SquaredDistance LineToPolygon(model::Point a, model::Point b,
                                            std::span<const model::Point> ring) noexcept;

// The distance between the line a-b and the filled box.
[[nodiscard]] SquaredDistance LineToBox(model::Point a, model::Point b, const model::Box& box) noexcept;

// The distance between the line a-b and the open chain of lines through `points` (at least one point).
[[nodiscard]] SquaredDistance LineToChain(model::Point a, model::Point b,
                                          std::span<const model::Point> points) noexcept;

} // namespace perfboard::solvers::wall_distance
