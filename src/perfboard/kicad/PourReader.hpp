// PourReader (L1-V2; the M7c plan's "T6a's rule and design", design point 1; BACKLOG B293): the board's
// copper pours as Loom's plan needs them (model/Pours.hpp), read once per route.
//
// - Which zones: the board's own (board.Zones(), in KiCad's order) with a net, on a copper layer, not a rule
//   area, not a teardrop, and not set to "pads not connected". A footprint's own zones are left out.
// - Per zone and copper layer (the routing facts' layers, in their order): the outline KiCad's filler starts
//   from there (ZONE::BuildSmoothedPoly, with no board outline: its rounded corners and arcs already cut into
//   lines), every polygon's outside and holes as rings; the fill priority; the zone's own clearance on that
//   layer (ZONE::GetOwnClearance, at least 0); its smallest width (ZONE::GetMinThickness).
// - By net: the smallest track width KiCad's DRC allows it (its TRACK_WIDTH_CONSTRAINT's minimum, asked of a
//   track of that net on each copper layer, as KiCad's router asks its rules with a dummy track; the largest
//   over the layers; at least the board's own minimum). That one dummy track is made while KiCad draws nil
//   IDs (KIID_NIL_SET_RESET), so reading the pours draws no item ID from KiCad's seeded generator.
// - A zone's smallest width below 0 (a broken file) is read as 0.
//
// The board is not changed. Use it on the board's thread. The result passes model::CheckPourFacts.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/kicad/TrackData.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/model/Pours.hpp"
#include "perfboard/model/Routing.hpp"

#include <cstdint>
#include <span>
#include <vector>

class BOARD;

namespace perfboard::kicad {

// `model` built from this board (its nets), `facts` read from it (its copper layers). Needs the board's DRC
// engine (BoardLoader makes it).
[[nodiscard]] model::PourFacts ReadPours(BOARD& board, const model::Board& model,
                                         const model::RoutingFacts& facts);

// L1-V2 (the M7c design's point 6, the trial after the drawing): for each of `vias` (through vias as an
// import took them in: by net name and centre), 1 if KiCad's connectivity, on the board as it is now (after
// an import that refilled the pours), gives the via a fill island of a zone of its net as a direct neighbour
// (solid, or by thermal spokes), and that island reaches some other item than the asked vias (so the island
// joins the net, not only our via); else 0. A via not found on the board counts as not joined. Reads only.
[[nodiscard]] std::vector<std::uint8_t> FindPourJoinedVias(BOARD& board, std::span<const TrackData> vias);

} // namespace perfboard::kicad
