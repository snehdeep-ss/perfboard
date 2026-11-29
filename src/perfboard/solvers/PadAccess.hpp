// PadAccess (M7-T12f, the M7 plan's "M7-T12f rule"): which pads are tight, from the board model and its
// routing facts, no KiCad. A pad with a net is tight when another pad (of another net, or of none) shares a
// copper layer with it and the gap between their copper boxes is less than one track of the pad's net with
// its clearance on both sides (track width + 2 x clearance, the net's sizes on the first copper layer): no
// track of its own fits between. QFN and fine SOIC pins, USB pins and BGA balls are usually tight; a pad with
// a track's room on every side is not.
//
// Loom draws the connections with a tight pad first, and the global plan charges other nets' paths for
// stepping into a cell that holds one (GlobalRouter), so their way out is taken before passing tracks can
// seal it (docs/research/loom-vs-freerouting.md, cause 2).

#pragma once

#include "perfboard/model/Board.hpp"
#include "perfboard/model/Routing.hpp"

#include <cstdint>
#include <vector>

namespace perfboard::solvers {

// By pad (the Board's pad order): 1 if tight. `facts` must be checked for `board` (model::CheckRoutingFacts).
// Each pad is compared with the pads whose copper lies within the widest net's track and clearances of it (a
// sweep along x), so it costs about the pads times their near neighbours.
[[nodiscard]] std::vector<std::uint8_t> FindTightPads(const model::Board& board,
                                                      const model::RoutingFacts& facts);

} // namespace perfboard::solvers
