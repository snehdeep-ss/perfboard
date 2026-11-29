// DsnText: the edits the route step makes to KiCad's Specctra design file (DSN) before Freerouting reads it
// (D1-T2 found them, ADR-0016 point 4). Made on the text: KiCad keeps its DSN classes' wires private
// (specctra.h). No KiCad here; internal to the kicad library.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace perfboard::kicad::dsn {

// The board's own minimums (Board Setup > Constraints) in the DSN's unit, micrometres.
struct Minimums
{
    double widthUm = 0.0;
    double clearanceUm = 0.0;
    double viaUm = 0.0;
    double drillUm = 0.0;
    double annularUm = 0.0;
    double holeClearanceUm = 0.0;    // a hole to other copper (D1-T14, B105)
    double defaultClearanceUm = 0.0; // the default net class's clearance (what a via's copper keeps)
    double arcErrorUm = 0.0;         // how far KiCad's lines may cut inside a curve (its "max error")
};

// Raises the DSN's track widths, clearances and via sizes to the board's minimums. KiCad's export writes the
// net class values, which can be below them (multichannel: 0.2 mm tracks against 0.3 mm, vias 0.6 mm against
// 1.5 mm), so the routed copper would fail DRC. Tracks get a width whose 75 % still meets the minimum
// (Freerouting narrows a track to 75 % where the full width doesn't fit, even with neckdown off). Every
// clearance, at least the minimum, gets 2 µm more (Freerouting allows 1 µm less) plus the arc error (KiCad's
// export draws a rounded pad's corners as lines up to that far inside the real pad): D1-T16b, where a track
// ended 0.1994 mm from a pad under a 0.2 mm rule. Each via padstack gets the minimum diameter, drill and ring
// (KiCad's import reads the drill back from the padstack's name, "Via[a-b]_<diameter>:<drill>_um", so the
// name changes too; two sizes raised to the same one become one padstack). Freerouting knows no hole
// clearance, only copper to copper, so each via also gets a ring wide enough that the default clearance from
// its copper keeps the hole clearance from its hole (D1-T14, B105: One-Air-Max's minimum drill made its vias'
// drills as wide as their copper). Appends what changed to `edits`.
[[nodiscard]] std::string RaiseToMinimums(std::string dsn, const Minimums& minimums,
                                          std::vector<std::string>& edits);

// Leaves the copper zones out of the DSN's wiring (each "(wire (polygon ...) ... (type protect) ...)" with
// its line). Freerouting otherwise treats a big pour as a plane and connects to it with vias, assuming the
// pour reaches them; after our refill some don't (multichannel: 7 unconnected, 8 dangling vias). Without them
// every connection is routed with tracks, and the refill adds the pour. Appends the count to `edits`.
[[nodiscard]] std::string DropZoneCopper(std::string dsn, std::vector<std::string>& edits);

// The board's own tracks, arcs and vias in the DSN's wiring (KiCad writes each unlocked one as
// "(wire (path ...) ... (type protect))" or "(via ... (type protect))"; locked ones say "fix" and are left
// alone), D1-T14:
// - MakeWiringRoutable marks them "route", so Freerouting may move them (kicad::ExistingTracks::k_RipUp);
// - DropWiring leaves them out with their lines, so Freerouting starts from an empty board (k_Clear).
// Zone copper ("(wire (polygon ...") is DropZoneCopper's. Each appends what it changed to `edits`.
[[nodiscard]] std::string MakeWiringRoutable(std::string dsn, std::vector<std::string>& edits);
[[nodiscard]] std::string DropWiring(std::string dsn, std::vector<std::string>& edits);

// The SHA-256 of the DSN without its first line, which holds the file's own path (ADR-0016 point 9), as hex.
[[nodiscard]] std::string HashWithoutFirstLine(const std::string& dsn);

} // namespace perfboard::kicad::dsn
