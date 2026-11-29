// The model's spanning-tree length per net against KiCad's ratsnest (M4-T8, exit check 5), on the core and
// edge boards. Only nets whose copper is pads alone: tracks, vias and zones join pads into islands the model
// doesn't know (no copper in the model yet, BACKLOG B56). A net that differs must have a reason KiCad's data
// shows: a pad offset (KiCad's ratsnest starts at the pad's copper centre, the model at its anchor), pads
// touching (KiCad joins them, so it draws fewer lines) or pads without copper (the ratsnest leaves them out).
// Each differing net is printed for the T8 notes.
//
// License: GPL-3.0-or-later (links KiCad).

#include "TestBoards.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/ModelBuilder.hpp"
#include "perfboard/model/Wirelength.hpp"

#include <algorithm>
#include <cstdint>
#include <gtest/gtest.h>
#include <iostream>
#include <string>
#include <vector>

namespace {

using perfboard::kicad::BoardInspector;
using perfboard::kicad::BoardLoader;
using perfboard::test_boards::TestBoard;
using namespace perfboard::model;

class WirelengthCheckTest : public ::testing::TestWithParam<TestBoard>
{
};

// What in KiCad's data could make a pad-only net's length differ (every reason that applies), or "" if none.
std::string Reason(const BoardInspector::NetCopper& net, const std::size_t modelPads)
{
    std::string reasons;
    const auto add = [&reasons](const char* reason) {
        reasons += (reasons.empty() ? "" : ", ") + std::string(reason);
    };
    if (net.offsetPads > 0) {
        add("pad offset");
    }
    if (static_cast<std::size_t>(net.copperPads) != modelPads) {
        add("pads without copper");
    }
    if (net.copperPads > 0 && net.ratsnestEdges < net.copperPads - 1) {
        add("pads touch");
    }
    return reasons;
}

// Exit check 5.
TEST_P(WirelengthCheckTest, PadOnlyNetsHaveKicadsRatsnestLength)
{
    BoardLoader loaded(GetParam().path);
    const auto built = perfboard::kicad::BuildModel(loaded.GetBoard());
    ASSERT_EQ(built.netMismatches, 0);
    const Board& model = built.model;
    const std::vector<std::string>& names = model.GetDesignConst().netNames;
    std::int64_t padOnly = 0;
    std::int64_t equal = 0;
    std::int64_t differ = 0;
    for (const BoardInspector::NetCopper& net : BoardInspector(loaded.GetBoard()).ListNetCopper()) {
        if (net.tracks + net.vias + net.zones > 0) {
            continue;
        }
        ++padOnly;
        const auto found = std::ranges::lower_bound(names, net.name);
        ASSERT_TRUE(found != names.end() && *found == net.name) << net.name;
        const NetIndex index{static_cast<std::uint32_t>(found - names.begin())};
        std::vector<Point> points;
        for (const std::uint32_t pad : model.GetNetPads(index)) {
            points.push_back(model.GetBoardPosition({pad}));
        }
        const std::int64_t ours = SpanningTreeLength(points).GetValue();
        if (ours == net.ratsnestLengthNm) {
            ++equal;
            continue;
        }
        const std::string reason = Reason(net, points.size());
        std::cout << GetParam().name << " net '" << net.name << "': model " << ours << " nm, KiCad "
                  << net.ratsnestLengthNm << " nm, " << points.size()
                  << " pads: " << (reason.empty() ? "UNEXPLAINED" : reason) << "\n";
        ++differ;
    }
    // On the test boards every pad-only net is equal to the nanometre (exit check 5). A net that differs is
    // printed with the reasons KiCad's data shows; an extended board has one (M4-T8 notes).
    EXPECT_EQ(differ, 0);
    EXPECT_GT(equal, 0);
    RecordProperty("pad_only_nets", std::to_string(padOnly));
    RecordProperty("equal", std::to_string(equal));
    RecordProperty("differ", std::to_string(differ));
}

INSTANTIATE_TEST_SUITE_P(Corpus, WirelengthCheckTest,
                         ::testing::ValuesIn(perfboard::test_boards::LoadTestBoards({"core", "edge"})),
                         [](const ::testing::TestParamInfo<TestBoard>& board) { return board.param.name; });

} // namespace
