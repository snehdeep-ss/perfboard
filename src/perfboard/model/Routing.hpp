// Routing facts (M7-T7): what Loom's global router (M7-T9) needs from the board besides the Board's parts,
// pads and nets: each pad's copper box and copper layers, the copper layers in stack order and which are
// closed to tracks, the board's minimum sizes, and each net's track width, clearance and via on each copper
// layer, as KiCad's push-and-shove router (PNS) will take them when it draws (kicad::ReadRouting asks PNS's
// own ImportSizes, so the board's custom rules count). M7-T8: each net's layer limits, from the board's own
// "disallow" rules.
//
// Not part of the Board, so the placement search's build, refresh and digest don't change (cold data the
// score never reads): asking the rules for every net on every layer takes 58 ms on cm5 (2.3 s on Jetson)
// against the model build's 15 ms (M4), and reading every moved pad's copper raised a one-part refresh's p99
// from 0.124 to 0.178 ms on cm5 (budget 0.1). So they are read when Loom routes, from the board as it is then
// (the rule book's rules included), and handed to the global router beside the Board.
//
// Layers by KiCad's number since KiCad 9 (F.Cu 0, B.Cu 2, In<n>.Cu 2n + 2; kicad::CopperLayerName). A pad's
// copper layers are a mask over those numbers: bit n set means layer n.

#pragma once

#include "perfboard/core/Contracts.hpp"
#include "perfboard/core/Units.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/model/Geometry.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace perfboard::model {

// One copper layer of the board.
struct CopperLayer
{
    std::int32_t number = 0; // KiCad's
    std::string name;        // KiCad's own name ("F.Cu", "In1.Cu", ...), not the board's user name
    // A plane: KiCad's layer type "power". Loom draws no track on it, as Freerouting is told since D1-T14
    // (B158): the engineer's layer types say what the layer is for.
    bool isClosedToTracks = false;

    bool operator==(const CopperLayer&) const = default;
};

// The board's own minimums (KiCad's board setup, "Constraints").
struct BoardMinimums
{
    core::Nm clearance;
    core::Nm trackWidth;
    core::Nm viaDiameter;
    core::Nm throughDrill;
    core::Nm holeClearance;       // copper to a hole
    core::Nm holeToHole;          // hole to hole
    core::Nm copperEdgeClearance; // copper to the board edge

    bool operator==(const BoardMinimums&) const = default;
};

// What PNS takes for a route of a net that starts on a layer: the track width and clearance there, and the
// via it would place.
struct NetSizes
{
    core::Nm trackWidth;
    core::Nm clearance;
    core::Nm viaDiameter;
    core::Nm viaDrill;

    bool operator==(const NetSizes&) const = default;
};

// The board's own rules file (its .kicad_dru), as KiCad's DRC has it.
enum class RulesFile : std::uint8_t {
    k_None,      // no file: KiCad's built-in rules only
    k_Read,      // read
    k_Unreadable // it didn't parse: KiCad's DRC has only its built-in rules too
};

struct RoutingFacts
{
    // By pad, in the Board's pad order: its copper in its part's own frame (from KiCad's pad shapes, as the
    // Board's estimated courtyards: exact at 90° steps, a little larger at odd angles; a pad with no copper:
    // its hole), and its copper layers among the board's as KiCad lists them. That can be more than its
    // copper reaches (an NPTH hole lists every layer it goes through; a through-hole pad whose unused inner
    // rings are removed still lists them), which only keeps a route further away.
    std::vector<Box> padLibCopper;
    std::vector<std::uint64_t> padCopperLayers;
    std::vector<CopperLayer> copperLayers; // in stack order: F.Cu, the inner layers, B.Cu
    BoardMinimums minimums;
    // By net, then by copper layer (net * copperLayers.size() + layer index): every net, every copper layer.
    std::vector<NetSizes> netSizes;
    // M7-T8, by net: the copper layers its tracks may use, as a mask (bit n: layer n): the board's, less the
    // ones closed to tracks and the ones a "disallow track" rule closes to the net; and 1 if it may have vias
    // (no "disallow via" or "disallow hole" rule forbids a through via on it). Only rules whose condition
    // names no place: those are in placeRules.
    std::vector<std::uint64_t> netTrackLayers;
    std::vector<std::uint8_t> netCanHaveVias;
    // The board's "disallow" rules whose condition names a place (insideArea, insideCourtyard, ...): not read
    // into the limits, left to the full DRC, which checks every item there (B300). By name, in the file's
    // order.
    std::vector<std::string> placeRules;
    RulesFile rulesFile = RulesFile::k_None;

    bool operator==(const RoutingFacts&) const = default;

    // The sizes for a net on the copper layer at `layerIndex` in copperLayers (both checked in debug builds).
    [[nodiscard]] const NetSizes& SizesFor(const NetIndex net, const std::size_t layerIndex) const noexcept
    {
        PB_PRECONDITION(layerIndex < copperLayers.size(), "RoutingFacts::SizesFor: no such copper layer");
        const std::size_t at = (net.value * copperLayers.size()) + layerIndex;
        PB_PRECONDITION(at < netSizes.size(), "RoutingFacts::SizesFor: no such net");
        return netSizes[at];
    }
};

// The layers' mask (bit n: layer n) less the ones closed to tracks.
[[nodiscard]] std::uint64_t OpenLayerMask(const std::vector<CopperLayer>& layers) noexcept;

// Checks the routing facts read for `board` (Routing.cpp): at least one copper layer, each a copper layer's
// number (even, 0 to 62) with a name, in stack order (F.Cu first, B.Cu last, the inner ones in between in
// order); a box and layers for every pad, the box not upside down, the layers among those; sizes for every
// net on every layer, none below 0, and widths and clearances not below the board's minimums (ImportSizes
// starts from them); every net's track layers among the board's open ones (M7-T8), a via answer for every
// net, and place rules named. A broken rule is a bug in the reader (kicad::ReadRouting): PB_ASSERT_ALWAYS
// stops the program.
void CheckRoutingFacts(const RoutingFacts& facts, const Board& board);

} // namespace perfboard::model
