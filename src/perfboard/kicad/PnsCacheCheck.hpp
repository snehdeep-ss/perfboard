// PnsCacheCheck (internal, M7-T12s): checks, each time a DetailRouter is made, that KiCad's push-and-shove
// router never gives a new item the clearance it worked out for an item that was freed (KiCad patch 0010,
// BACKLOG B333).
//
// Why: the router's rule resolver keeps the clearance between two items that have an owner. Before the patch
// it found them by memory address, and a line's own via (owned by its line) was never cleared from it. A
// track made later at the same address then read the dead via's answer, and Loom's route changed now and
// then. Loom's "the same route every time" rests on the patch, so a KiCad upgrade that loses it must fail
// loudly, not quietly.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <pns_node.h>

class BOARD;

namespace perfboard::kicad {

// A track of the board's first net is made and freed, and a track of its second net made in the very same
// memory; all of them owned by `world` (PNS's copy of `board`, with its rule resolver). The new track must
// get the clearance a track of that net gets anywhere else. Throws core::EngineException k_Internal if not
// (patch 0010 missing or broken). It checks the clearance cache only, not the hull cache the patch also
// keys by serial. It can't tell when the board has fewer than two nets, or when its rules give a track of
// another net the same answer as one of the same net (no clearance, or a physical clearance rule): then
// nothing is checked. 4 tracks and 3 clearance look-ups, not timed alone (Loom's whole step changed within
// its spread, M7-T12s). Adds nothing to `world`; the rule resolver keeps 3 dead entries, under serials no
// item gets again, until the first route starts (ROUTER::StartRouting empties its caches).
void CheckCacheForgetsFreedItems(const PNS::NODE& world, const BOARD& board);

} // namespace perfboard::kicad
