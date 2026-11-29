// kicad::ModelBuilder (M4-T5): our board model built from real boards, on the core and edge boards of
// tests/boards/corpus.txt: it holds what KiCad holds, every pad lands exactly where KiCad puts it, and the
// same board always gives the same model. M4-T6: parts re-read after a commit give what a fresh build gives.
// D1-T4: the outline is KiCad's own polygons, and moving a part with Edge.Cuts lines rebuilds it (B100).
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/ModelBuilder.hpp"

#include "TestBoards.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/BoardViews.hpp"
#include "perfboard/kicad/ModelChecks.hpp"
#include "perfboard/model/Digest.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <iostream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

using perfboard::core::Ddeg;
using perfboard::core::EngineException;
using perfboard::core::ErrorCode;
using perfboard::core::Nm;
using perfboard::kicad::BoardEditor;
using perfboard::kicad::BoardLoader;
using perfboard::kicad::BuildModel;
using perfboard::kicad::CommitResult;
using perfboard::kicad::FootprintSnapshot;
using perfboard::kicad::PlacementChange;
using perfboard::kicad::PointNm;
using perfboard::kicad::RefreshParts;
using perfboard::model::Box;
using perfboard::model::Digest;
using perfboard::model::PartIndex;
using perfboard::model::Point;
using perfboard::test_boards::TestBoard;

class ModelBuilderTest : public ::testing::TestWithParam<TestBoard>
{
};

TEST_P(ModelBuilderTest, TheModelHoldsWhatKicadHoldsAndEveryPadIsExact)
{
    BoardLoader loaded(GetParam().path);
    const auto built = BuildModel(loaded.GetBoard());
    const perfboard::model::Board& model = built.model;
    const auto footprints = perfboard::kicad::BoardViews(loaded.GetBoard()).ListFootprints();
    ASSERT_EQ(model.PartCount(), footprints.size());
    std::int64_t pads = 0;
    for (const auto& footprint : footprints) {
        pads += footprint.padCount;
    }
    EXPECT_EQ(static_cast<std::int64_t>(model.PadCount()), pads);
    EXPECT_EQ(built.padMismatches, 0);       // every pad: the model's math equals PAD::GetPosition()
    EXPECT_EQ(built.courtyardMismatches, 0); // at 90° steps equal to KiCad's courtyard box, else holding it
    EXPECT_EQ(built.netMismatches, 0);       // every pad on KiCad's net (BACKLOG B65)
    // Parts sorted by ID (the same order in every process).
    const auto& ids = model.GetDesignConst().partIds;
    EXPECT_TRUE(std::ranges::is_sorted(ids));
    EXPECT_EQ(std::ranges::adjacent_find(ids), ids.end());
    // The outline: KiCad's polygons, every outer ring and hole, the box KiCad gives them, and on or off the
    // board where KiCad says so.
    const auto outline = perfboard::kicad::CheckOutline(loaded.GetBoard(), model);
    EXPECT_EQ(static_cast<std::int64_t>(model.GetOutlineRings().size()), outline.kicadRings);
    EXPECT_TRUE(outline.isBoxEqual);
    EXPECT_EQ(outline.mismatches, 0);
    EXPECT_TRUE(outline.kicadRings == 0 || outline.points > 10'000);
    RecordProperty("outline_rings", std::to_string(outline.kicadRings));
}

TEST_P(ModelBuilderTest, TheSameBoardGivesTheSameModel)
{
    std::uint64_t first = 0;
    {
        BoardLoader loaded(GetParam().path);
        first = perfboard::model::Digest(BuildModel(loaded.GetBoard()).model);
    }
    BoardLoader again(GetParam().path);
    EXPECT_EQ(perfboard::model::Digest(BuildModel(again.GetBoard()).model), first);
}

std::vector<std::string> IdsOf(const std::vector<FootprintSnapshot>& footprints)
{
    std::vector<std::string> ids;
    ids.reserve(footprints.size());
    for (const FootprintSnapshot& footprint : footprints) {
        ids.push_back(footprint.id);
    }
    return ids;
}

// Every part flipped and turned by 33.3° in one commit, then re-read: the model is what a fresh build gives
// (flipped pads, the other side's courtyard, odd angles). Put back and re-read: the load-time model again.
TEST_P(ModelBuilderTest, PartsReadAgainAfterACommitAreWhatAFreshBuildGives)
{
    BoardLoader loaded(GetParam().path);
    BoardEditor editor(loaded.GetBoard());
    perfboard::model::Board model = BuildModel(loaded.GetBoard()).model;
    const std::uint64_t atLoad = Digest(model);
    std::vector<PlacementChange> changes;
    for (const auto& footprint : editor.ListFootprints()) {
        PlacementChange change;
        change.footprintId = footprint.id;
        change.isOnBottom = !footprint.placement.isOnBottom;
        change.rotateBy = Ddeg(333);
        changes.push_back(change);
    }
    const CommitResult commit = editor.ApplyPlacements(changes);
    RefreshParts(loaded.GetBoard(), model, IdsOf(commit.after));
    const auto fresh = BuildModel(loaded.GetBoard());
    EXPECT_EQ(fresh.padMismatches, 0);
    EXPECT_EQ(Digest(model), Digest(fresh.model));
    const CommitResult back = editor.RestorePlacements(commit.undo);
    RefreshParts(loaded.GetBoard(), model, IdsOf(back.after));
    EXPECT_EQ(Digest(model), atLoad);
}

// The fab-line estimate (D1-T5), tried on parts that have a real courtyard too: the median part's estimate is
// within 0.15 mm of KiCad's courtyard on every side (a courtyard is usually the body plus 0.25 mm, IPC-7351;
// measured: a median of 5 µm on ecc83, 20 µm on multichannel, 105 µm on cm5).
TEST_P(ModelBuilderTest, FabLineEstimatesComeCloseToRealCourtyards)
{
    BoardLoader loaded(GetParam().path);
    perfboard::kicad::FabEstimateCheck check = perfboard::kicad::CheckFabEstimates(loaded.GetBoard());
    RecordProperty("parts_with_courtyard_and_fab_lines", std::to_string(check.parts));
    if (check.parts == 0) {
        return;
    }
    std::ranges::sort(check.worstSideNm);
    const std::int64_t median = check.worstSideNm[check.worstSideNm.size() / 2];
    RecordProperty("median_worst_side_nm", std::to_string(median));
    RecordProperty("max_worst_side_nm", std::to_string(check.worstSideNm.back()));
    RecordProperty("worst_part", check.worstPart);
    EXPECT_LE(median, 150'000);
}

// The fab lines as the model reads them (D1-T5), shape by shape, against KiCad's own shape boxes, on every
// part at a multiple of 90° (where the part's frame and the board's axes agree exactly).
TEST_P(ModelBuilderTest, FabShapesAreReadAsKicadBoxesThem)
{
    BoardLoader loaded(GetParam().path);
    const perfboard::kicad::FabShapeCheck check = perfboard::kicad::CheckFabShapes(loaded.GetBoard());
    RecordProperty("fab_shapes", std::to_string(check.shapes));
    EXPECT_EQ(check.mismatches, 0);
}

// The pad copper boxes (from KiCad's exact pad shapes, M4-T6) sit inside KiCad's pad polygons and close to
// them.
TEST_P(ModelBuilderTest, PadCopperFromShapesMatchesKicadsPolygons)
{
    BoardLoader loaded(GetParam().path);
    const auto check = perfboard::kicad::CheckPadCopper(loaded.GetBoard());
    EXPECT_GT(check.pads, 0);
    EXPECT_EQ(check.mismatches, 0);
    RecordProperty("pads", std::to_string(check.pads));
    RecordProperty("polygon_layers", std::to_string(check.polygonLayers));
}

INSTANTIATE_TEST_SUITE_P(Corpus, ModelBuilderTest,
                         ::testing::ValuesIn(perfboard::test_boards::LoadTestBoards({"core", "edge"})),
                         [](const ::testing::TestParamInfo<TestBoard>& board) { return board.param.name; });

// The design data (M4-T10) on multichannel: 4 unnamed groups, named by the model; 4 placement areas by sheet
// (/CH1/ ... /CH4/), whose parts (found by KiCad's own rule expression) are exactly the parts from that sheet
// or a sheet under it. And every net has a net class.
TEST(ModelBuilderDesignTest, MultichannelHasItsGroupsSheetsAndPlacementAreas)
{
    BoardLoader loaded(perfboard::test_boards::FindTestBoard("multichannel_mixer-unrouted").path);
    const auto built = BuildModel(loaded.GetBoard());
    const perfboard::model::Design& design = built.model.GetDesignConst();
    ASSERT_EQ(design.groups.size(), 4U);
    for (std::size_t g = 0; g < design.groups.size(); ++g) {
        EXPECT_EQ(design.groups[g].name, "group-" + std::to_string(g + 1));
        EXPECT_FALSE(design.groups[g].isNamed);
    }
    ASSERT_EQ(design.ruleAreas.size(), 4U);
    for (const perfboard::model::RuleArea& area : design.ruleAreas) {
        SCOPED_TRACE(area.name);
        EXPECT_TRUE(area.isPlacementArea);
        EXPECT_EQ(area.source, perfboard::model::PlacementSource::k_Sheet);
        EXPECT_EQ(area.name, "auto-placement-area-" + area.sourceName);
        std::vector<std::uint32_t> fromSheet;
        for (std::uint32_t p = 0; p < design.partSheets.size(); ++p) {
            if (design.partSheets[p].starts_with(area.sourceName)) {
                fromSheet.push_back(p);
            }
        }
        EXPECT_FALSE(fromSheet.empty());
        EXPECT_EQ(area.parts, fromSheet);
        EXPECT_FALSE(area.outlines.empty());
        EXPECT_EQ(area.layers, (std::vector<std::string>{"F.Cu", "B.Cu"}));
    }
    ASSERT_EQ(design.netClassOfNet.size(), design.netNames.size());
    EXPECT_FALSE(design.netClasses.empty());
}

// cm5: one unnamed keepout (no tracks; not a placement area) and four groups, two of them named in KiCad.
TEST(ModelBuilderDesignTest, Cm5HasOneKeepoutAndFourGroups)
{
    BoardLoader loaded(perfboard::test_boards::FindTestBoard("CM5_MINIMA_3").path);
    const auto built = BuildModel(loaded.GetBoard());
    const perfboard::model::Design& design = built.model.GetDesignConst();
    ASSERT_EQ(design.ruleAreas.size(), 1U);
    const perfboard::model::RuleArea& area = design.ruleAreas[0];
    EXPECT_FALSE(area.isPlacementArea);
    EXPECT_FALSE(area.isNamed);
    EXPECT_EQ(area.name, "area-1");
    EXPECT_TRUE(area.noTracks);
    EXPECT_TRUE(area.parts.empty());
    ASSERT_EQ(design.groups.size(), 4U);
    EXPECT_EQ(std::ranges::count_if(design.groups, &perfboard::model::Group::isNamed), 2);
    EXPECT_GT(std::ranges::count_if(design.groups, [](const auto& g) { return !g.parts.empty(); }), 0);
}

// M4-T11: no two parts share a name on any core, extended or edge board (repeated refdes get one each).
TEST(ModelBuilderNamesTest, NoNameRepeatsOnAnyBoard)
{
    for (const TestBoard& board : perfboard::test_boards::LoadTestBoards({"core", "extended", "edge"})) {
        SCOPED_TRACE(board.name);
        BoardLoader loaded(board.path);
        const auto built = BuildModel(loaded.GetBoard());
        const std::vector<std::string>& names = built.model.GetDesignConst().partNames;
        const std::vector<std::string>& refdes = built.model.GetDesignConst().partRefdes;
        EXPECT_EQ(std::set<std::string>(names.begin(), names.end()).size(), names.size());
        const auto renamed = static_cast<std::size_t>(std::ranges::count_if(
            names, [](const std::string& n) { return n.find('@') != std::string::npos; }));
        std::cout << "[ names ] " << board.name << ": " << names.size() << " parts, "
                  << std::set<std::string>(refdes.begin(), refdes.end()).size() << " distinct refdes, "
                  << renamed << " named with '@'\n";
    }
}

// RefreshParts refuses an ID the model doesn't have.
TEST(ModelBuilderEdgeTest, RefreshingAnUnknownPartIsNotFound)
{
    BoardLoader loaded(perfboard::test_boards::FindTestBoard("ecc83-pp").path);
    perfboard::model::Board model = BuildModel(loaded.GetBoard()).model;
    const std::vector<std::string> unknown{"00000000-0000-0000-0000-00000000abcd"};
    try {
        RefreshParts(loaded.GetBoard(), model, unknown);
        ADD_FAILURE() << "no exception";
    } catch (const EngineException& error) {
        EXPECT_EQ(error.GetCode(), ErrorCode::k_NotFound);
    }
}

// The scaled-footprint board (written by KiCad's own `kicad-cli pcb upgrade`, then R1's scale set to 1.5):
// KiCad really applied the 1.5 scale and R2's 12.345° turn, which is off the 0.1° grid (KiCad keeps 10
// digits), so the model's exactness above covered both; the scaled courtyard comes back in the part's own
// frame exactly.
TEST(ModelBuilderEdgeTest, ScaleAndOddAnglesAreRead)
{
    BoardLoader loaded(perfboard::test_boards::FindTestBoard("scaled-footprint").path);
    const auto built = BuildModel(loaded.GetBoard());
    EXPECT_EQ(built.padMismatches, 0);
    const auto& refdes = built.model.GetDesignConst().partRefdes;
    const auto r1 = static_cast<std::uint32_t>(std::ranges::find(refdes, "R1") - refdes.begin());
    const auto r2 = static_cast<std::uint32_t>(std::ranges::find(refdes, "R2") - refdes.begin());
    ASSERT_LT(r1, refdes.size());
    ASSERT_LT(r2, refdes.size());
    EXPECT_EQ(built.model.GetExactPoseConst({r1}).scaleX, 1.5);
    EXPECT_EQ(built.model.GetExactPoseConst({r1}).scaleY, 1.5);
    EXPECT_EQ(built.model.GetExactPoseConst({r2}).angleDegrees, 12.345);
    EXPECT_TRUE(built.model.IsAngleOffGrid({r2}));
    EXPECT_FALSE(built.model.IsAngleOffGrid({r1}));
    EXPECT_FALSE(built.model.IsCourtyardEstimated({r1}));
    // KiCad's courtyard polygon sits 5 µm inside the drawn lines (footprint.cpp:4214-4225:
    // Inflate(-maxError), so touching courtyards are legal), and the model uses KiCad's polygon, as KiCad's
    // own DRC does. Drawn: ±1.5 x ±0.8 mm, scaled 1.5 → ±2.25 x ±1.2 mm; minus 5 µm → ±2.245 x ±1.195 mm;
    // back in the part's frame (÷ 1.5, rounded outwards) → ±1.496667 x ±0.796667 mm.
    EXPECT_EQ(built.model.GetLibCourtyard({r1}),
              (Box{Point{Nm(-1'496'667), Nm(-796'667)}, Point{Nm(1'496'667), Nm(796'667)}}));
    EXPECT_TRUE(built.model.IsCourtyardEstimated({r2})); // R2 has no courtyard: its pads' copper + 0.25 mm
    // R1's pad 1: lib (-0.8, 0) mm, scaled 1.5 → -1.2 mm from the anchor at (20, 20) mm.
    EXPECT_EQ(built.model.GetBoardPosition(built.model.GetFirstPad({r1})),
              (Point{Nm(18'800'000), Nm(20'000'000)}));
}

// Which nets have a copper zone (D1-T5): RoyalBlue54L has 4 pours and 263 teardrops (copper zones too, on 63
// nets); only the pours count.
TEST(ModelBuilderEdgeTest, OnlyRealPoursMarkANetAsHavingAZone)
{
    BoardLoader loaded(perfboard::test_boards::FindTestBoard("RoyalBlue54L-Feather").path);
    const auto built = BuildModel(loaded.GetBoard());
    const perfboard::model::Design& design = built.model.GetDesignConst();
    std::vector<std::string> nets;
    for (std::size_t n = 0; n < design.netNames.size(); ++n) {
        if (design.netHasZone[n] != 0) {
            nets.push_back(design.netNames[n]);
        }
    }
    EXPECT_EQ(nets, (std::vector<std::string>{"+BATT", "GND", "VDD", "VSYS"}));
}

// tinytapeout's J15 (a USB connector) draws the board's cut-out on Edge.Cuts: KiCad rebuilds the outline when
// it moves, and so does the model (BACKLOG B100). The move is the one in tinytapeout-demo.jsonl (B60).
TEST(ModelBuilderEdgeTest, MovingAPartWithEdgeCutsRebuildsTheOutline)
{
    BoardLoader loaded(perfboard::test_boards::FindTestBoard("tinytapeout-demo").path);
    BoardEditor editor(loaded.GetBoard());
    perfboard::model::Board model = BuildModel(loaded.GetBoard()).model;
    const std::uint64_t atLoad = Digest(model);
    const auto j15 = model.FindPartsByRefdes("J15");
    ASSERT_EQ(j15.size(), 1U);
    EXPECT_TRUE(model.HasEdgeCuts({j15.front()}));
    std::int64_t withEdgeCuts = 0;
    for (std::uint32_t p = 0; p < model.PartCount(); ++p) {
        withEdgeCuts += model.HasEdgeCuts({p}) ? 1 : 0;
    }
    RecordProperty("parts_with_edge_cuts", std::to_string(withEdgeCuts));
    const std::vector<std::vector<Point>> before(model.GetOutlineRings().begin(),
                                                 model.GetOutlineRings().end());

    PlacementChange change;
    change.footprintId = model.GetDesignConst().partIds[j15.front()];
    change.anchor = PointNm{Nm(85'250'000), Nm(55'500'000)};
    change.angle = Ddeg(1800);
    const CommitResult commit = editor.ApplyPlacements({change});
    RefreshParts(loaded.GetBoard(), model, IdsOf(commit.after));
    EXPECT_EQ(Digest(model), Digest(BuildModel(loaded.GetBoard()).model));
    const std::vector<std::vector<Point>> after(model.GetOutlineRings().begin(),
                                                model.GetOutlineRings().end());
    EXPECT_NE(after, before); // the cut-out moved with it
    const CommitResult back = editor.RestorePlacements(commit.undo);
    RefreshParts(loaded.GetBoard(), model, IdsOf(back.after));
    EXPECT_EQ(Digest(model), atLoad);
}

// A board with no closed outline (the small board with its Edge.Cuts rectangle taken out, in a temporary
// copy): the model says so, and nothing breaks.
TEST(ModelBuilderEdgeTest, ABoardWithNoOutlineHasNoOutlineBox)
{
    const std::filesystem::path source = perfboard::test_boards::FindTestBoard("embedded-fonts").path;
    const std::ifstream in(source);
    std::ostringstream read;
    read << in.rdbuf();
    std::string text = read.str();
    const std::size_t start = text.find("\t(gr_rect");
    ASSERT_NE(start, std::string::npos);
    const std::size_t end = text.find("\n\t)\n", start);
    ASSERT_NE(end, std::string::npos);
    text.erase(start, end + 4 - start);
    ASSERT_EQ(text.find("(layer \"Edge.Cuts\")"), std::string::npos);
    const std::filesystem::path folder = std::filesystem::temp_directory_path() / "perfboard-no-outline";
    std::filesystem::create_directories(folder);
    const std::filesystem::path copy = folder / "no-outline.kicad_pcb";
    std::ofstream(copy) << text;
    {
        BoardLoader loaded(copy);
        const auto built = BuildModel(loaded.GetBoard());
        EXPECT_FALSE(built.model.GetOutlineBox().has_value());
        EXPECT_TRUE(built.model.GetOutlineRings().empty());
        EXPECT_EQ(built.padMismatches, 0);
        EXPECT_EQ(built.model.PartCount(), 2U);
    }
    std::error_code ignored;
    std::filesystem::remove_all(folder, ignored);
}

} // namespace
