// Pours (L1-V2; the M7c plan's "T6a's rule and design", design point 1; BACKLOG B293): the board's copper
// pours as Loom's plan needs them for the power and ground joins (solvers/PourJoins.hpp), with no KiCad.
// kicad::ReadPours reads them once per route.
//
// - One Pour per zone and copper layer: its net, the layer, the zone's outline there as KiCad's filler starts
//   from it (the smoothed outline: arcs and rounded corners already cut into straight lines), its fill
//   priority, its own clearance and its smallest width.
// - Which zones: the board's own pours (a net, a copper layer, not a rule area, not a teardrop), less those
//   set to "pads not connected". A footprint's own zones are left out.
// - The outline, not the fill: a route that clears the board's tracks makes the fill in the file wrong, so
//   the plan works from where the pour may reach. The fills themselves are in model::Copper (M5-T15), read
//   apart, which a later task can take them from (BACKLOG B644).
// - By net: the smallest track width KiCad's rules allow it (its DRC's track width rule, on any of its
//   layers), for the stub's width.
//
// Cold data beside the routing facts, as model::RoutingFacts is: the placement search never reads it.

#pragma once

#include "perfboard/core/Units.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/model/Geometry.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace perfboard::model {

struct Pour
{
    NetIndex net;
    std::size_t layer = 0; // an index into the routing facts' copper layers
    // The outline's closed rings (each polygon's outside, then its holes). Inside means: inside by the
    // even-odd rule over all of them (a point in a hole is inside two rings, so outside the pour).
    std::vector<std::vector<Point>> rings;
    std::int32_t priority = 0; // KiCad's fill priority: a higher one is filled first
    core::Nm clearanceNm;      // the zone's own clearance on that layer (ZONE::GetOwnClearance)
    core::Nm minWidthNm;       // the fill's smallest width (ZONE::GetMinThickness)

    bool operator==(const Pour&) const = default;
};

struct PourFacts
{
    std::vector<Pour> pours; // the board's zone order, then each zone's layers by the facts' layer order
    // By net index: the smallest track width KiCad's DRC allows the net (the largest of the rule's minimums
    // over the copper layers; at least the board's minimum). 0: the board names no minimum.
    std::vector<core::Nm> netMinTrackWidthNm;

    bool operator==(const PourFacts&) const = default;

    // Whether the net has a pour on any layer.
    [[nodiscard]] bool HasPour(NetIndex net) const noexcept;
};

// Checks pour facts read for a board with `layerCount` copper layers and `netCount` nets: each pour's net and
// layer in range, at least one ring, each ring with 3 points or more, no width or clearance below 0, one
// track width for every net. A broken rule is a bug in the reader (kicad::ReadPours): PB_ASSERT_ALWAYS stops
// the program.
void CheckPourFacts(const PourFacts& facts, std::size_t layerCount, std::size_t netCount);

} // namespace perfboard::model
