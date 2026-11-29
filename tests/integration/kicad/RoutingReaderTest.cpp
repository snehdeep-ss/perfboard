// The routing facts (M7-T7, kicad::ReadRouting) on all 15 corpus boards: each pad's copper layers and box are
// KiCad's (kicad::CheckPadRouting), the board's copper layers come in stack order by KiCad's names, and every
// net with a pad has, on every copper layer, the sizes DetailRouter draws with at that net's first pad. On
// the core boards, parts flipped, turned and put back give the same facts. The stress boards run with smoke,
// not in every test run (CMakeLists.txt), and so does a check that Jetson's own rules file counts.
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/RoutingReader.hpp"

#include "TestBoards.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardFingerprint.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/DetailRouter.hpp"
#include "perfboard/kicad/ModelBuilder.hpp"
#include "perfboard/kicad/ModelChecks.hpp"
#include "perfboard/kicad/TrackData.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <vector>

namespace {

using perfboard::kicad::BoardEditor;
using perfboard::kicad::BoardFingerprint;
using perfboard::kicad::BoardLoader;
using perfboard::kicad::CommitResult;
using perfboard::kicad::ComputeBoardFingerprint;
using perfboard::kicad::DetailRouter;
using perfboard::kicad::ExistingTracks;
using perfboard::kicad::FootprintSnapshot;
using perfboard::kicad::PlacementChange;
using perfboard::model::NetSizes;
using perfboard::model::RoutingFacts;
using perfboard::test_boards::TestBoard;

std::vector<std::string> IdsOf(const std::vector<FootprintSnapshot>& footprints)
{
    std::vector<std::string> ids;
    ids.reserve(footprints.size());
    for (const FootprintSnapshot& footprint : footprints) {
        ids.push_back(footprint.id);
    }
    return ids;
}

std::string Text(const NetSizes& sizes)
{
    return std::format("width {} clearance {} via {}/{}", sizes.trackWidth.GetValue(),
                       sizes.clearance.GetValue(), sizes.viaDiameter.GetValue(), sizes.viaDrill.GetValue());
}

class RoutingReaderTest : public ::testing::TestWithParam<TestBoard>
{
};

// The sizes DetailRouter starts a route of `net` with on `layer`: at the net's first pad PNS has an item for
// (as ReadRouting); nothing for a net with no such pad.
std::optional<NetSizes> DrawnSizes(DetailRouter& router, const perfboard::model::Board& model,
                                   const perfboard::model::NetIndex net, const std::int32_t layer)
{
    for (const std::uint32_t pad : model.GetNetPads(net)) {
        if (const std::optional<NetSizes> sizes = router.GetSizesAt({pad}, layer)) {
            return sizes;
        }
    }
    return std::nullopt;
}

TEST_P(RoutingReaderTest, PadsAreKicadsAndEachNetsSizesAreWhatLoomDrawsWith)
{
    BoardLoader loaded(GetParam().path);
    const perfboard::model::Board model = perfboard::kicad::BuildModel(loaded.GetBoard()).model;
    const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());

    const auto start = std::chrono::steady_clock::now();
    const RoutingFacts facts = perfboard::kicad::ReadRouting(loaded.GetBoard(), model);
    const double readMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    const auto pads = perfboard::kicad::CheckPadRouting(loaded.GetBoard(), model, facts);
    EXPECT_GT(pads.pads, 0);
    EXPECT_EQ(pads.layerMismatches, 0);
    EXPECT_EQ(pads.copperMismatches, 0);
    ASSERT_GE(facts.copperLayers.size(), 1U);
    EXPECT_EQ(facts.copperLayers.front().name, "F.Cu");
    for (const auto& layer : facts.copperLayers) {
        EXPECT_EQ(layer.name, perfboard::kicad::KicadLayerName(layer.number)); // KiCad's own name
    }
    EXPECT_EQ(perfboard::kicad::ReadRouting(loaded.GetBoard(), model), facts); // the same twice
    // M7-T8: no corpus board but layer-rules has a "disallow" rule (LayerLimitsTest), so each net may use
    // every open layer and have vias; nothing is skipped. custom-rules (M5-T8a) has one "disallow" rule, and
    // it names a place (no vias under R2's courtyard): named, not read.
    if (GetParam().name != "layerrules") {
        const std::uint64_t open = perfboard::model::OpenLayerMask(facts.copperLayers);
        EXPECT_TRUE(std::ranges::all_of(facts.netTrackLayers,
                                        [open](const std::uint64_t net) { return net == open; }));
        EXPECT_TRUE(
            std::ranges::all_of(facts.netCanHaveVias, [](const std::uint8_t vias) { return vias == 1; }));
        const std::vector<std::string> placeRules = GetParam().name == "customrules"
                                                        ? std::vector<std::string>{"no_vias_under_r2"}
                                                        : std::vector<std::string>{};
        EXPECT_EQ(facts.placeRules, placeRules);
        EXPECT_NE(facts.rulesFile, perfboard::model::RulesFile::k_Unreadable);
    }
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad) << "reading changed the board";

    DetailRouter router(loaded.GetBoard(), ExistingTracks::k_Clear);
    std::int64_t checked = 0;
    std::int64_t mismatches = 0;
    for (std::uint32_t net = 0; net < model.NetCount(); ++net) {
        for (std::size_t layer = 0; layer < facts.copperLayers.size(); ++layer) {
            const std::optional<NetSizes> drawn =
                DrawnSizes(router, model, perfboard::model::NetIndex{net}, facts.copperLayers[layer].number);
            if (!drawn) {
                break; // no pad Loom can start from: nothing to draw with
            }
            ++checked;
            const NetSizes& read = facts.SizesFor(perfboard::model::NetIndex{net}, layer);
            if (read != *drawn && ++mismatches <= 3) {
                ADD_FAILURE() << model.GetDesignConst().netNames[net] << " on "
                              << facts.copperLayers[layer].name << ": read " << Text(read) << ", drawn "
                              << Text(*drawn);
            }
        }
    }
    EXPECT_EQ(mismatches, 0);
    RecordProperty("pad_boxes_checked", std::to_string(pads.boxesChecked));
    RecordProperty("net_layers_checked", std::to_string(checked));
    RecordProperty("read_ms", std::format("{:.1f}", readMs));
}

// Every part flipped and turned by 33.3° in one commit, then put back: the same facts as at load. (At load a
// through-hole pad names all 32 copper layers; after a flip KiCad keeps only the board's.) While flipped, the
// pads still check against KiCad.
TEST_P(RoutingReaderTest, PartsFlippedAndPutBackGiveTheSameFacts)
{
    if (GetParam().tier != "core") {
        GTEST_SKIP() << "core boards only";
    }
    BoardLoader loaded(GetParam().path);
    BoardEditor editor(loaded.GetBoard());
    perfboard::model::Board model = perfboard::kicad::BuildModel(loaded.GetBoard()).model;
    const RoutingFacts atLoad = perfboard::kicad::ReadRouting(loaded.GetBoard(), model);
    std::vector<PlacementChange> changes;
    for (const auto& footprint : editor.ListFootprints()) {
        PlacementChange change;
        change.footprintId = footprint.id;
        change.isOnBottom = !footprint.placement.isOnBottom;
        change.rotateBy = perfboard::core::Ddeg(333);
        changes.push_back(change);
    }
    const CommitResult commit = editor.ApplyPlacements(changes);
    perfboard::kicad::RefreshParts(loaded.GetBoard(), model, IdsOf(commit.after));
    const RoutingFacts flipped = perfboard::kicad::ReadRouting(loaded.GetBoard(), model);
    const auto pads = perfboard::kicad::CheckPadRouting(loaded.GetBoard(), model, flipped);
    EXPECT_EQ(pads.layerMismatches, 0);
    EXPECT_EQ(pads.copperMismatches, 0);
    const CommitResult back = editor.RestorePlacements(commit.undo);
    perfboard::kicad::RefreshParts(loaded.GetBoard(), model, IdsOf(back.after));
    EXPECT_EQ(perfboard::kicad::ReadRouting(loaded.GetBoard(), model), atLoad);
}

// Risk 6 (custom rules count): Jetson's own rules file gives its 90 Ω pairs 0.17 mm on the outer layers and
// 0.125 mm on the inner ones ("90_ohm_outer", "90_ohm_inner"). If the rules file were not read, both sides of
// the test above would still agree; these numbers would not. Runs with smoke (CMakeLists.txt).
TEST(RoutingReaderRules, JetsonsOwnRulesGiveItsPairsTheirWidths)
{
    BoardLoader loaded(perfboard::test_boards::FindTestBoard("jetson-agx-thor-baseboard").path);
    const perfboard::model::Board model = perfboard::kicad::BuildModel(loaded.GetBoard()).model;
    const RoutingFacts facts = perfboard::kicad::ReadRouting(loaded.GetBoard(), model);
    const auto& names = model.GetDesignConst().netNames;
    const auto found = std::ranges::find(names, "/CSI/CAM1.CSI0_CLK+");
    ASSERT_NE(found, names.end());
    const perfboard::model::NetIndex net{static_cast<std::uint32_t>(found - names.begin())};
    for (std::size_t layer = 0; layer < facts.copperLayers.size(); ++layer) {
        const std::string& name = facts.copperLayers[layer].name;
        const bool isOuter = name == "F.Cu" || name == "B.Cu";
        EXPECT_EQ(facts.SizesFor(net, layer).trackWidth.GetValue(), isOuter ? 170'000 : 125'000) << name;
    }
}

INSTANTIATE_TEST_SUITE_P(Corpus, RoutingReaderTest,
                         ::testing::ValuesIn(perfboard::test_boards::LoadTestBoards({"core", "extended",
                                                                                     "stress", "edge"})),
                         [](const ::testing::TestParamInfo<TestBoard>& board) { return board.param.name; });

} // namespace
