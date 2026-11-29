// Waypoints (M7-T11): what Loom's drawing step takes from the global plan (GlobalRouter.hpp): the order to
// draw the connections in, and each path as a few points to pass and the places to change layer. No KiCad.
//
// - Order: the connections whose plan stayed most crowded first (the most history on their path), then the
//   shortest path (fewest steps); ties to the lower index. A connection with no path comes last (those marked
//   first, below, before the others), in index order. M7-T12's tuning round: with its other settings, the
//   longest first (T11's) left 13 of the 800 connections on multichannel's four placements, the shortest
//   first 6. M7-T12f: before all those, the connections the caller marks first (Loom: a tight pad at either
//   end, PadAccess.hpp).
// - Waypoints: a path's steps on one layer are a run; where the layer changes, a via. Each run keeps a
//   waypoint only where the path bends away from the straight line by more than a cell (from the last
//   waypoint, each cell centre on the way must lie within a cell of the line to the next one), so the
//   drawing finds its own way inside the planned corridor. Every via is a waypoint. The first run starts at
//   the first pad's place, the last ends at the second pad's (neither is a waypoint).

#pragma once

#include "perfboard/model/Geometry.hpp"
#include "perfboard/solvers/GlobalRouter.hpp"
#include "perfboard/solvers/RouteGrid.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace perfboard::solvers {

// The route reaches `at` on the layer it is on, and goes on from there on `layer` (an index into the routing
// facts' copper layers): another layer means a via at `at`.
struct Waypoint
{
    model::Point at;
    std::uint32_t layer = 0;

    bool operator==(const Waypoint&) const = default;
};

// A planned path as the drawing follows it: the layer it starts on, then its waypoints in order.
struct DrawPath
{
    std::uint32_t startLayer = 0;
    std::vector<Waypoint> waypoints;

    bool operator==(const DrawPath&) const = default;
};

// The connections' indices in the order to draw them (the file's header says which). M7-T12f: the connections
// marked in `isFirst` (by connection; empty: none) come first, those with a tight pad at either end.
[[nodiscard]] std::vector<std::uint32_t> DrawOrder(const GlobalPlan& plan,
                                                   std::span<const std::uint8_t> isFirst = {});

// `path` (not empty, on `grid`) of net `net` from `from` (its first pad's place) to `to` (its second pad's).
// M7-T12e: each via at its cell's via site for the net's via size (the plan changes layer only where one is).
[[nodiscard]] DrawPath ToDrawPath(const RouteGrid& grid, const GlobalPath& path, model::NetIndex net,
                                  model::Point from, model::Point to);

} // namespace perfboard::solvers
