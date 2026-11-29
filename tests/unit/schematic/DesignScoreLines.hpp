// The KiCad-free runner's lines (DesignScoreTest.cpp, M8b2-T3 to T6a-2): what it keeps of one design and the
// JSON line it writes for it (shown, never judged). Moved out of DesignScoreTest.cpp for its length (B881
// item 6).

#pragma once

#include "DesignScoreInputs.hpp"
#include "DesignScoreSupport.hpp"
#include "perfboard/schematic/PartRoles.hpp"
#include "perfboard/schematic/Readability.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace perfboard::schematic::test_support {

struct DesignScore
{
    ReadabilityCounts counts;
    std::map<std::string, ReadabilityResult> sheets;
    std::map<std::string, SheetRoles> roles;
    std::array<Verdict, k_scoreCount> verdicts{};
    Drawn drawn;
    // The tidy layout (M8b2-T6a-1): its refusal, its notes, and what its checks found.
    std::optional<SchErrorInfo> layoutRefusal;
    std::vector<SheetLayoutNote> notes;
    std::vector<DrawingProblem> problems;
    std::map<std::string, std::int32_t> overlaps; // the layout's own H1 pairs, by page
    std::vector<std::string> groupMisses;         // R4's, by page
    // B881 item 2: what a KiCad-like joining of each laid-out page gets wrong (LayoutJoins.hpp): none.
    std::vector<std::string> joinProblems;
    double layoutMs = 0; // M8b2-T7 (B879): LayoutSheets of every page, shown
};

// A shown fact of each design (the exit checks ask how the review designs fit A3): laid out, every page on
// A3. A design on a bigger page (Q103 a) lays out but does not fit A3.
inline bool FitsA3(const DesignScore& score)
{
    return !score.layoutRefusal && std::ranges::all_of(score.notes, [](const SheetLayoutNote& note) {
        return note.page == PageSize::k_A3;
    });
}

inline std::string NameList(const std::vector<std::string>& names)
{
    std::string list;
    for (const std::string& name : names) {
        list += std::format("{}\"{}\"", list.empty() ? "" : ",", JsonText(name));
    }
    return list;
}

// M8b2-T6a-2: what the wiring did on a page (SheetWiringNote).
inline std::string WiringJson(const SheetWiringNote& wiring)
{
    return std::format(
        R"({{"nets_routed":{},"nets_wired":{},"nets_kept_as_labels":{},"nets_put_back":[{}],"joins":{},)"
        R"("failed":{{"no_path":{},"visit_limit":{},"too_long":{},"too_many_crossings":{}}},"taken_back":{},)"
        R"("labels_before":{},"labels_after":{},"shared_room_points":{},"unnamed_split":[{}]}})",
        wiring.netsRouted, wiring.netsWired, wiring.netsKeptAsLabels, NameList(wiring.netsPutBack),
        wiring.joins, wiring.failedNoPath, wiring.failedVisitLimit, wiring.failedTooLong,
        wiring.failedTooManyCrossings, wiring.joinsTakenBack, wiring.labelsBefore, wiring.labelsAfter,
        wiring.sharedRoomPoints, NameList(wiring.unnamedNetsSplit));
}

inline std::string DesignLine(const std::string& name, const DesignScore& score)
{
    const ReadabilityCounts& c = score.counts;
    std::string verdicts;
    for (std::size_t index = 0; index < k_scoreCount; ++index) {
        verdicts += std::format(R"({}"R{}":"{}")", index == 0 ? "" : ",", index + 1,
                                ToString(score.verdicts.at(index)));
    }
    std::string notes;
    for (const SheetLayoutNote& note : score.notes) {
        notes += std::format(
            R"({}{{"sheet":"{}","page":"{}","blocks":{},"staggered_pairs":{},"parts_off_lane":{},)"
            R"("loose_parts":{},"used_mm":"{:.2f} x {:.2f}","h1_pairs":{},"wiring":{}}})",
            notes.empty() ? "" : ",", note.sheet, ToString(note.page), note.blocks, note.staggeredPairs,
            note.partsOffLane, note.looseParts,
            static_cast<double>(note.usedMaxNm.xNm - note.usedMinNm.xNm) / 1e6,
            static_cast<double>(note.usedMaxNm.yNm - note.usedMinNm.yNm) / 1e6,
            score.overlaps.contains(note.sheet) ? score.overlaps.at(note.sheet) : -1,
            WiringJson(note.wiring));
    }
    return std::format(
        "{{\"design\":\"{}\",\"accepted\":{},\"refused\":{},\"labels\":{},\"signal_nets\":{},"
        "\"crossings\":{},\"piece_wire_units\":{},\"half_perimeter_units\":{},\"signal_pins\":{},"
        "\"wired_signal_pins\":{},\"small_with_group\":{},\"small_in_group\":{},\"verdicts\":{{{}}},"
        "\"layout_refusal\":\"{}\",\"fits_a3\":{},\"layout_findings\":{},\"pages\":[{}],"
        "\"r4_misses\":[{}]}}",
        name, score.drawn.accepted, score.drawn.refused, c.labels, c.signalNets, c.crossings, c.pieceWire,
        c.halfPerimeter, c.signalPins, c.wiredSignalPins, c.smallWithGroup, c.smallInGroup, verdicts,
        JsonText(score.layoutRefusal ? score.layoutRefusal->code + ": " + score.layoutRefusal->message
                                     : std::string()),
        FitsA3(score), score.problems.size(), notes, [&score] {
            std::string list;
            for (const std::string& miss : score.groupMisses) {
                list += std::format("{}\"{}\"", list.empty() ? "" : ",", JsonText(miss));
            }
            return list;
        }());
}

} // namespace perfboard::schematic::test_support
