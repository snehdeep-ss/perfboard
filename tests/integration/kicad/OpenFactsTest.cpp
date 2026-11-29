// L1-T4: the facts behind the warnings at open (kicad::ReadOpenFacts), read from KiCad's own objects right
// after the load: the project and rules file it read (B484), the board's own pair and length rules (its rules
// file and its net classes), the BGA-class parts (model::CountPadsUnder on KiCad's pads) and the pours whose
// fill order the load chose (B613), and the parts, tracks and vias whose ID is not their own (L1-F3, B612).
// The boards inside the launch's claim (multichannel, One-Air-Max) ask for nothing.
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/OpenFacts.hpp"

#include "TestBoards.hpp"
#include "perfboard/kicad/BoardFingerprint.hpp"
#include "perfboard/kicad/BoardLoader.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

using perfboard::kicad::BoardLoader;
using perfboard::kicad::ComputeBoardFingerprint;
using perfboard::kicad::DrawKicadItemId;
using perfboard::kicad::FindSharedIdItems;
using perfboard::kicad::OpenFacts;
using perfboard::kicad::PairLengthRule;
using perfboard::kicad::PourOrder;
using perfboard::kicad::ReadOpenFacts;
using perfboard::kicad::SharedIdItem;
using perfboard::kicad::SharedIdItemsText;
using perfboard::model::PadsUnder;
using perfboard::test_boards::FindTestBoard;
using perfboard::test_boards::LoadTestBoards;
using perfboard::test_boards::TestBoard;

std::filesystem::path RepoBoard(const std::string& path)
{
    return std::filesystem::path(PERFBOARD_REPO_ROOT) / path;
}

OpenFacts FactsOf(const std::filesystem::path& board)
{
    BoardLoader loaded(board);
    return ReadOpenFacts(loaded, FindSharedIdItems(loaded.GetBoard()));
}

const PairLengthRule* FindRule(const OpenFacts& facts, const std::string& name)
{
    const auto found = std::ranges::find(facts.pairLengthRules, name, &PairLengthRule::name);
    return found == facts.pairLengthRules.end() ? nullptr : &*found;
}

TEST(OpenFactsTest, TheBoardsInsideTheClaimAskForNothing)
{
    for (const std::filesystem::path& board :
         {RepoBoard("third_party/kicad/demos/multichannel/multichannel_mixer.kicad_pcb"),
          FindTestBoard("One-Air-Max").path}) {
        SCOPED_TRACE(board.filename().string());
        const OpenFacts facts = FactsOf(board);
        EXPECT_EQ(facts.projectFile, board.stem().string() + ".kicad_pro");
        EXPECT_EQ(facts.rulesFile, "");
        EXPECT_TRUE(facts.pairLengthRules.empty()) << facts.pairLengthRules.front().name;
        EXPECT_TRUE(facts.gridParts.empty());
        EXPECT_TRUE(facts.pourOrders.empty());
        EXPECT_TRUE(facts.sharedIdItems.empty());
    }
}

// RoyalBlue54L-Feather's net class USB_DIFF, given to its one USB pair by name in the project file, sets the
// pair's width and gap to 0.125 and 0.2032 mm (KiCad's: 0.2 and 0.25); its Default class keeps KiCad's.
TEST(OpenFactsTest, ANetClassThatSetsItsPairsIsAPairRule)
{
    const OpenFacts facts = FactsOf(FindTestBoard("RoyalBlue54L-Feather").path);
    ASSERT_EQ(facts.pairLengthRules.size(), 1U);
    const PairLengthRule& rule = facts.pairLengthRules.front();
    EXPECT_EQ(rule.source, PairLengthRule::Source::k_NetClass);
    EXPECT_EQ(rule.name, "USB_DIFF");
    EXPECT_EQ(rule.kinds, (std::vector<std::string>{"diff_pair_width", "diff_pair_gap"}));
    EXPECT_EQ(rule.diffPairWidthNm, 125'000);
    EXPECT_EQ(rule.diffPairGapNm, 203'200);
    EXPECT_EQ(rule.tuningProfile, "");
    EXPECT_EQ(rule.pairs, (std::vector<std::string>{"/Debugger/D+ / /Debugger/D-"}));
}

// cm5's impedance classes, assigned by pattern to its USB, PCIe, HDMI, Ethernet and camera pairs.
TEST(OpenFactsTest, Cm5sImpedanceClassesSetPairRules)
{
    const OpenFacts facts = FactsOf(FindTestBoard("CM5_MINIMA_3").path);
    for (const std::string name : {"100ohm", "90ohm"}) {
        SCOPED_TRACE(name);
        const PairLengthRule* rule = FindRule(facts, name);
        ASSERT_NE(rule, nullptr);
        EXPECT_EQ(rule->source, PairLengthRule::Source::k_NetClass);
        EXPECT_FALSE(rule->pairs.empty());
        EXPECT_NE(std::ranges::find(rule->kinds, "diff_pair_width"), rule->kinds.end());
    }
    // Its LGA-16 has every pad on its edge, like a QFN: not BGA-class.
    EXPECT_TRUE(facts.gridParts.empty());
}

TEST(OpenFactsTest, ARulesFilesLengthRuleIsAPairOrLengthRule)
{
    const OpenFacts facts = FactsOf(RepoBoard("tests/boards/custom-rules/custom-rules.kicad_pcb"));
    EXPECT_EQ(facts.projectFile, "custom-rules.kicad_pro");
    EXPECT_EQ(facts.rulesFile, "custom-rules.kicad_dru");
    EXPECT_TRUE(facts.isRulesFileRead);
    const PairLengthRule* rule = FindRule(facts, "fromto_length");
    ASSERT_NE(rule, nullptr);
    EXPECT_EQ(rule->source, PairLengthRule::Source::k_RulesFile);
    EXPECT_EQ(rule->kinds, std::vector<std::string>{"length"});
    // A rules file with only "disallow" rules has none.
    const OpenFacts layers = FactsOf(RepoBoard("tests/boards/layer-rules/layer-rules.kicad_pcb"));
    EXPECT_EQ(layers.rulesFile, "layer-rules.kicad_dru");
    EXPECT_TRUE(layers.isRulesFileRead);
    EXPECT_EQ(std::ranges::count(layers.pairLengthRules, PairLengthRule::Source::k_RulesFile,
                                 &PairLengthRule::source),
              0);
}

// tinytapeout's J4, a board-to-board connector with 80 surface pads in a grid: 36 under its body, on 26 nets.
TEST(OpenFactsTest, AGridOfSurfacePadsUnderAPartIsBgaClass)
{
    const OpenFacts facts = FactsOf(FindTestBoard("tinytapeout-demo").path);
    ASSERT_EQ(facts.gridParts.size(), 1U);
    EXPECT_EQ(facts.gridParts.front().pads, 80U);
    EXPECT_EQ(facts.gridParts.front().under, (PadsUnder{36, 26}));
}

// zone-twins: two overlapping pours of different nets, one priority, both saved with KiCad 5's "(tstamp 0)",
// so the IDs the load gave them decide which is filled first (B613). No project file beside it.
TEST(OpenFactsTest, PoursWhoseOrderTheLoadChoseAreNamed)
{
    const OpenFacts facts = FactsOf(RepoBoard("tests/boards/zone-twins/zone-twins.kicad_pcb"));
    EXPECT_EQ(facts.projectFile, "");
    ASSERT_EQ(facts.pourOrders.size(), 1U);
    // The seeded IDs give +12V the larger one, so its pour goes first; the same at every load.
    EXPECT_EQ(facts.pourOrders.front(), (PourOrder{"+12V", "+5V", "F.Cu"}));
    EXPECT_EQ(FactsOf(RepoBoard("tests/boards/zone-twins/zone-twins.kicad_pcb")).pourOrders,
              facts.pourOrders);
}

// No warning where the order changes no copper, or where the designer's own IDs decide it (the folder's
// README).
TEST(OpenFactsTest, PoursApartOrWithTheirOwnIdsAreNotNamed)
{
    EXPECT_TRUE(FactsOf(RepoBoard("tests/boards/zone-twins/zone-twins-apart.kicad_pcb")).pourOrders.empty());
    EXPECT_TRUE(
        FactsOf(RepoBoard("tests/boards/zone-twins/zone-twins-own-ids.kicad_pcb")).pourOrders.empty());
}

// custom-rules with a rules file KiCad's DRC can't read (a copy in a scratch folder): the file is named, not
// read, and none of its rules is listed.
TEST(OpenFactsTest, ARulesFileKicadCouldNotReadIsSaidAndListsNothing)
{
    const std::filesystem::path folder =
        std::filesystem::temp_directory_path() / "perfboard-openfacts-broken-rules";
    std::filesystem::remove_all(folder);
    std::filesystem::create_directories(folder);
    const std::filesystem::path from = RepoBoard("tests/boards/custom-rules");
    for (const char* name : {"custom-rules.kicad_pcb", "custom-rules.kicad_pro"}) {
        std::filesystem::copy_file(from / name, folder / name);
    }
    std::ofstream(folder / "custom-rules.kicad_dru")
        << "(version 1)\n(rule \"broken\"\n  (constraint length (max\n";
    const OpenFacts facts = FactsOf(folder / "custom-rules.kicad_pcb");
    std::filesystem::remove_all(folder);
    EXPECT_EQ(facts.rulesFile, "custom-rules.kicad_dru");
    EXPECT_FALSE(facts.isRulesFileRead);
    EXPECT_EQ(std::ranges::count(facts.pairLengthRules, PairLengthRule::Source::k_RulesFile,
                                 &PairLengthRule::source),
              0);
}

// L1-F3 (B612): tests/boards/shared-ids (its README). shared-ids: R1 and the track on N1 have the all-zero ID
// (KiCad 5's "(tstamp 0)"), the two vias share one; R2 and the track on +5V have their own and are not named.
// shared-parts: R1 and R2 share an ID, nothing else does.
std::filesystem::path SharedIdsBoard()
{
    return RepoBoard("tests/boards/shared-ids/shared-ids.kicad_pcb");
}

TEST(OpenFactsTest, PartsTracksAndViasWhoseIdIsNotTheirOwnAreNamedInTheBoardsOrder)
{
    using Kind = SharedIdItem::Kind;
    const std::string viaId = "00000000-0000-0000-0000-00005f000010";
    const std::string zeroId = "00000000-0000-0000-0000-000000000000";
    const OpenFacts facts = FactsOf(SharedIdsBoard());
    EXPECT_EQ(facts.sharedIdItems, (std::vector<SharedIdItem>{{Kind::k_Footprint, zeroId, "R1", true},
                                                              {Kind::k_Track, zeroId, "N1", true},
                                                              {Kind::k_Via, viaId, "+5V", false},
                                                              {Kind::k_Via, viaId, "GND", false}}));
    EXPECT_EQ(
        SharedIdItemsText(facts.sharedIdItems),
        "part R1 (all-zero ID), track on N1 (all-zero ID), via on +5V (shared ID), via on GND (shared ID)");
    // Two parts with one ID are named too (the Session then refuses to load the board: SessionSharedIdsTest).
    const std::string partId = "00000000-0000-0000-0000-00005f000001";
    EXPECT_EQ(FactsOf(RepoBoard("tests/boards/shared-ids/shared-parts.kicad_pcb")).sharedIdItems,
              (std::vector<SharedIdItem>{{Kind::k_Footprint, partId, "R1", false},
                                         {Kind::k_Footprint, partId, "R2", false}}));
}

// B612's count, kept: no board of the tiers every test run loads has one (the extended and stress tiers and
// the open launch boards are counted by the L1 plan's F3 survey). sol-mainboard's zones with the all-zero ID
// have their own after the load (B601), and the pads and fields that share IDs on cm5 and One-Air-Max are not
// counted (B682).
TEST(OpenFactsTest, NoCoreOrEdgeBoardHasAPartTrackOrViaWhoseIdIsNotItsOwn)
{
    for (const TestBoard& board : LoadTestBoards({"core", "edge"})) {
        SCOPED_TRACE(board.name);
        EXPECT_TRUE(FactsOf(board.path).sharedIdItems.empty());
    }
}

// The next KiCad ID this thread draws after a load and `step`, and the board's fingerprint then (BoardLoader
// seeds the generator at every load, B447).
struct AfterLoad
{
    std::string nextId;
    std::uint64_t fingerprint = 0;
};

template <typename TStep> AfterLoad After(const TStep& step)
{
    BoardLoader loaded(SharedIdsBoard());
    step(loaded);
    AfterLoad after;
    after.nextId = DrawKicadItemId(); // first: nothing below may draw before it
    after.fingerprint = ComputeBoardFingerprint(loaded.GetBoard()).hash;
    return after;
}

// Reading the facts (the shared IDs among them) draws no KiCad ID and changes nothing on the board: no ID is
// repaired.
TEST(OpenFactsTest, ReadingTheFactsDrawsNoIdAndChangesNoId)
{
    const AfterLoad plain = After([](BoardLoader&) {});
    const AfterLoad read = After([](BoardLoader& loaded) {
        static_cast<void>(ReadOpenFacts(loaded, FindSharedIdItems(loaded.GetBoard())));
    });
    EXPECT_EQ(read.nextId, plain.nextId);
    EXPECT_EQ(read.fingerprint, plain.fingerprint);
}

} // namespace
