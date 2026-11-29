// RoutingWallsReader (M7b-T7): the walls (model/RoutingWalls.hpp) read from KiCad's push-and-shove router's
// (PNS's) own copy of a board.
//
// How: a copy is made the way DetailRouter makes its own (PNS_KICAD_IFACE_BASE::SyncWorld, on our screen-free
// interface), into a branch of an empty copy, so every item it made can be listed (NODE::GetUpdatedItems, in
// the order PNS made them: KiCad patch 0009). Each solid and each pad's hole becomes one wall, with the very
// shape PNS checks against; tracks, arcs and vias are left out (they are the copper store's), and so are the
// vias' holes (counted). A pad's copper is on the layers its solid covers where PNS finds it flashed.
//
// Read when Loom routes, from the board as it is then. The board is not changed; use it on the board's
// thread. Errors: core::EngineException k_Internal if KiCad fails to copy the board.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/model/Board.hpp"
#include "perfboard/model/Routing.hpp"
#include "perfboard/model/RoutingWalls.hpp"

#include <cstdint>

class BOARD;

namespace perfboard::kicad {

// What the copy held beside the walls, for the check that the walls are all of it (an integration test).
struct WallsReadCounts
{
    std::int64_t solids = 0;   // PNS's solids (pads, shapes, text, keepout triangles, ...)
    std::int64_t padHoles = 0; // PNS's holes of pads
    std::int64_t viaHoles = 0; // PNS's holes of vias (not walls)
};

// `model` built from this board (BuildModel) and `facts` read for it (ReadRouting): their pads, nets and
// copper layers. The result passes model::CheckRoutingWalls. `counts`, if not null, gets what the copy held.
[[nodiscard]] model::RoutingWalls ReadRoutingWalls(BOARD& board, const model::Board& model,
                                                   const model::RoutingFacts& facts,
                                                   WallsReadCounts* counts = nullptr);

} // namespace perfboard::kicad
