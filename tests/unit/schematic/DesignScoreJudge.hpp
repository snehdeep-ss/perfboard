// What the KiCad-free runner of the readability score (DesignScoreTest.cpp) holds each design to: T2.9's and
// T2.9b's "Done when", the three review designs, and the named misses with the counts they were measured at.
// Moved out of DesignScoreTest.cpp for its length (BACKLOG B929, M8b2-T8f). Test code only, no KiCad.
#pragma once

#include "DesignScoreLines.hpp"
#include "perfboard/schematic/Netlist.hpp"
#include "perfboard/schematic/Readability.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"
#include "perfboard/schematic/SchematicPage.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::schematic::test_support {

// The three review designs (Q94 a): R4 must pass its limit there (T2.9's "Done when"), and all five numbers
// (T2.9b's), but for the named misses below.
inline constexpr std::array<std::string_view, 3> k_reviewDesigns{"beacon-like", "recovery_usb", "rp2040"};

// T6a-1's named misses (the lead's decision of 2026-11-23, rows B579 and B580; M8b2-T6a-1b "density" worked
// on them): these designs do not fit A3. Since the user's Q103 a they lay out on a bigger page by themselves,
// but T6a-1b's goal for them, "lay out on A3", is still not reached. The "Done when" above holds them as it
// does every design (laid out, no finding, 0 H1 pairs), but their page and R4 are held by
// KnownMissesLayOutOnlyOnABiggerPage, so the day one fits A3, or changes page or R4's verdict, that test
// fails and must be changed. `sfp` fits A3 since T6a-1b's D3 (the fields its engineer shows).
struct KnownMiss
{
    std::string_view name;
    std::string_view sheet; // its one page with parts
    PageSize page;          // the page it takes (Q103 a)
    Verdict r4;             // R4's verdict on that page
};
inline constexpr std::array<KnownMiss, 2> k_knownMissPages{
    {{"Debugger", "Debugger", PageSize::k_A2, Verdict::k_MeetsBar},
     {"recovery_usb", "recovery_usb", PageSize::k_A2, Verdict::k_Misses}}};
inline bool IsKnownMiss(const std::string& name)
{
    return std::ranges::find(k_knownMissPages, name, &KnownMiss::name) != k_knownMissPages.end();
}

// M8b2-T6a-2's named misses (T2.9b's "Done when": all 15 checks of the three review designs, each by T2.2's
// limit): after the one tuning step (W8; the plan's "M8b2-T6a-2 notes") these three checks still miss, by the
// numbers the notes give (BACKLOG rows). Every other check of the 15 must pass; each of these must still
// miss, so the day one passes, this list is changed with it. The index is R1 to R5 from 0. Each also holds
// the count it was measured at (B881 item 1): a known miss may not get worse unseen. R1's is its labels (at
// most), R4's its small parts in their group (at least), R5's its wired signal pins (at least).
struct ScoreMiss
{
    std::string_view design;
    std::size_t number;
    std::int64_t measured;
};
inline constexpr std::array<ScoreMiss, 3> k_knownScoreMisses{
    {{"beacon-like", 4, 26}, {"recovery_usb", 0, 74}, {"recovery_usb", 3, 9}}};
inline const ScoreMiss* FindKnownScoreMiss(const std::string& name, const std::size_t number)
{
    const auto* const found = std::ranges::find_if(k_knownScoreMisses, [&](const ScoreMiss& miss) {
        return miss.design == name && miss.number == number;
    });
    return found == k_knownScoreMisses.end() ? nullptr : found;
}

// A known miss no worse than it was measured: its count on the right side of `measured`.
inline void ExpectNoWorse(const std::string& name, const ScoreMiss& miss, const ReadabilityCounts& counts)
{
    constexpr std::size_t k_r1 = 0;
    constexpr std::size_t k_r4 = 3;
    constexpr std::size_t k_r5 = 4;
    switch (miss.number) {
    case k_r1:
        EXPECT_LE(counts.labels, miss.measured) << name << ": R1's labels grew";
        return;
    case k_r4:
        EXPECT_GE(counts.smallInGroup, miss.measured) << name << ": R4's parts in their group fell";
        return;
    case k_r5:
        EXPECT_GE(counts.wiredSignalPins, miss.measured) << name << ": R5's wired signal pins fell";
        return;
    default:
        ADD_FAILURE() << name << ": no measured count kept for R" << miss.number + 1;
    }
}

// T2.9's "Done when": every design that goes through our ops is laid out with no refusal and no finding of
// CheckLayout, and the layout's own H1 finds 0 pairs on each page; R4 passes its limit on the three review
// designs. And the beacon-like design is the fixture's.
inline void ExpectDoneWhen(const std::string& name, const DesignScore& score)
{
    if (score.drawn.refused == 0) {
        EXPECT_FALSE(score.layoutRefusal.has_value())
            << name << ": " << (score.layoutRefusal ? score.layoutRefusal->message : "");
        EXPECT_EQ(score.problems, std::vector<DrawingProblem>{}) << name;
        for (const auto& [page, pairs] : score.overlaps) {
            EXPECT_EQ(pairs, 0) << name << "/" << page;
        }
        // B881 item 2: a KiCad-like joining of each page finds every net whole and no two nets joined.
        EXPECT_EQ(score.joinProblems, std::vector<std::string>{}) << name;
        // T2.9b: H2 and H3 hold (CheckLayout above) and no net was put back (W6).
        for (const SheetLayoutNote& note : score.notes) {
            EXPECT_EQ(note.wiring.netsPutBack, std::vector<std::string>{}) << name << "/" << note.sheet;
        }
    }
    // B577's proof, counted on every design: no point lies in two rooms the router is given (A7).
    for (const SheetLayoutNote& note : score.notes) {
        EXPECT_EQ(note.wiring.sharedRoomPoints, 0) << name << "/" << note.sheet;
    }
    if (std::ranges::find(k_reviewDesigns, name) != k_reviewDesigns.end()) {
        for (std::size_t number = 0; number < k_scoreCount; ++number) {
            const Verdict verdict = score.verdicts.at(number);
            const bool passes = verdict == Verdict::k_MeetsBar || verdict == Verdict::k_NoWorseThanEngineer;
            const ScoreMiss* const miss = FindKnownScoreMiss(name, number);
            EXPECT_EQ(passes, miss == nullptr) << name << ": R" << number + 1 << " is " << ToString(verdict);
            if (miss != nullptr) {
                ExpectNoWorse(name, *miss, score.counts);
            }
        }
    }
    if (IsKnownMiss(name)) {
        return; // its page: KnownMissesLayOutOnlyOnABiggerPage
    }
    if (name != "beacon-like") {
        return;
    }
    // All 11 transactions go through; Q98's list: 47 signal nets, 70 signal pins (T2.3 point 1's table); T4's
    // groups: 12 small parts with a group on power, 13 on radio, none without.
    EXPECT_EQ(score.drawn.accepted, 11);
    EXPECT_EQ(score.drawn.refused, 0);
    EXPECT_EQ(score.counts.signalNets, 47);
    EXPECT_EQ(score.counts.signalPins, 70);
    EXPECT_EQ(score.sheets.at("power").counts.smallWithGroup, 12);
    EXPECT_EQ(score.sheets.at("radio").counts.smallWithGroup, 13);
    EXPECT_EQ(score.counts.smallNoGroup, 0);
    // The design at the end is the fixture's (M8b2-T4: its 11 nets with no name are N$1 to N$11).
    std::ostringstream expected;
    expected
        << std::ifstream(std::filesystem::path(PERFBOARD_BEACON_LIKE_DIR) / "expected-netlist.txt").rdbuf();
    EXPECT_EQ(ToCanonicalText(MakeNetlist(score.drawn.design)), expected.str());
}

} // namespace perfboard::schematic::test_support
