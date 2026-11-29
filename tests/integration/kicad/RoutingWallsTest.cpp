// The walls (M7b-T7, kicad::ReadRoutingWalls) on all corpus boards: one wall for each solid and each pad's
// hole of KiCad's router's copy, each with its solid's box (an arc's chain: never smaller, at most 2 µm
// larger); and at sample points round every wall, our gap (solvers::GapNm) is never larger than KiCad's own
// shape's (so our wall is never smaller) and never more than 2 µm smaller (so it is at most 2 µm larger).
// Each board's counts by kind are printed. On One-Air-Max, the two drawn copper rectangles beside USB1 (net
// Net-(C1-Pad2)) are walls for other nets only. The stress boards run with smoke (CMakeLists.txt).
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/model/RoutingWalls.hpp"

#include "TestBoards.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/ModelBuilder.hpp"
#include "perfboard/kicad/RoutingReader.hpp"
#include "perfboard/kicad/RoutingWallsCheck.hpp"
#include "perfboard/kicad/RoutingWallsReader.hpp"
#include "perfboard/solvers/WallShapes.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace {

using perfboard::kicad::BoardLoader;
using perfboard::kicad::KicadWallView;
using perfboard::kicad::WallsReadCounts;
using perfboard::test_boards::TestBoard;
using namespace perfboard::model;
using perfboard::core::Nm;

constexpr std::int64_t k_limitNm = 2'000; // the rule's: at most 2 µm larger

class RoutingWallsTest : public ::testing::TestWithParam<TestBoard>
{
};

bool IsWithin(const Box& inner, const Box& outer, const std::int64_t byNm)
{
    return outer.min.x <= inner.min.x && outer.min.y <= inner.min.y && inner.max.x <= outer.max.x &&
           inner.max.y <= outer.max.y && (inner.min.x - outer.min.x).GetValue() <= byNm &&
           (inner.min.y - outer.min.y).GetValue() <= byNm && (outer.max.x - inner.max.x).GetValue() <= byNm &&
           (outer.max.y - inner.max.y).GetValue() <= byNm;
}

// The facts' copper layers a pad has (its mask is over KiCad's layer numbers), as bits over their indices.
std::uint64_t PadLayerIndices(const RoutingFacts& facts, const PadIndex pad)
{
    std::uint64_t layers = 0;
    for (std::size_t i = 0; i < facts.copperLayers.size(); ++i) {
        const auto number = static_cast<unsigned>(facts.copperLayers[i].number);
        layers |= ((facts.padCopperLayers[pad.value] >> number) & 1U) << i;
    }
    return layers;
}

// Every pad wall (copper or hole) has its pad's net; a pad's copper is only on the pad's layers; a hole is on
// every layer.
void ExpectPadWallsMatchTheirPads(const RoutingWalls& walls, const Board& model, const RoutingFacts& facts)
{
    const std::uint64_t all = (std::uint64_t{1} << facts.copperLayers.size()) - 1;
    std::int64_t padWalls = 0;
    for (std::size_t i = 0; i < walls.walls.size(); ++i) {
        const Wall& wall = walls.walls[i];
        if (wall.kind != WallKind::k_PadCopper && wall.kind != WallKind::k_Hole) {
            EXPECT_FALSE(wall.pad.has_value()) << "wall " << i;
            continue;
        }
        ASSERT_TRUE(wall.pad.has_value()) << "wall " << i;
        const PadIndex pad = wall.pad.value_or(PadIndex{});
        ++padWalls;
        EXPECT_EQ(wall.net, model.GetNet(pad)) << "wall " << i;
        if (wall.kind == WallKind::k_Hole) {
            EXPECT_EQ(wall.layers, all) << "wall " << i;
        } else {
            EXPECT_EQ(wall.layers & ~PadLayerIndices(facts, pad), 0U) << "wall " << i;
        }
    }
    EXPECT_GT(padWalls, 0);
}

TEST_P(RoutingWallsTest, EqualKicadsRouterInCountBoxAndShape)
{
    BoardLoader loaded(GetParam().path);
    const Board model = perfboard::kicad::BuildModel(loaded.GetBoard()).model;
    const RoutingFacts facts = perfboard::kicad::ReadRouting(loaded.GetBoard(), model);
    WallsReadCounts counts;
    const RoutingWalls walls = perfboard::kicad::ReadRoutingWalls(loaded.GetBoard(), model, facts, &counts);
    const std::vector<KicadWallView> views = perfboard::kicad::ViewWallsAsKicad(loaded.GetBoard(), 8);
    ASSERT_EQ(walls.walls.size(), static_cast<std::size_t>(counts.solids + counts.padHoles));
    ASSERT_EQ(walls.walls.size(), views.size());
    EXPECT_EQ(walls.keptAsBox, 0);
    ExpectPadWallsMatchTheirPads(walls, model, facts);
    std::map<std::string, std::int64_t> byLabel;
    std::map<std::string, std::int64_t> largestOverByLabel; // KiCad's gap minus ours, at worst
    std::int64_t samples = 0;
    for (std::size_t i = 0; i < walls.walls.size(); ++i) {
        const WallShape& shape = walls.walls[i].shape;
        const KicadWallView& view = views[i];
        ++byLabel[view.label];
        if (walls.walls[i].isFromArc) {
            EXPECT_TRUE(IsWithin(view.box, BoundsOf(shape), k_limitNm)) << "wall " << i << " " << view.label;
        } else {
            EXPECT_EQ(BoundsOf(shape), view.box) << "wall " << i << " " << view.label;
        }
        std::int64_t& largest = largestOverByLabel[view.label];
        for (const perfboard::kicad::KicadGapSample& sample : view.samples) {
            const std::int64_t ours = perfboard::solvers::GapNm(shape, sample.at, sample.at);
            ++samples;
            // KiCad rounds its own gap: 1 nm either way is its rounding.
            EXPECT_LE(ours, sample.gapNm + 1)
                << "smaller than KiCad's: wall " << i << " " << view.label << " at " << sample.at.x.GetValue()
                << ", " << sample.at.y.GetValue();
            EXPECT_GE(ours, sample.gapNm - k_limitNm) << "over 2 um larger: wall " << i << " " << view.label;
            largest = std::max(largest, sample.gapNm - ours);
        }
    }
    std::cout << "[walls] " << GetParam().name << ": " << walls.walls.size() << " walls (" << counts.solids
              << " solids, " << counts.padHoles << " pad holes; " << counts.viaHoles
              << " via holes left out), " << samples << " points;";
    for (const auto& [label, count] : byLabel) {
        std::cout << " " << label << " " << count << " (worst +" << largestOverByLabel[label] << " nm)";
    }
    std::cout << "\n";
}

INSTANTIATE_TEST_SUITE_P(Corpus, RoutingWallsTest,
                         ::testing::ValuesIn(perfboard::test_boards::LoadTestBoards({"core", "extended",
                                                                                     "stress", "edge"})),
                         [](const ::testing::TestParamInfo<TestBoard>& board) { return board.param.name; });

// Each kind of shape the task names is met on the corpus (core, extended and edge boards): round, oval, box,
// rounded box, polygon and custom pads, holes, text, drawn lines, polygons and arcs, keepouts, the edge.
// Never met on any corpus board, so carried over but not tested on a real board: barcodes, dimensions and
// filled drawn circles.
TEST(RoutingWallsKinds, EachShapeKindIsMetOnTheCorpus)
{
    std::map<std::string, std::int64_t> seen;
    for (const TestBoard& board : perfboard::test_boards::LoadTestBoards({"core", "extended", "edge"})) {
        BoardLoader loaded(board.path);
        for (const KicadWallView& view : perfboard::kicad::ViewWallsAsKicad(loaded.GetBoard(), 1)) {
            ++seen[view.label];
        }
    }
    for (const char* label :
         {"pad round", "pad oval", "pad box", "pad rounded box", "pad polygon", "pad custom", "hole", "text",
          "drawn line", "drawn polygon", "drawn arc", "keepout", "edge line", "edge arc"}) {
        EXPECT_GT(seen[label], 0) << label;
    }
    for (const char* label : {"barcode", "dimension", "drawn circle"}) {
        EXPECT_EQ(seen[label], 0) << label << ": now on the corpus; test it like the others";
    }
}

TEST(RoutingWallsDrawnCopper, OneAirMaxsRectanglesWallOtherNetsOnly)
{
    BoardLoader loaded(perfboard::test_boards::FindTestBoard("One-Air-Max").path);
    const Board model = perfboard::kicad::BuildModel(loaded.GetBoard()).model;
    const RoutingFacts facts = perfboard::kicad::ReadRouting(loaded.GetBoard(), model);
    const RoutingWalls walls = perfboard::kicad::ReadRoutingWalls(loaded.GetBoard(), model, facts);
    const std::vector<std::string>& names = model.GetDesignConst().netNames;
    const auto own = std::ranges::find(names, "Net-(C1-Pad2)");
    ASSERT_NE(own, names.end());
    const NetIndex ownNet{static_cast<std::uint32_t>(own - names.begin())};
    const NetIndex otherNet{ownNet.value == 0 ? 1U : 0U};
    std::vector<std::size_t> rectangles;
    for (std::size_t i = 0; i < walls.walls.size(); ++i) {
        const Wall& wall = walls.walls[i];
        if (wall.kind == WallKind::k_DrawnCopper && wall.net == ownNet &&
            wall.shape.kind == WallShapeKind::k_Polygon) {
            rectangles.push_back(i);
        }
    }
    ASSERT_EQ(rectangles.size(), 2U);
    // The T2 note's places: x 129.06-130.36 and 138.26-139.56 mm, y 115.97-122.27 mm, on F.Cu.
    const std::array<std::int64_t, 2> midXs{129'710'000, 138'910'000};
    for (std::size_t k = 0; k < 2; ++k) {
        const Wall& wall = walls.walls[rectangles.at(k)];
        EXPECT_EQ(wall.layers, 1U); // F.Cu
        const Box box = BoundsOf(wall.shape);
        EXPECT_LE(box.min.x.GetValue(), midXs.at(k));
        EXPECT_GE(box.max.x.GetValue(), midXs.at(k));
        const Point a{Nm(midXs.at(k)), Nm(118'000'000)};
        const Point b{Nm(midXs.at(k)), Nm(120'000'000)};
        const perfboard::solvers::WallPiece other{
            perfboard::solvers::PieceKind::k_Track, a, b, Nm(200'000), Nm(0), 0, otherNet};
        perfboard::solvers::WallPiece mine = other;
        mine.net = ownNet;
        EXPECT_TRUE(perfboard::solvers::CheckPiece(walls, rectangles.at(k), other, facts).has_value());
        EXPECT_FALSE(perfboard::solvers::CheckPiece(walls, rectangles.at(k), mine, facts).has_value());
    }
}

} // namespace
