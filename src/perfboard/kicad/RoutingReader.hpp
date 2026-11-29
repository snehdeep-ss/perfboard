// RoutingReader (M7-T7): the model's routing facts (model/Routing.hpp) read from a loaded board.
//
// - Each pad's copper box in its part's frame (PartFrame.hpp's ReadCopper, as for the model's estimated
//   courtyards) and its copper layers among the board's (a through-hole pad's "*.Cu" names all 32 at load,
//   but KiCad keeps only the board's after a flip, FlipLayerMask, so the board's are the ones that count).
// - The copper layers in stack order, by KiCad's names; a layer whose type is "power" is closed to tracks, as
//   Freerouting is told since D1-T14 (B158).
// - The board's minimums (its setup's "Constraints").
// - Each net's layer limits (M7-T8, LayerLimits.hpp): the layers its tracks may use and whether it may have
//   vias, from the board's own "disallow" rules as KiCad's DRC engine reads them; the rules that name a place
//   are only named.
// - Each net's track width, clearance and via on each copper layer, as KiCad's push-and-shove router (PNS)
//   takes them when Loom draws: PNS's own ImportSizes on a copy of the board, at the net's first pad in the
//   model's order that PNS has an item for (its place counts for a rule whose condition names one: B318),
//   with the net classes' values (PnsHeadless.hpp, as DetailRouter). A net with no such pad gets what
//   ImportSizes gives with no start item: the board's minimum clearance and the default net class's width
//   and via.
//
// Read when Loom routes, not with the model (model/Routing.hpp says why): the board's facts as it is then.
// The board is the same afterwards (the size choice is put back); use it on the board's thread.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/model/Board.hpp"
#include "perfboard/model/Routing.hpp"

class BOARD;

namespace perfboard::kicad {

// `model` built from this board (BuildModel): its nets and pads. The result passes
// model::CheckRoutingFacts. Throws core::EngineException k_Internal if KiCad fails to copy the board into
// PNS.
[[nodiscard]] model::RoutingFacts ReadRouting(BOARD& board, const model::Board& model);

// M5-T18: ReadRouting on a thread of its own (OwnKicadThread.hpp), the caller waiting: KiCad's router copy of
// the board draws item IDs, and a read that is not a route (Analyze's too-thin check) must leave the caller's
// thread's next ID as it was (B447). The same facts as ReadRouting; Loom keeps calling ReadRouting on the
// board thread.
[[nodiscard]] model::RoutingFacts ReadRoutingApart(BOARD& board, const model::Board& model);

} // namespace perfboard::kicad
