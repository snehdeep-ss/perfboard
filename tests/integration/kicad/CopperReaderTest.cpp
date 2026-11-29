// kicad::ReadCopper and CheckCopper (M5-T15, M5 exit check 21, B56), on the core and edge boards of
// tests/boards/corpus.txt: the copper is KiCad's item by item (every track, arc, via, fill and stackup
// height), every net's tree over KiCad's copper islands equals KiCad's ratsnest (a net with a zone no
// shorter), the same board read twice gives the same copper, and the counts match the inspector's. Known
// answers: One-Air-Max's stackup heights summed by hand from its file; multichannel, which has no stackup of
// its own, gets KiCad's default, marked assumed. The inspector's counts for GetMetrics (B254) on the demo
// boards the harness named.
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/CopperReader.hpp"

#include "TestBoards.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardFingerprint.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/CopperChecks.hpp"
#include "perfboard/kicad/ExistingTracks.hpp"
#include "perfboard/kicad/ModelBuilder.hpp"
#include "perfboard/kicad/TrackData.hpp"
#include "perfboard/model/Copper.hpp"
#include "perfboard/model/Digest.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <gtest/gtest.h>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

using perfboard::core::Nm;
using perfboard::kicad::BoardInspector;
using perfboard::kicad::BoardLoader;
using perfboard::kicad::BuildModel;
using perfboard::kicad::CheckCopper;
using perfboard::kicad::CopperCheck;
using perfboard::kicad::ReadCopper;
using perfboard::test_boards::TestBoard;
namespace model = perfboard::model;

std::string Problems(const CopperCheck& check)
{
    std::string text;
    for (const std::string& problem : check.problems) {
        text += "\n  " + problem;
    }
    return text;
}

class CopperReaderTest : public ::testing::TestWithParam<TestBoard>
{
};

// M5 exit check 21 on the test boards (smoke runs the same check through `hello` on the core and extended
// boards).
TEST_P(CopperReaderTest, TheCopperIsKicadsItemByItemAndEveryNetsTreeIsKicadsRatsnest)
{
    BoardLoader loaded(GetParam().path);
    const perfboard::kicad::ModelBuildResult built = BuildModel(loaded.GetBoard());
    const model::Copper copper = ReadCopper(loaded.GetBoard(), built.model);
    const CopperCheck check = CheckCopper(loaded.GetBoard(), built.model, copper);
    EXPECT_EQ(check.Mismatches(), 0) << Problems(check);
    EXPECT_EQ(check.routedNetsEqual, check.routedNets);
    EXPECT_EQ(check.ringsBeyondFirst, 0); // KiCad stores fills fractured: one ring a polygon
    EXPECT_GT(check.netsChecked, 0);
    EXPECT_EQ(check.layerPairs, static_cast<std::int64_t>(copper.GetStackupConst().layers.size() *
                                                          (copper.GetStackupConst().layers.size() - 1) / 2));

    const BoardInspector::ItemCounts counts = BoardInspector(loaded.GetBoard()).CountItems();
    EXPECT_EQ(static_cast<std::int64_t>(copper.GetSegments().size() + copper.GetArcs().size()),
              counts.tracks);
    EXPECT_EQ(static_cast<std::int64_t>(copper.GetVias().size()), counts.vias);
    EXPECT_EQ(static_cast<std::int64_t>(copper.GetStackupConst().layers.size()), counts.copperLayers);
    EXPECT_EQ(model::CopperDigest(ReadCopper(loaded.GetBoard(), built.model)), model::CopperDigest(copper));

    std::cout << GetParam().name << ": " << copper.GetSegments().size() << " segments, "
              << copper.GetArcs().size() << " arcs, " << copper.GetVias().size() << " vias, "
              << copper.GetFills().size() << " fills (" << copper.FillPointCount() << " points), "
              << copper.GetBytes() << " bytes; nets " << check.netsChecked << ", routed "
              << check.routedNetsEqual << " of " << check.routedNets << " equal, zone nets "
              << check.zoneNetsEqual << " equal and " << check.zoneNetsShorterInKicad
              << " shorter in KiCad of " << check.zoneNets << "\n";
    RecordProperty("routed_nets", std::to_string(check.routedNets));
    RecordProperty("zone_nets", std::to_string(check.zoneNets));
}

INSTANTIATE_TEST_SUITE_P(Corpus, CopperReaderTest,
                         ::testing::ValuesIn(perfboard::test_boards::LoadTestBoards({"core", "edge"})),
                         [](const ::testing::TestParamInfo<TestBoard>& board) { return board.param.name; });

std::filesystem::path Demo(const std::string& file)
{
    return std::filesystem::path(PERFBOARD_REPO_ROOT) / "third_party/kicad/demos" / file;
}

// A copy of a board's file with `edit` done to its text, in a new folder of its own (removed by the caller).
std::filesystem::path EditedCopy(const std::filesystem::path& board, const std::string& name,
                                 const std::function<std::string(std::string)>& edit)
{
    std::string folderTemplate =
        (std::filesystem::temp_directory_path() / "perfboard-copper-XXXXXX").string();
    if (mkdtemp(folderTemplate.data()) == nullptr) {
        throw std::runtime_error("no temporary folder");
    }
    std::stringstream text;
    text << std::ifstream(board).rdbuf();
    const std::filesystem::path copy = std::filesystem::path(folderTemplate) / name;
    std::ofstream(copy) << edit(text.str());
    return copy;
}

// The text from `from` to the end of `to` (both must be in it, `to` after `from`) replaced by `with`.
std::string ReplaceSpan(std::string text, const std::string& from, const std::string& to,
                        const std::string& with)
{
    const std::size_t start = text.find(from);
    const std::size_t end = text.find(to, start);
    if (start == std::string::npos || end == std::string::npos) {
        throw std::runtime_error("the board's text has changed: " + from);
    }
    return text.replace(start, end + to.size() - start, with);
}

// B56 where it bites: a routed net is one island, so its tree is 0 against KiCad's 0. With every other track,
// arc and via taken off cm5 through a commit (BoardEditor::ImportTracks), many nets have several islands, and
// every tree must still equal KiCad's ratsnest.
TEST(CopperReaderKnown, WithTracksTakenOffManyNetsHaveIslandsAndEveryTreeIsKicads)
{
    BoardLoader loaded(perfboard::test_boards::FindTestBoard("CM5_MINIMA_3").path);
    perfboard::kicad::BoardEditor editor(loaded.GetBoard());
    std::vector<perfboard::kicad::TrackData> kept;
    std::size_t index = 0;
    for (const perfboard::kicad::TrackData& track : editor.ListTracks()) {
        if (!track.isLocked && index++ % 2 == 0) {
            kept.push_back(track);
        }
    }
    const std::uint64_t fingerprint = perfboard::kicad::ComputeBoardFingerprint(loaded.GetBoard()).hash;
    static_cast<void>(editor.ImportTracks(kept, fingerprint, 1, perfboard::kicad::ExistingTracks::k_Clear));
    const perfboard::kicad::ModelBuildResult built = BuildModel(loaded.GetBoard());
    const model::Copper copper = ReadCopper(loaded.GetBoard(), built.model);
    const CopperCheck check = CheckCopper(loaded.GetBoard(), built.model, copper);
    EXPECT_EQ(check.Mismatches(), 0) << Problems(check);
    EXPECT_GT(check.netsWithIslands, 20);
    std::cout << "cm5 with half its tracks: " << check.netsWithIslands << " nets with 2 or more islands of "
              << check.netsChecked << "\n";
}

// A stackup section with no layer in it (KiCad then marks the board as having a stackup, with none):
// KiCad's default, marked assumed with the reason, never an abort. A hand-made copy of ecc83.
TEST(CopperReaderKnown, AStackupSectionWithNoLayerGivesKicadsDefaultMarkedAssumed)
{
    const std::filesystem::path copy = EditedCopy(
        perfboard::test_boards::FindTestBoard("ecc83-pp").path, "empty-stackup.kicad_pcb",
        [](std::string text) {
            return ReplaceSpan(std::move(text), "\t\t(stackup\n", "(dielectric_constraints no)\n\t\t)\n",
                               "\t\t(stackup\n\t\t\t(copper_finish \"None\")\n\t\t)\n");
        });
    {
        BoardLoader loaded(copy);
        const perfboard::kicad::ModelBuildResult built = BuildModel(loaded.GetBoard());
        const model::Copper copper = ReadCopper(loaded.GetBoard(), built.model);
        EXPECT_TRUE(copper.GetStackupConst().isAssumed);
        EXPECT_EQ(copper.GetStackupConst().whyAssumed, "the board's stackup does not list its copper layers");
        EXPECT_EQ(copper.GetStackupConst().layers.size(), 2U);
        const CopperCheck check = CheckCopper(loaded.GetBoard(), built.model, copper);
        EXPECT_EQ(check.Mismatches(), 0) << Problems(check);
    }
    std::filesystem::remove_all(copy.parent_path());
}

// Two zones of one footprint with one ID (KiCad's loader repairs only the board's own zones' IDs): both kept,
// the second renamed, never an abort. A hand-made copy of unused-layers with Z1's own zone twice.
TEST(CopperReaderKnown, TwoZonesWithOneIdAreBothKeptTheSecondRenamed)
{
    const std::string zoneId = "a5100000-0000-4000-8000-000000000024";
    const std::filesystem::path copy =
        EditedCopy(perfboard::test_boards::FindTestBoard("unused-layers").path, "twin-zone.kicad_pcb",
                   [&](std::string text) {
                       const std::size_t start = text.rfind("\t\t(zone\n", text.find(zoneId));
                       // The zone's closing line: two tabs and a bracket, alone on its line.
                       const std::size_t closing =
                           text.find("\n\t\t)\n", text.find("(filled_polygon", start));
                       if (start == std::string::npos || closing == std::string::npos) {
                           throw std::runtime_error("unused-layers' text has changed");
                       }
                       const std::size_t end = closing + 5; // past the closing line
                       const std::string zone = text.substr(start, end - start);
                       return text.insert(end, zone);
                   });
    {
        BoardLoader loaded(copy);
        const perfboard::kicad::ModelBuildResult built = BuildModel(loaded.GetBoard());
        const model::Copper copper = ReadCopper(loaded.GetBoard(), built.model);
        const auto twin = std::ranges::find(copper.GetZones(), zoneId + "#2", &model::CopperZone::id);
        EXPECT_NE(twin, copper.GetZones().end());
        const CopperCheck check = CheckCopper(loaded.GetBoard(), built.model, copper);
        EXPECT_EQ(check.Mismatches(), 0) << Problems(check);
        EXPECT_EQ(check.zonesRenamed, 1);
    }
    std::filesystem::remove_all(copy.parent_path());
}

// One-Air-Max's file: F.Cu 0.035, prepreg 0.1, In1.Cu 0.035, core 0.84, In2.Cu 0.035, prepreg 0.1, B.Cu 0.035
// mm.
TEST(CopperReaderKnown, OneAirMaxsStackupHeightsAreItsFilesThicknessesSummedByKicadsRule)
{
    BoardLoader loaded(perfboard::test_boards::FindTestBoard("One-Air-Max").path);
    const model::Copper copper = ReadCopper(loaded.GetBoard(), BuildModel(loaded.GetBoard()).model);
    const model::Stackup& stack = copper.GetStackupConst();
    EXPECT_FALSE(stack.isAssumed);
    ASSERT_EQ(stack.layers.size(), 4U);
    EXPECT_EQ(stack.layers[1].name, "In1.Cu");
    constexpr std::int32_t k_front = 0;
    constexpr std::int32_t k_back = 2;
    constexpr std::int32_t k_in1 = 4;
    constexpr std::int32_t k_in2 = 6;
    // To the plane under the top layer: all of F.Cu, the prepreg, half of In1.Cu.
    EXPECT_EQ(model::LayerDistance(stack, k_front, k_in1), Nm(35'000 + 100'000 + 17'500));
    EXPECT_EQ(model::LayerDistance(stack, k_in1, k_in2), Nm(17'500 + 840'000 + 17'500));
    EXPECT_EQ(model::LayerDistance(stack, k_front, k_back),
              Nm(35'000 + 100'000 + 35'000 + 840'000 + 35'000 + 100'000 + 35'000));
}

TEST(CopperReaderKnown, ABoardWithNoStackupGetsKicadsDefaultMarkedAssumed)
{
    BoardLoader loaded(perfboard::test_boards::FindTestBoard("multichannel_mixer-unrouted").path);
    const model::Copper copper = ReadCopper(loaded.GetBoard(), BuildModel(loaded.GetBoard()).model);
    EXPECT_TRUE(copper.GetStackupConst().isAssumed);
    ASSERT_EQ(copper.GetStackupConst().layers.size(), 2U);
    EXPECT_GT(copper.GetStackupConst().layers[0].dielectricBelow, Nm(0));
}

// B254 (the harness's item 27): ecc83 has one pour, filled; microwave's copper is in its 4 footprints (a
// copper polygon each), with no pour, track or via.
TEST(CopperReaderKnown, TheCountsNamePoursAndPartsWithCopper)
{
    { // one board loaded at a time
        BoardLoader ecc83(perfboard::test_boards::FindTestBoard("ecc83-pp").path);
        const BoardInspector::ItemCounts counts = BoardInspector(ecc83.GetBoard()).CountItems();
        EXPECT_EQ(counts.pours, 1);
        EXPECT_EQ(counts.filledPours, 1);
        EXPECT_EQ(counts.partsWithCopper, 0);
    }
    BoardLoader microwave(Demo("microwave/microwave.kicad_pcb"));
    const BoardInspector::ItemCounts counts = BoardInspector(microwave.GetBoard()).CountItems();
    EXPECT_EQ(counts.pours, 0);
    EXPECT_EQ(counts.partsWithCopper, 4);
    EXPECT_EQ(counts.tracks + counts.vias, 0);
}

} // namespace
