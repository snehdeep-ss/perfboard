// PnsTrackData (internal; M7b-T8, moved out of DetailRouter.cpp): the copper drawn in KiCad's push-and-shove
// router's (PNS's) copy of the board, read back as plain tracks (TrackData). DetailRouter::CollectTracks
// uses it.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/kicad/PnsHeadless.hpp"
#include "perfboard/kicad/TrackData.hpp"

#include <pns_node.h>
#include <vector>

class BOARD;

namespace perfboard::kicad {

// Every track, arc and via of a net in `world` that was drawn or loaded there (not a board item's copy, not a
// virtual item), as plain data with its net's name, sorted by every field (the same in every process).
[[nodiscard]] std::vector<TrackData> DrawnTracksIn(PNS::NODE& world, BOARD& board,
                                                   const ScreenFreeIface& iface);

} // namespace perfboard::kicad
