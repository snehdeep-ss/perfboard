// ReadabilityReport: the readability score's inputs and outputs as text (M8b2-T3, T2.6 rule 7): the list of
// signal-net pins (Q98), read from a file; one sheet's counts, numbers, verdicts, shown numbers and (M8b2-T4)
// the groups and roles they were counted with, written as JSON for the worker's `readability` command and the
// scripts.
#pragma once

#include "perfboard/schematic/PartRoles.hpp"
#include "perfboard/schematic/Readability.hpp"

#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::schematic {

// The --signal-nets file: one pin a line, "<refdes> <pin>" (a net counts as a signal net when it holds one of
// them, SignalNetRule). Empty lines and lines starting with '#' are skipped. Throws core::EngineException
// (k_InvalidArgument) for a line that is not two words, naming the line.
[[nodiscard]] std::set<PinRef> ReadSignalNetPins(std::string_view text);

// A pair of overlapping items on a sheet (H1), for the report.
struct OverlapPair
{
    std::string first;
    std::string second;
    auto operator<=>(const OverlapPair&) const = default;
};

// H1's pairs of one sheet for the report: by T2.5 rule 5, and with power symbols' whole boxes (shown only,
// B882).
struct SheetOverlaps
{
    std::vector<OverlapPair> pairs;
    std::vector<OverlapPair> wholePower;
};

// One sheet's report: {"sheet", "counts": {...}, "R1".."R5": number or null (3 decimals), "verdicts": {"R1":
// "meets_bar", ...} (against the bar alone), "shown": {...}, "roles" when `roles` is given: {"anchors":
// [...], "small": [{"ref", "group": [...], "rule", "mate", "home", "role", "attach", "up"}]} (a pin as
// "R1.2", "" for none), and when `overlaps` is given "overlaps": [[a, b], ...] (its `pairs`) and
// "overlaps_whole_power": [[a, b], ...] (its `wholePower`)}, in that key order. One line, no newline.
[[nodiscard]] std::string ReadabilityJson(std::string_view sheet, const ReadabilityResult& result,
                                          const SheetRoles* roles, const SheetOverlaps* overlaps);

} // namespace perfboard::schematic
