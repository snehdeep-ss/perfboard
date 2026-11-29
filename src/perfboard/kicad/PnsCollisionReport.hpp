// PnsCollisionReport (internal; M7b-T2 for Loom 1.0's trace, M7b-T7 the cross-check's): what a piece of
// copper collides with in the push-and-shove router's (PNS's) copy (DetailRouter.hpp's PieceHit): a pad by
// its "refdes.number", a hole, a track or via by its net, text, drawn copper, the edge or a keepout, with the
// clearance PNS asked and by how many nm the piece came too close. Only the cross-check calls it
// (LoomCrossCheck.hpp): it reads, and changes nothing.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/kicad/DetailRouter.hpp"

#include <pns_item.h>
#include <pns_node.h>
#include <vector>

namespace perfboard::kicad {

// M7b-T7: every item `piece` collides with in `world` (it may be in `world` itself: it never collides with
// itself), by KiCad's router's own collision query (other nets' copper, holes (also its own net's, hole to
// hole), the outline, keepouts), and for a via also the query of every pad, which gives a pad of the via's
// own net no clearance (-1), so only other nets' pads count. In the order PNS made those items.
[[nodiscard]] std::vector<PieceHit> HitsOf(PNS::NODE& world, const PNS::ITEM& piece);

} // namespace perfboard::kicad
