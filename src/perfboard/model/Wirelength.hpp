// Wirelength (M4-T8): how long a placement's connections are, on our board model. No KiCad.
//
// - HPWL (half the perimeter of the box around a net's pads): the usual placement measure, in whole
//   nanometres, so exact and the same everywhere. Per net, in total, and the change when one part moves (only
//   the nets of that part are looked at): what the search (M6) calls in its loop. These allocate nothing.
// - Spanning tree (the shortest set of straight lines joining all of a net's pads): KiCad's ratsnest is the
//   same tree (Delaunay + Kruskal, pcbnew/ratsnest/ratsnest_data.cpp), each line's length the nearest whole
//   nanometre (RoundedHypot, libs/kimath/include/math/util.h). Ties change which lines are chosen, never the
//   total. It allocates, so it is for checks and reports, not for the score loops.
//
// Pad positions come in as a span with exactly one point per pad (in the board's pad order): the search form
// (ComputeSearchPadPositions) for scores; KiCad's exact form (Board::GetBoardPosition) only for checks
// against KiCad. They are the same except for parts off the 0.1° grid (a few µm, BACKLOG B66).

#pragma once

#include "perfboard/model/Board.hpp"

#include <span>

namespace perfboard::model {

// Every pad's board position for its part's search pose (Pose.hpp's ApplySearch). `out` holds PadCount()
// points.
void ComputeSearchPadPositions(const Board& board, std::span<Point> out) noexcept;

// HPWL of one net (0 for a net with fewer than 2 pads), and of all nets.
[[nodiscard]] core::Nm NetHpwl(const Board& board, std::span<const Point> pads, NetIndex net) noexcept;
[[nodiscard]] core::Nm TotalHpwl(const Board& board, std::span<const Point> pads) noexcept;

// How total HPWL changes if `part` goes to `pose` on the side `isBottom` (a side change flips its pads, as
// Pose.hpp's FlipLib): new minus old, from `pads` for every other pad. Looks only at the part's own nets.
[[nodiscard]] core::Nm HpwlChange(const Board& board, std::span<const Point> pads, PartIndex part,
                                  const SearchPose& pose, bool isBottom) noexcept;

// The nearest whole nanometre to the distance between two points, computed exactly with integers as KiCad's
// RoundedHypot (and its 128-bit path beyond about 3 m). KiCad keeps a ratsnest line's length in an `int`, so
// it would cap a line at 2^31 − 1 nm (about 2.1 m); this doesn't (no real board has such a line).
[[nodiscard]] core::Nm RoundedDistance(Point a, Point b) noexcept;

// The length of the shortest set of straight lines joining `points` (each line's length by RoundedDistance).
// 0 for fewer than 2 points. Allocates; O(n²).
[[nodiscard]] core::Nm SpanningTreeLength(std::span<const Point> points);

} // namespace perfboard::model
