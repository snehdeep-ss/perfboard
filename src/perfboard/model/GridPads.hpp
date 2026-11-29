// GridPads (L1-T4): which of one part's pads sit in a grid under its body, where a track reaches them only
// between other pads or through a via (a fan-out). The rule behind the "BGA-class parts" warning at open
// (docs/design/mcp-tools.md, "Warnings at open"). No KiCad: the KiCad layer reads each pad's place in its
// part's own frame, its kind and its net, and asks here.
//
// A surface pad (no drilled hole) is under the body when the same part has other surface pads in line with it
// on all four sides: one further left and one further right in its row (the same y within k_inLineNm), one
// further up and one further down in its column (the same x within k_inLineNm). Drilled pads never count, as
// pads or as neighbours: a through-hole pin is on every layer, so a 3-row header escapes without a fan-out. A
// part is BGA-class when its pads under the body carry at least k_bgaClassNets different nets: pads of one
// net count once (a thermal pad cut in pieces is one way out), pads with no net not at all.

#pragma once

#include "perfboard/model/Geometry.hpp"

#include <cstdint>
#include <span>

namespace perfboard::model {

// Two pads are in one row (or column) when their y (or x) differ by at most this: library grids are exact,
// and this absorbs KiCad's rounding when it turns a pad back into its part's frame.
inline constexpr std::int64_t k_inLineNm = 1'000;
// The different nets under the body that make a part BGA-class. 4 keeps out an odd-sided QFN's thermal pad
// (1 net) and power packages with up to 3 exposed pads (vme-wren's Infineon VQFN-56 has 2), and takes in any
// ball grid of 4 by 4 or more with 4 nets inside.
inline constexpr std::uint32_t k_bgaClassNets = 4;

// One pad of a part, in the part's own frame.
struct GridPad
{
    Point lib;
    bool isSurface = false; // no drilled hole (KiCad's SMD, or a copper-only connector pad)
    // Any number naming the net; -1 for no net, and for a net no other pad of the board is on (an unconnected
    // pin: it needs no way out).
    std::int32_t net = -1;
};

// What lies under one part's body.
struct PadsUnder
{
    std::uint32_t pads = 0; // surface pads under the body
    std::uint32_t nets = 0; // the different nets among them (no net left out)

    [[nodiscard]] bool IsBgaClass() const noexcept { return nets >= k_bgaClassNets; }
    bool operator==(const PadsUnder&) const = default;
};

// The pads of one part under its body (Zone B: at open, allocates).
[[nodiscard]] PadsUnder CountPadsUnder(std::span<const GridPad> pads);

} // namespace perfboard::model
