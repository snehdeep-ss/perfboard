// ZoneTies (B601): copper zones that KiCad's zone fill can't put in an order.
//
// KiCad fills two zones of different nets on one layer one after the other: the zone that is not
// ZONE::HigherPriority waits for the other's fill. For two zones of the same priority it decides by their
// IDs, so two zones with the same ID (an old file: KiCad 5's "(tstamp 0)") each wait for the other, and the
// fill never ends (B601). BoardLoader gives such zones their own IDs at load; FindZoneTies is the guard for
// every refill after that (RefillZones refuses to fill a board that has a tie, so it never calls KiCad's
// fill). A tie is any such pair, overlapping or not: "neither is higher" means the same priority and the same
// ID, which a board should never have, and KiCad's own test for "these two touch" uses reaches we can't read.
//
// A plain header: no KiCad types (BOARD is only named), so tests can use it.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <cstddef>
#include <string>
#include <vector>

class BOARD;

namespace perfboard::kicad {

// Two copper zones on one layer, of different nets, neither of them higher than the other.
struct ZoneTie
{
    std::string firstId; // the zones' IDs, the first in the board's zone order
    std::string secondId;
    std::string firstNet;
    std::string secondNet;
    std::string layer; // KiCad's layer name
};

// Every tie among the board's copper zones (rule areas left out), in the board's zone order.
[[nodiscard]] std::vector<ZoneTie> FindZoneTies(const BOARD& board);

// B613: two copper pours (zones) of different nets on one layer, with the same priority, that overlap or come
// within their clearance of each other there. KiCad's fill lets the one with the larger ID go first
// (ZONE::HigherPriority), and the other keeps clear of it.
struct PourOrder
{
    std::string firstNet;  // the net of the pour filled first
    std::string secondNet; // the net of the pour that keeps clear of it
    std::string layer;     // the board's name for the layer

    bool operator==(const PourOrder&) const = default;
};

// The pours whose order the load decided (B613): pairs as above (the second pour's outline meets the first's,
// grown by the clearance KiCad's DRC gives between them, as the fill knocks it out) where at least one pour's
// ID is in `givenIds` (BoardLoader::GetZonesGivenIdsConst: IDs drawn by our seeded generator, not saved by
// the designer), in the board's zone order. Teardrops and rule areas left out.
[[nodiscard]] std::vector<PourOrder> FindPourOrdersChosenAtLoad(const BOARD& board,
                                                                const std::vector<std::string>& givenIds);

// The ties as one sentence for an error message.
[[nodiscard]] std::string ZoneTiesText(const std::vector<ZoneTie>& ties);

// For tests (B601). One zone's ID, and whether KiCad's ID index finds the zone by it (not only its slow
// scan).
struct ZoneIdFact
{
    std::string id;
    bool isIndexed = false;
};

// Every zone of the board (board.Zones(), the board's order).
[[nodiscard]] std::vector<ZoneIdFact> ListZoneIds(BOARD& board);

// Gives zone number `to` (board order) the ID of zone number `from`, as an old file can: only the zone's own
// ID changes, not KiCad's index. Only for a test of the guard.
void CopyZoneIdForTest(BOARD& board, std::size_t from, std::size_t to);

} // namespace perfboard::kicad
