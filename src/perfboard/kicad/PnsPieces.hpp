// PnsPieces (internal, M7b-T8; moved out of LoomCrossCheck.cpp): a plain track, arc or via (TrackData) as an
// item of KiCad's push-and-shove router (PNS), and putting it into PNS's copy of the board. Shared by the
// cross-check (LoomCrossCheck.hpp) and by DetailRouter::LoadCopper (Loom's fallback).
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/kicad/PnsHeadless.hpp"
#include "perfboard/kicad/TrackData.hpp"

#include <memory>
#include <pns_item.h>
#include <pns_node.h>
#include <string_view>

class BOARD;

namespace perfboard::kicad {

// `track` as an item of KiCad's router, not yet in a copy. core::EngineException k_InvalidArgument, starting
// with `who`, for a net or a layer `board` hasn't, or a track (or arc) whose ends meet: KiCad's router
// refuses such a track (NODE::Add frees it), and no route has one.
[[nodiscard]] std::unique_ptr<PNS::ITEM> PieceItemOf(BOARD& board, ScreenFreeIface& iface,
                                                     const TrackData& track, std::string_view who);

// Puts `item` (PieceItemOf's) into `world` and says where it is. A track goes in even if the same one is
// there already: every piece counts.
PNS::ITEM* AddPiece(PNS::NODE& world, std::unique_ptr<PNS::ITEM> item);

} // namespace perfboard::kicad
