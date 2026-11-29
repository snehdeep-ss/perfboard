// ThermalJoins (M7b-T10b, the M7b plan's "T10b rule: a starved pad is repaired after the route", point 2):
// the pads that a pour of their own net joins by a thermal relief, and which of them KiCad's own DRC calls
// starved (`starved_thermal`: fewer spokes than the pour asks for). The kernel routes with Loom, takes the
// tracks in on trial (the import refills the pours), asks FindStarvedPads, undoes the trial and repairs
// (point 3).
//
// Both calls read the board and never change it (no refill, no commit). Plain data in and out; KiCad's own
// types, rules and counts inside (ThermalJoins.cpp, ThermalJoinsStarved.cpp).
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/core/Units.hpp"
#include "perfboard/model/Board.hpp"

#include <cstdint>
#include <span>
#include <string>
#include <vector>

class BOARD;

namespace perfboard::kicad {

// One pad that a pour of its own net joins by a thermal relief, on one copper layer.
//
// Which pads, as KiCad's zone filler picks them (zone_filler.cpp, knockoutThermalReliefs): a pad of a net, on
// a copper layer of a pour (a copper zone with a net, not a rule area and not a teardrop; the board's, then
// each footprint's) of the same net, where the pad isn't forced to "no zone join" on that layer and isn't
// backdrilled there, KiCad's rules say "thermal relief" for this pad, pour and layer, the pad can flash on
// the layer, and its shape touches the pour's smoothed outline there. A join KiCad's DRC can never call
// starved is left out (drc_test_provider_zone_connections.cpp: the pour asks for no spoke, or the rule's
// severity is "ignore"; and every join when the board's own setting for `starved_thermal` is "ignore"). So an
// empty list means there is nothing to check.
//
// KiCad's filler gives a pad thermal spokes to EVERY pour of its net that joins it on that layer, not to one
// of them. When two or more do, the join holds the largest of each value below, so a keep-clear ring made
// from them fits every one.
struct ThermalJoin
{
    model::PadIndex pad;    // the model's pad index (the board's pads in the model's order)
    std::int32_t layer = 0; // KiCad's layer number
    core::Nm gapNm;         // the thermal gap KiCad's filler uses (THERMAL_RELIEF_GAP_CONSTRAINT, least)
    core::Nm minWidthNm;    // the pour's smallest width (ZONE::GetMinThickness)
    core::Nm clearanceNm;   // the pour's own clearance on the layer (ZONE::GetOwnClearance: its own
                            // setting, its net class and the board's rules, asked with no other item);
                            // the filler asks it again per item of another net, with that item's rules
    std::int32_t spokesAsked = 0; // the smallest number of spokes KiCad's DRC asks for (MIN_RESOLVED_SPOKES;
                                  // a custom pad with its own spoke lines: their number)

    bool operator==(const ThermalJoin&) const = default;
};

// Every such pad and layer of `board`, in a fixed order: the model's pad order, then the layers ascending;
// each pad and layer once. `model` is the model built from this board (its pad count must match). Needs the
// board's DRC engine (BoardLoader makes it). Reads the pours' outlines, not their fills, so it may be called
// before or after a refill and gives the same list.
[[nodiscard]] std::vector<ThermalJoin> ReadThermalJoins(BOARD& board, const model::Board& model);

// One join whose pad is starved on the board as it is now, as KiCad's DRC reports it.
struct StarvedPad
{
    model::PadIndex pad;
    std::int32_t layer = 0;          // KiCad's layer number
    std::string padId;               // the pad's KiCad ID (UUID text), as a DRC finding names it
    std::string pourId;              // the pour whose check found it (the first, in KiCad's zone order)
    std::int32_t spokesAsked = 0;    // what that pour asks for
    std::int32_t spokesFound = 0;    // the spokes KiCad counts: not those joined only to a bit of pour that
                                     // joins nothing else; tracks of the pad's net out into the pour count
    std::int32_t spokesOnIsland = 0; // spokes that join only such a bit of pour (KiCad's "isolated island")

    // The spokes are there, but only to such a bit of pour (KiCad's message: "spokes connected to isolated
    // island").
    [[nodiscard]] bool IsOnIsland() const noexcept { return spokesOnIsland > 0; }

    bool operator==(const StarvedPad&) const = default;
};

// Among `joins` (from ReadThermalJoins on this board, before or after the trial import), the pads KiCad's DRC
// would report as `starved_thermal`, in `joins`' order: each pad and layer at most once, even when two pours
// would each report it. KiCad's own count, step for step as drc_test_provider_zone_connections.cpp makes it,
// with its rule for a bit of pour that joins only one item (the "isolated islands" the DRC's cache works out,
// drc_cache_generator.cpp).
//
// The board's pours must be filled and its connectivity built, as after a load or an import (this call does
// NOT refill). It recomputes KiCad's connectivity clusters, as KiCad's DRC does before this check; the
// board's items, fills and fingerprint are untouched.
[[nodiscard]] std::vector<StarvedPad> FindStarvedPads(BOARD& board, const model::Board& model,
                                                      std::span<const ThermalJoin> joins);

} // namespace perfboard::kicad
