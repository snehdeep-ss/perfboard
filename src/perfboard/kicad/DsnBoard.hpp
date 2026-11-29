// DsnBoard (D1-T14): the DSN edits that need the board itself, not only the DSN's text (ADR-0016 point 3,
// BACKLOG B105). The board's minimums as DsnText::RaiseToMinimums takes them; its copper edge clearance, by
// writing the DSN's boundary again from the board's outline; the copper drawn inside its footprints and on
// the board itself, as keepouts; and its plane layers closed to tracks. Freerouting can't be told these rules
// otherwise. Each appends what it changed to `edits`.
//
// Internal: links KiCad (its board, design settings and polygons), so only this library's own .cpp files may
// include it.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/kicad/DsnText.hpp"

#include <string>
#include <vector>

class BOARD; // KiCad's class, under KiCad's name

namespace perfboard::kicad::dsn {

// Board Setup's minimums, the default net class's clearance and the hole clearance, in micrometres.
[[nodiscard]] Minimums ReadMinimums(BOARD& board);

// Freerouting keeps copper its clearance away from the DSN's boundary and keepouts, but knows no edge
// clearance: the boundary is written again from the board's outline shrunk by the edge clearance less the
// default clearance, and the board's cut-outs (KiCad's keepouts on "signal") come back grown by it. Left as
// it is when the board sets no edge clearance beyond the default clearance, or has no closed outline.
[[nodiscard]] std::string WithEdgeClearance(std::string text, BOARD& board, std::vector<std::string>& edits);

// Copper drawn as shapes, inside a footprint (not a pad: One-Air-Max's fuse F2 has a copper line with no net)
// or on the board itself (its copper rectangles on the USB shield's net): KiCad's export leaves them out, so
// Freerouting would route across them. Each becomes a keepout on its copper layers, grown by the largest net
// class clearance; a net tie's copper is left alone (it joins its pads' nets on purpose). Freerouting keeps
// its own clearance from a keepout too, so this is more room than needed: safe for every net class whatever
// the shape's net, at the price of a little space around small shapes (the edge, all round the board, is
// shrunk only by what is missing). Known limits (BACKLOG B160, B161): an unfilled shape keeps out its whole
// inside, and a shape on a net walls off that net's own pads and tracks as well.
[[nodiscard]] std::string WithDrawnCopper(std::string text, BOARD& board, std::vector<std::string>& edits);

// The layers the board types "power" in KiCad stay closed to tracks (D1-T14, the user's answer to B106):
// Freerouting routes on them even though KiCad's export says "power" (One-Air-Max: 126 wires on its PWR and
// GND layers), so each is switched off for its autorouter (the DSN's autoroute_settings: a layer_rule with
// active off). Vias still pass through, and the refill after the route puts the planes back.
[[nodiscard]] std::string WithPowerLayersClosed(std::string text, BOARD& board,
                                                std::vector<std::string>& edits);

} // namespace perfboard::kicad::dsn
