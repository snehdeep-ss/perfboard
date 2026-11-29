// BoardViews: what the AI views show about a loaded board, as plain data (M3-T8/T9, ADR-0006). The API turns
// it into compact JSON (api::AiViews); this class only reads KiCad.
//
// No KiCad types in this header, so the kernel and the API can use it without KiCad. It never changes
// the board. Not thread-safe: use it on the thread that loaded the board, never while DRC runs.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/kicad/BoardEditor.hpp" // PointNm, FootprintPlacement

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

class BOARD;

namespace perfboard::kicad {

// One footprint as the footprint view shows it.
struct FootprintView
{
    std::string id;      // KiCad's item ID (UUID text)
    std::string refdes;  // e.g. "R12"; real boards can repeat one
    std::string value;   // e.g. "10k"
    std::string library; // KiCad's library ID, "library:footprint" (e.g. "Resistor_SMD:R_0603_1608Metric")
    FootprintPlacement placement;
    bool isLockedByGroup = false; // locked because its group is: unlock the group, not the part
    // The footprint's box on the board without its texts (pads, body, courtyard and other drawings).
    PointNm boxMin;
    PointNm boxMax;
    std::int64_t padCount = 0;

    bool operator==(const FootprintView&) const = default;
};

// A pad, as the views name it: its footprint (ID and refdes) and its pad number. The AI views turn it into
// "<part name>.<number>", the part's unique name from the model (M4-T11).
struct PadRef
{
    std::string footprintId; // empty: not a pad
    std::string refdes;
    std::string number;

    bool operator==(const PadRef&) const = default;
};

// One end of an unrouted connection (a ratsnest line).
struct ConnectionEnd
{
    PadRef pad;       // when the end is a pad, else empty
    std::string kind; // "pad", "via", "track", "arc", "zone" or "item"
    PointNm at;       // where KiCad draws the line's end

    bool operator==(const ConnectionEnd&) const = default;
};

// One unrouted connection, from KiCad's ratsnest.
struct UnroutedConnection
{
    std::string net;
    ConnectionEnd a; // KiCad's source end; the views put the two ends in a fixed order
    ConnectionEnd b;
    core::Nm length; // straight-line length, as KiCad counts it (its sum is the metrics' ratsnest length)

    bool operator==(const UnroutedConnection&) const = default;
};

// One net: its pads and its unrouted connections.
struct NetView
{
    std::string name;
    std::vector<PadRef> pads; // every pad on the net, in board order
    std::vector<UnroutedConnection> unrouted;

    bool operator==(const NetView&) const = default;
};

class BoardViews
{
public:
    explicit BoardViews(const BOARD& board) noexcept : m_board(&board) {}

    // Every footprint, in KiCad's board order (callers sort).
    [[nodiscard]] std::vector<FootprintView> ListFootprints() const;

    // The net with this exact name, or nothing if there is none (the empty name never matches).
    [[nodiscard]] std::optional<NetView> ViewNet(const std::string& name) const;

    // Every unrouted connection on the board, net by net (callers sort).
    [[nodiscard]] std::vector<UnroutedConnection> ListUnrouted() const;

private:
    const BOARD* m_board; // never null; outlives this object
};

} // namespace perfboard::kicad
