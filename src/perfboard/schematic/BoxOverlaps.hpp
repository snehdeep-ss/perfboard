// BoxOverlaps: H1's test made exact (M8b2-T3; the lead's T2.5 rule 5 in
// docs/plan/milestones/M8b2-readable-drawing.md), on boxes only, with no KiCad. kicad_sch's SheetReadability
// gives it KiCad's own boxes of a loaded sheet; T6a-1's layout will give it the layout's boxes.
//
// - A symbol is its body and pins, and each shown field apart (never one box round all of it).
// - Two boxes overlap when they share an area more than 0.254 mm deep in both x and y (a fifth of a step: two
//   global labels on neighbouring pins overlap by 0.16 mm in KiCad's own boxes, on engineers' sheets too).
// - Never counted: two items of one owner (a symbol and its own fields); an item whose point is the
//   connection end of a pin of the symbol it meets (a label, power symbol or no-connect flag on that symbol's
//   own pin). Wires are not items here, so an item and its own wire never meet.
#pragma once

#include "perfboard/schematic/Readability.hpp"
#include "perfboard/schematic/ReadabilityReport.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace perfboard::schematic {

// The depth both ways an overlap must pass to count: 0.254 mm.
inline constexpr std::int64_t k_overlapSliverNm = 254'000;

struct OverlapBox
{
    std::string name;  // for the report: "symbol U1", "field U1 Value", "global_label SDA at (x, y)"
    std::string owner; // items of one owner never count against each other (a symbol and its fields)
    ScoredBoxNm boxNm;
    // An item placed at a point (label, power symbol, no-connect flag): that point. None for symbols and
    // fields.
    std::optional<PointNm> pointNm;
    // A symbol's body box: its pins' connection ends. An item whose point is one of them is on its own pin.
    std::vector<PointNm> pinEndsNm;
    // A label's net (empty for every other item): a finding of an overlap names it (M8b2-T6a-2, T2.9b W6).
    // NOLINTNEXTLINE(readability-redundant-member-init): "{}" for GCC, as in SchematicDrawing.hpp
    std::string net{};
    // A label's pin, "U1.3" (empty for every other item, and for a label with no pin).
    // NOLINTNEXTLINE(readability-redundant-member-init): "{}" for GCC, as above
    std::string pin{};
};

// Every pair that overlaps by the rule above, each pair once, the two names in the order of `boxes`, the
// pairs in that order too.
[[nodiscard]] std::vector<OverlapPair> FindBoxOverlaps(const std::vector<OverlapBox>& boxes);

} // namespace perfboard::schematic
