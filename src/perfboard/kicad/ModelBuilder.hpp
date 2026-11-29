// ModelBuilder: builds our board model (perfboard::model, ADR-0014) from a loaded KiCad board (M4-T5).
//
// Reads every footprint (ID, refdes, value, library ID, KiCad's exact transform, side, lock, whether it draws
// on Edge.Cuts), its pads (lib-frame position, net, copper box, schematic pin name and type), the courtyard
// on its own side (or, with none, its body lines on its fab layer: D1-T5), which nets have a copper zone, and
// the board outline (KiCad's own polygons: outer rings and holes, arcs as short lines), and gives them to
// model::BoardBuilder in a fixed order, the same in every process (S-12): parts by ID, each part's pads by
// pad number in natural order (2 before 10) then by ID, nets by name. Courtyards and pad copper come from
// KiCad in board axes and are put into the part's own frame (exact at multiples of 90°; slightly larger at
// odd angles).
//
// It also counts the pads where the model's pad math (model::ApplyExact) differs from KiCad's own
// PAD::GetPosition(): 0 on every board, or the model is wrong (M4 exit check 2); and the pads whose net
// differs from KiCad's (BACKLOG B65).
//
// RefreshParts re-reads some parts into a model BuildModel made from the same board: after a commit, only the
// parts it touched (M4-T6). KiCad stays the truth; the model's own pose math is only for the search.
//
// They change nothing on the board, but take it non-const: KiCad's GetBoardPolygonOutlines (used for the
// outline) is not a const method. Use them on the thread that loaded the board.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/model/Board.hpp"

#include <cstdint>
#include <span>
#include <string>

class BOARD;

namespace perfboard::kicad {

struct ModelBuildResult
{
    model::Board model;
    std::int64_t padMismatches = 0;       // pads where the model's position differs from KiCad's (must be 0)
    std::int64_t courtyardMismatches = 0; // parts whose courtyard box disagrees with KiCad's (must be 0)
    std::int64_t netMismatches = 0;       // pads whose net (by name) differs from KiCad's (must be 0)
    double buildMs = 0.0;                 // reading KiCad and building the model (steady clock)
};

// Throws SharedPartIdsError (OpenFacts.hpp, k_Conflict) when two parts share an ID (L1-F3, B612): the model
// keeps parts by their ID, and no ID is changed to make them their own.
[[nodiscard]] ModelBuildResult BuildModel(BOARD& board);

// Re-reads the footprints with these IDs into `model` (made by BuildModel from this board): pose, side, lock,
// courtyard, the pads' lib-frame positions and, for a part with no courtyard, its fab body and its pads'
// copper (a flip mirrors them); not the cold data a placement commit can't change (value, library ID, pins).
// If one of them draws on Edge.Cuts, the board outline too: KiCad rebuilt it in the commit (BACKLOG B100). A
// placement commit adds, removes and re-nets no pad, and this checks it. Throws core::EngineException:
// k_NotFound (an ID the model or the board doesn't have), k_Internal (a part's pad count or a pad's net
// changed: the model can't follow). The parts before the one that threw are already refreshed, the outline
// not.
void RefreshParts(BOARD& board, model::Board& model, std::span<const std::string> footprintIds);

} // namespace perfboard::kicad
