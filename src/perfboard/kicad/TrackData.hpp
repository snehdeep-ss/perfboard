// TrackData (M7-T3, BACKLOG B84): one track, arc or via as plain data, in nanometres and KiCad's layer
// numbers. It is what a router hands the board (BoardEditor::ImportTracks) and what the board's own copper
// reads as (BoardEditor::ListTracks). No KiCad types: the kernel's journal keeps a route as a list of these
// (M7-T5).
//
// License: GPL-3.0-or-later (part of the kicad library).

#pragma once

#include "perfboard/core/Units.hpp"
#include "perfboard/kicad/BoardEditor.hpp" // PointNm

#include <charconv>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace perfboard::kicad {

enum class TrackKind : std::uint8_t {
    k_Segment, // a straight track from `start` to `end`
    k_Arc,     // a track along the circle through `start`, `mid` and `end`
    k_Via,     // a through via (top copper to bottom copper) at `start`: the only kind M7a makes
};

struct TrackData
{
    TrackKind kind = TrackKind::k_Segment;
    std::string net; // the net's name on the board ("" is KiCad's net 0: no net)
    // KiCad's layer number (PCB_LAYER_ID: F.Cu 0, B.Cu 2, In1.Cu 4, ...). A via: its first layer, F.Cu.
    std::int32_t layer = 0;
    std::int32_t endLayer = 0; // a via: its last layer, B.Cu; a track or arc: the same as `layer`
    PointNm start;             // a via: its centre
    PointNm mid;               // an arc's middle point; (0, 0) for the others
    PointNm end;               // a via: its centre again
    core::Nm width;            // a via: its diameter (the same on every layer)
    core::Nm drill;            // a via: its hole; 0 for the others
    // A via KiCad's connectivity never gives another net (KiCad's "free" via, PCB_VIA::GetIsFree). False for
    // the others.
    bool isFree = false;
    // Locked on the board. ListTracks reports it; ImportTracks makes unlocked copper only (a locked item
    // stays on the board through every import, so a list read from the board leaves its locked items out).
    bool isLocked = false;

    bool operator==(const TrackData&) const = default;
};

// The last inner copper layer KiCad has: In30.Cu.
inline constexpr std::int32_t k_lastInnerCopper = 30;

// A copper layer's name, as KiCad names it ("F.Cu", "In1.Cu", ..., "In30.Cu", "B.Cu"), from KiCad's numbering
// since KiCad 9 (F.Cu 0, B.Cu 2, In<n>.Cu 2n + 2); "" for any other number. The journal keeps layers by name,
// so a renumbering in KiCad can't move them (M7-T5); a test checks these against KiCad (KicadLayerName).
[[nodiscard]] inline std::string CopperLayerName(const std::int32_t layer)
{
    if (layer == 0) {
        return "F.Cu";
    }
    if (layer == 2) {
        return "B.Cu";
    }
    if (layer >= 4 && layer <= (2 * k_lastInnerCopper) + 2 && layer % 2 == 0) {
        return "In" + std::to_string((layer - 2) / 2) + ".Cu";
    }
    return "";
}

// The number for a name CopperLayerName gives; nothing for any other text.
[[nodiscard]] inline std::optional<std::int32_t> CopperLayerNumber(const std::string_view name)
{
    if (name == "F.Cu") {
        return 0;
    }
    if (name == "B.Cu") {
        return 2;
    }
    if (name.size() < 6 || !name.starts_with("In") || !name.ends_with(".Cu")) {
        return std::nullopt;
    }
    const std::string_view digits = name.substr(2, name.size() - 5);
    std::int32_t inner = 0;
    const auto [end, error] = std::from_chars(digits.data(), digits.data() + digits.size(), inner);
    if (error != std::errc() || end != digits.data() + digits.size() || digits.starts_with('0') ||
        inner < 1 || inner > k_lastInnerCopper) {
        return std::nullopt; // checked before the sum below, which a huge number would overflow
    }
    return (2 * inner) + 2;
}

// KiCad's own name for a layer number (LSET::Name): only for the test that pins CopperLayerName to KiCad.
[[nodiscard]] std::string KicadLayerName(std::int32_t layer);

} // namespace perfboard::kicad
