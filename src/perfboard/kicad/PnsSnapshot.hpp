// PnsSnapshot (internal; M7-T12c, the drawing's copy, kept from Loom 1.0's PnsRipUp when its passes went in
// M7b-T8): a copy of everything drawn in the push-and-shove router's (PNS's) copy of the board, and putting
// such a copy back. DetailRouter::Save and Restore use them (the fallback puts back a try it doesn't keep).
//
// "Drawn" means a track, arc or via Loom drew or loaded: not a board item's copy (the board's locked copper)
// and not a virtual item. Every list here is in the order PNS made the items (ITEM_SERIAL, patch 0009), so
// taking out and putting back happen in the same order in every run.
//
// "Put back exactly" means the same items, joints and order of serials. PNS's search index (where it looks
// items up by place) is built again in the order they are put back, which may differ from the first time.
// Nothing seen so far shows that this changes a later route. B333, the rare second route, was KiCad's
// clearance cache (patch 0010).
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <memory>
#include <pns_item.h>
#include <pns_node.h>
#include <vector>

class BOARD;

namespace perfboard::kicad {

// A copy of every drawn item of the board's nets in `world`.
[[nodiscard]] std::vector<std::unique_ptr<PNS::ITEM>> CopyDrawn(PNS::NODE& world, const BOARD& board);

// Takes every drawn item of the board's nets out of `world` and puts `saved` in, in its order.
void PutBackDrawn(PNS::NODE& world, const BOARD& board, std::vector<std::unique_ptr<PNS::ITEM>> saved);

} // namespace perfboard::kicad
