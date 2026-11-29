// CopperReader (M5-T15, B46): the board's copper (model/Copper.hpp) read from a loaded board. Its check
// against KiCad is CheckCopper (CopperChecks.hpp).
//
// ReadCopper reads, through model::CopperBuilder:
// - the stackup in use (CopperItems.hpp's FindStackupInUse): the board's own, its copper layers with their
//   thickness and the dielectrics between them; KiCad's default for its copper layers, marked assumed with
//   the reason, when the board has none or its stackup doesn't list its copper layers (an empty stackup
//   section in the file never stops the engine);
// - every track segment, arc (with KiCad's centre and KiCad's polyline at the board's max error) and via (the
//   largest of its layers' diameters);
// - every copper zone, the board's and the footprints' (teardrops too; rule areas are not copper), with its
//   fill on each of its copper layers as KiCad holds it now, fractured as KiCad stores it (a zone saved
//   unfilled has none until a refill). A zone whose ID an earlier zone has (two zones of footprints can share
//   one: KiCad's loader repairs only the board's own) is kept, renamed "<ID>#2" (ForEachCopperZone).
// Nets by name, as the model's indices (the model from BuildModel of this board). Reads only; use it on the
// board's thread.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/model/Board.hpp"
#include "perfboard/model/Copper.hpp"

#include <cstdint>
#include <string>
#include <vector>

class BOARD;

namespace perfboard::kicad {

// `model` built from this board (BuildModel): its net names. `areFillsStale`: the caller knows a part moved
// since the last fill (model::Copper::AreFillsStale). Throws core::EngineException k_Internal for a copper
// item on a net the model hasn't.
[[nodiscard]] model::Copper ReadCopper(const BOARD& board, const model::Board& model,
                                       bool areFillsStale = false);

} // namespace perfboard::kicad
