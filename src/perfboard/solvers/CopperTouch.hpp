// CopperTouch (M7b-T6): the small geometry RouteCopper's "joined" and "loose" need, with no KiCad. A track is
// a line from `a` to `b` grown by half its width; a via is a disc. All in board nanometres; distances are
// worked out in doubles (RouteCopper.hpp says why that is the same every time).

#pragma once

#include "perfboard/model/Geometry.hpp"
#include "perfboard/solvers/PathSearch.hpp"

namespace perfboard::solvers {

// Half of a piece's width (a via's radius), in nm.
[[nodiscard]] double CopperRadiusNm(const SearchCopper& piece) noexcept;

// The box round a piece's copper (rounded outward to whole nm).
[[nodiscard]] model::Box CopperBox(const SearchCopper& piece) noexcept;

// Whether the copper of two pieces overlaps (more than touching at an edge). The caller checks the layers.
[[nodiscard]] bool CopperOverlaps(const SearchCopper& one, const SearchCopper& other) noexcept;

// Whether a piece's copper overlaps `box` (more than touching at an edge).
[[nodiscard]] bool CopperOverlapsBox(const SearchCopper& piece, const model::Box& box) noexcept;

// Whether `point` lies in a piece's copper (its edge counts).
[[nodiscard]] bool CopperHolds(const SearchCopper& piece, const model::Point& point) noexcept;

// The distance between two pieces' centre lines (0 if they cross), in nm.
[[nodiscard]] double BetweenCentreLinesNm(const SearchCopper& one, const SearchCopper& other) noexcept;

// The point halfway between two pieces' centre lines where they are nearest (where they cross: the crossing
// point), rounded to whole nm. Of several places as near, the first by this order: an end of `one`, then an
// end of `other`.
[[nodiscard]] model::Point SpotBetween(const SearchCopper& one, const SearchCopper& other) noexcept;

// The distance from `point` to a piece's copper (0 inside it), in nm.
[[nodiscard]] double DistanceToCopperNm(const SearchCopper& piece, const model::Point& point) noexcept;

// The distance from `point` to `box` (0 inside it), in nm.
[[nodiscard]] double DistanceToBoxNm(const model::Box& box, const model::Point& point) noexcept;

// Whether `point` lies in `box` (its edge counts).
[[nodiscard]] bool BoxHolds(const model::Box& box, const model::Point& point) noexcept;

// Whether two boxes share a point (edges count).
[[nodiscard]] bool BoxesMeet(const model::Box& one, const model::Box& other) noexcept;

} // namespace perfboard::solvers
