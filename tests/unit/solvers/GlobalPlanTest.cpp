// The global router, part 2 (M7-T10): GlobalRouter::Plan's rounds on small hand-made boards. Two nets that
// want one channel settle; a channel with nowhere else to go is reported over its room; nothing is allocated
// inside a round; the same plan twice; a wide net weighs more than one track.

#include "AllocationCounter.hpp"
#include "HandBoards.hpp"
#include "perfboard/model/BoardBuilder.hpp"
#include "perfboard/solvers/GlobalRouter.hpp"
#include "perfboard/solvers/RouteGrid.hpp"

#include <algorithm>
#include <cstdint>
#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using perfboard::core::Nm;
using namespace perfboard::model;
using namespace perfboard::solvers;
using perfboard::solvers::test::Mm;
using perfboard::solvers::test::MmBox;

// A 20 x 10 mm board (1.6 mm cells, rows 4.8..6.4 mm is row 3). Net 0 from (2, 5) to (18, 5), net 1 from
// (3.6, 5) to (16.4, 5): both want to run straight along row 3. A hole part at (10, 6) whose hole (9 x 1.2
// mm, grown by 0.2 mm: x 5.3..14.7, y 5.2..6.8) leaves row 3's edges from x 4.0 to 15.2 room for one track;
// it stops short of net 1's pads. `isWalled`: F.Cu keepouts above and below row 3 over x 6..14, so the row is
// the only way.
struct ChannelBoard
{
    bool isWalled = false;

    [[nodiscard]] Board Build() const
    {
        BoardBuilder builder({"N0", "N1"});
        builder.SetOutlineBox(MmBox(0, 0, 20, 10));
        if (isWalled) {
            for (const Box& box : {MmBox(6, -1, 14, 4.6), MmBox(6, 6.6, 14, 11)}) {
                RuleArea area;
                area.id = area.name = "wall-" + std::to_string(box.min.y.GetValue());
                area.layers = {"F.Cu"};
                area.outlines = {{box.min, {box.max.x, box.min.y}, box.max, {box.min.x, box.max.y}}};
                area.box = box;
                area.noTracks = true;
                builder.AddRuleArea(area);
            }
        }
        const std::vector<std::pair<double, std::uint32_t>> pads{{2.0, 0}, {18.0, 0}, {3.6, 1}, {16.4, 1}};
        for (std::size_t i = 0; i < pads.size(); ++i) {
            const PartIndex part = builder.AddPart(
                perfboard::solvers::test::Part("P" + std::to_string(i), pads[i].first, 5.0, 1, 1));
            builder.AddPad({part, Mm(0, 0), NetIndex{pads[i].second}, std::nullopt});
        }
        const PartIndex hole = builder.AddPart(perfboard::solvers::test::Part("H", 10, 6, 1, 1));
        PadInput pad{hole, Mm(0, 0), std::nullopt, std::nullopt};
        pad.libHole = MmBox(-4.5, -0.6, 4.5, 0.6);
        builder.AddPad(pad);
        return builder.Build();
    }
};

// F.Cu only, no vias; every net 0.2 mm wide with 0.2 mm clearance (a 0.4 mm pitch), net 0 `wideNm` wide.
RoutingFacts Facts(const Board& board, const std::int64_t wideNm = 200'000)
{
    RoutingFacts facts;
    facts.padLibCopper.assign(board.PadCount(), MmBox(-0.1, -0.1, 0.1, 0.1));
    facts.padCopperLayers.assign(board.PadCount(), 0b1);
    facts.copperLayers = {{0, "F.Cu", false}, {2, "B.Cu", false}};
    facts.minimums.clearance = Nm(200'000);
    facts.minimums.trackWidth = Nm(200'000);
    NetSizes sizes;
    sizes.trackWidth = Nm(200'000);
    sizes.clearance = Nm(200'000);
    sizes.viaDiameter = Nm(600'000);
    sizes.viaDrill = Nm(300'000);
    facts.netSizes.assign(board.NetCount() * 2, sizes);
    facts.netSizes[0].trackWidth = facts.netSizes[1].trackWidth = Nm(wideNm);
    facts.netTrackLayers.assign(board.NetCount(), 0b1);
    facts.netCanHaveVias.assign(board.NetCount(), 0);
    return facts;
}

// The rounds' mechanics, on the grid's whole room and with steps the same both ways (M7-T11's room share and
// the layers' directions have their own tests).
constexpr PathCosts k_wholeRoom{.across = 100, .roomSharePercent = 100};

// Net 0's and net 1's connections.
std::vector<Connection> BothNets()
{
    return {{NetIndex{0}, PadIndex{0}, PadIndex{1}}, {NetIndex{1}, PadIndex{2}, PadIndex{3}}};
}

std::size_t RowsUsed(const GlobalPath& path, const RouteGrid& grid)
{
    std::vector<bool> rows(static_cast<std::size_t>(grid.GetRows()), false);
    for (const GridStep& step : path.steps) {
        rows[step.cell / static_cast<std::uint32_t>(grid.GetColumns())] = true;
    }
    return static_cast<std::size_t>(std::ranges::count(rows, true));
}

// Net 0 may also use B.Cu, by vias: the only net with another way through the walled channel.
RoutingFacts Net0MayGoUnder(const Board& board)
{
    RoutingFacts facts = Facts(board);
    facts.netTrackLayers[0] = 0b101;
    facts.netCanHaveVias[0] = 1;
    return facts;
}

// The walled channel has room for one track. Round 1: net 0 takes it, then net 1, with no other way, crowds
// it. Round 2: crowding costs more, so net 0 goes under by two vias and net 1 keeps the channel.
TEST(GlobalPlanTest, TwoNetsThatWantOneChannelSettle)
{
    const Board board = ChannelBoard{.isWalled = true}.Build();
    const RoutingFacts facts = Net0MayGoUnder(board);
    const RouteGrid grid(board, facts);
    const std::uint32_t channel = grid.CellAt(Mm(8, 5));
    ASSERT_EQ(grid.GetRoomEast(channel, 0), 1); // the hole leaves row 3 one track
    GlobalRouter router(board, facts, grid, k_wholeRoom);
    const GlobalPlan plan = router.Plan(BothNets());
    EXPECT_EQ(plan.overflow, 0);
    EXPECT_EQ(plan.unrouted, 0);
    EXPECT_EQ(plan.rounds, 2);
    EXPECT_EQ(plan.usedEast[channel], 1);
    EXPECT_GT(plan.usedEast[grid.GetCellCount() + channel], 0); // net 0 under it, on B.Cu
    EXPECT_EQ(RowsUsed(plan.paths[1], grid), 1U);               // net 1 straight along row 3
    EXPECT_EQ(router.Plan(BothNets()), plan);                   // the same plan twice
    GlobalRouter fresh(board, facts, grid, k_wholeRoom);
    EXPECT_EQ(fresh.Plan(BothNets()), plan); // and from a new router
}

// Settling needs crowding to cost more each round. Going under costs net 0 two vias at 15,000 each: more than
// crossing the six edges net 1 crowds in round 2 (6 x 4,000 + its history) but less than in round 3
// (6 x 8,000 + more history). So it stays in round 2 and goes under in round 3; with a price that didn't rise
// it would never go.
TEST(GlobalPlanTest, CrowdingCostsMoreEachRound)
{
    const Board board = ChannelBoard{.isWalled = true}.Build();
    const RoutingFacts facts = Net0MayGoUnder(board);
    const RouteGrid grid(board, facts);
    GlobalRouter router(board, facts, grid, PathCosts{.via = 15'000, .across = 100, .roomSharePercent = 100});
    const GlobalPlan plan = router.Plan(BothNets());
    EXPECT_EQ(plan.rounds, 3);
    EXPECT_EQ(plan.overflow, 0);
}

TEST(GlobalPlanTest, AChannelWithNowhereElseToGoIsReportedOverItsRoom)
{
    const Board board = ChannelBoard{.isWalled = true}.Build();
    const RoutingFacts facts = Facts(board);
    const RouteGrid grid(board, facts);
    GlobalRouter router(board, facts, grid, k_wholeRoom);
    PlanOptions options;
    options.maxRounds = 5;
    const GlobalPlan plan = router.Plan(BothNets(), options);
    EXPECT_EQ(plan.rounds, 5);
    // Both cross the channel: net 1's 6 counted edges (its own two end cells' edges are free) carry 2 tracks
    // of room 1.
    EXPECT_EQ(plan.overflow, 6);
    EXPECT_EQ(plan.usedEast[grid.CellAt(Mm(8, 5))], 2);
    EXPECT_EQ(plan.unrouted, 0); // both have a path: the plan says where it is crowded
}

TEST(GlobalPlanTest, NothingIsAllocatedInsideARound)
{
    const Board board = ChannelBoard{.isWalled = true}.Build();
    const RoutingFacts facts = Net0MayGoUnder(board);
    const RouteGrid grid(board, facts);
    GlobalRouter router(board, facts, grid, k_wholeRoom);
    std::vector<std::int64_t> allocations;
    PlanOptions options;
    options.onRound = [&allocations](const std::int32_t /* round */, const bool isStarting) {
        if (isStarting) {
            perfboard::solvers::test::StartCountingAllocations();
        } else {
            allocations.push_back(perfboard::solvers::test::StopCountingAllocations());
        }
    };
    allocations.reserve(64);
    const GlobalPlan plan = router.Plan(BothNets(), options);
    ASSERT_EQ(allocations.size(), static_cast<std::size_t>(plan.rounds));
    EXPECT_GE(plan.rounds, 2);
    for (const std::int64_t count : allocations) {
        EXPECT_EQ(count, 0);
    }
    EXPECT_EQ(plan.grownPaths, 0);
}

// A path longer than the room it was given (a serpentine through five keepout bars: 68 steps against 56)
// still grows inside the round, and the plan counts it: the count is how a real board shows it.
TEST(GlobalPlanTest, APathThatOutgrowsItsRoomIsCounted)
{
    BoardBuilder builder({"N0"});
    builder.SetOutlineBox(MmBox(0, 0, 19.2, 19.2));
    for (int bar = 0; bar < 5; ++bar) {
        const double top = (1.6 * ((2 * bar) + 1)) + 0.3;
        const Box box = bar % 2 == 0 ? MmBox(-1, top, 15.6, top + 1) : MmBox(3.6, top, 20.2, top + 1);
        RuleArea area;
        area.id = area.name = "bar-" + std::to_string(bar);
        area.layers = {"F.Cu"};
        area.outlines = {{box.min, {box.max.x, box.min.y}, box.max, {box.min.x, box.max.y}}};
        area.box = box;
        area.noTracks = true;
        builder.AddRuleArea(area);
    }
    for (const double y : {0.8, 18.4}) {
        const PartIndex part =
            builder.AddPart(perfboard::solvers::test::Part("P" + std::to_string(y), 0.8, y, 1, 1));
        builder.AddPad({part, Mm(0, 0), NetIndex{0}, std::nullopt});
    }
    const Board board = builder.Build();
    const RoutingFacts facts = Facts(board);
    const RouteGrid grid(board, facts);
    GlobalRouter router(board, facts, grid, k_wholeRoom);
    std::int64_t allocations = 0;
    PlanOptions options;
    options.onRound = [&allocations](const std::int32_t /* round */, const bool isStarting) {
        if (isStarting) {
            perfboard::solvers::test::StartCountingAllocations();
        } else {
            allocations += perfboard::solvers::test::StopCountingAllocations();
        }
    };
    const GlobalPlan plan =
        router.Plan(std::vector<Connection>{{NetIndex{0}, PadIndex{0}, PadIndex{1}}}, options);
    ASSERT_EQ(plan.unrouted, 0);
    EXPECT_GT(plan.paths[0].steps.size(), 56U);
    EXPECT_EQ(plan.grownPaths, 1);
    EXPECT_GT(allocations, 0);
}

// Net 0 0.6 mm wide (a 0.8 mm pitch: two tracks of the usual 0.4 mm) counts as two tracks on its edges, so
// it keeps out of row 3, which has room for one, where the same net 0.2 mm wide runs straight.
TEST(GlobalPlanTest, AWideNetWeighsMoreThanOneTrack)
{
    const Board board = ChannelBoard{}.Build();
    const std::vector<Connection> net0{BothNets().front()};
    const auto plan = [&board, &net0](const RoutingFacts& facts) {
        const RouteGrid grid(board, facts);
        GlobalRouter router(board, facts, grid, k_wholeRoom);
        return std::pair{router.Plan(net0), RouteGrid(board, facts)};
    };
    const auto [thin, thinGrid] = plan(Facts(board));
    EXPECT_EQ(RowsUsed(thin.paths[0], thinGrid), 1U); // straight along row 3
    const auto [wide, wideGrid] = plan(Facts(board, 600'000));
    EXPECT_EQ(wide.overflow, 0);
    EXPECT_GT(RowsUsed(wide.paths[0], wideGrid), 1U); // round row 3's one track
    std::int32_t most = 0;
    for (const std::int32_t used : wide.usedEast) {
        most = std::max(most, used);
    }
    EXPECT_EQ(most, 2);
}

// M7-T11: the plan fills only a share of an edge's room, rounded down. Row 3 by the hole has room for one
// track: with the whole room net 0 runs straight along it; with the default share (50 %) it counts none, so
// net 0 goes round on another row, where room for four counts two.
TEST(GlobalPlanTest, ThePlanFillsAShareOfTheRoom)
{
    const Board board = ChannelBoard{}.Build();
    const RoutingFacts facts = Facts(board);
    const RouteGrid grid(board, facts);
    GlobalRouter whole(board, facts, grid, k_wholeRoom);
    const std::optional<GlobalPath> straight = whole.RouteOne(BothNets().front());
    ASSERT_TRUE(straight.has_value());
    EXPECT_EQ(RowsUsed(straight.value_or(GlobalPath{}), grid), 1U);
    GlobalRouter shared(board, facts, grid, PathCosts{.across = 100});
    const std::optional<GlobalPath> round = shared.RouteOne(BothNets().front());
    ASSERT_TRUE(round.has_value());
    EXPECT_GT(RowsUsed(round.value_or(GlobalPath{}), grid), 1U);
}

// M7-T11: whether the layers leave a connection a way at all (walls aside).
TEST(GlobalPlanTest, IsLayerRoutableReadsThePadsTheNetAndTheJob)
{
    const Board board = ChannelBoard{}.Build();
    RoutingFacts facts = Facts(board);
    facts.netTrackLayers = {0b101, 0b101};
    facts.netCanHaveVias = {1, 0};
    facts.padCopperLayers = {0b001, 0b100, 0b001, 0b100, 0b101}; // each net from F.Cu to B.Cu; the hole
    const RouteGrid grid(board, facts);
    const GlobalRouter router(board, facts, grid, k_wholeRoom);
    const std::vector<Connection> both = BothNets();
    EXPECT_TRUE(router.IsLayerRoutable(both[0]));         // by a via
    EXPECT_FALSE(router.IsLayerRoutable(both[1]));        // no via, no layer both pads share
    EXPECT_FALSE(router.IsLayerRoutable(both[0], 0b001)); // the job: F.Cu only, and the end pad is on B.Cu
    facts.netTrackLayers[0] = 0b001;                      // the board's rules close B.Cu to net 0
    const GlobalRouter closed(board, facts, grid, k_wholeRoom);
    EXPECT_FALSE(closed.IsLayerRoutable(both[0]));
}

} // namespace
