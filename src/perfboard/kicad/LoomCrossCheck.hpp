// LoomCrossCheck (M7b-T7, the M7b plan's rule for T6 to T10, point 8): every piece of a finished Loom route
// given to KiCad's push-and-shove router's (PNS's) own collision check, and each difference counted with the
// piece and what it hit. For tests, count sheets and check runs (`perfboard-engine run --loom-cross-check`),
// off by default: from Loom 2.0 on nothing but this and the DRC checks Loom's own copper against KiCad.
//
// How: a fresh copy of the board in PNS (SyncWorld; for a route that cleared the board, its unlocked tracks
// held off as DetailRouter holds them), the route's tracks, arcs and vias loaded into it, then each piece
// checked against everything but itself and its own net's copper by PnsCollisionReport's HitsOf (the check
// Loom 1.0 gave a path it wrote: other nets' copper, holes (hole to hole, its own net's too), the outline,
// keepouts; a via also against every pad of another net: KiCad's router lets a via stand in its own net's
// pad). So a collision between two pieces of the route is reported twice, once from each side. The same via
// twice on one spot is no difference (one net's two holes that coincide: KiCad's check doesn't count them).
//
// KiCad's router is one per process: no DetailRouter may live meanwhile (core::EngineException k_Conflict).
// The board is not changed; use it on the board's thread. Errors: core::EngineException (k_InvalidArgument
// for a piece on a net or layer the board hasn't, or a track whose ends meet; k_Internal if KiCad fails).
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/kicad/DetailRouter.hpp"
#include "perfboard/kicad/ExistingTracks.hpp"
#include "perfboard/kicad/TrackData.hpp"

#include <cstdint>
#include <string>
#include <vector>

class BOARD;

namespace perfboard::kicad {

// One piece KiCad's check refused, and everything it hit (in the order PNS made those items).
struct CrossCheckDifference
{
    TrackData piece;
    std::vector<PieceHit> hits; // NOLINT(readability-redundant-member-init): see DrawConnection

    bool operator==(const CrossCheckDifference&) const = default;
};

struct CrossCheck
{
    std::int64_t pieces = 0; // checked
    // Set by the caller when the check itself failed (the session reports it in the route's line, and the
    // route stands): then nothing else here counts.
    std::string error;
    std::vector<CrossCheckDifference> differences; // NOLINT(readability-redundant-member-init): as above

    bool operator==(const CrossCheck&) const = default;
};

// `tracks` (a route's, as Loom hands them to ImportTracks) loaded together into a fresh copy of `board`, each
// checked against the rest and the board. `existing` is the route's (M7b-T11): with k_Keep the copy holds
// the board's own copper too, as the route kept it; with k_Clear its locked copper only.
[[nodiscard]] CrossCheck CrossCheckRoute(BOARD& board, const std::vector<TrackData>& tracks,
                                         ExistingTracks existing);

// Each of `pieces` checked alone against a fresh copy of `board` (nothing else loaded): for pieces from
// different tries, such as the ones Loom's trace kept.
[[nodiscard]] CrossCheck CrossCheckEachAlone(BOARD& board, const std::vector<TrackData>& pieces);

} // namespace perfboard::kicad
