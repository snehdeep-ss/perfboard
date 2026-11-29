// The global router, part 1 (M7-T9): solvers::RouteGrid and GlobalRouter::RouteOne on small hand-made boards.
// The grid's cells and room from the rules (the lower median pitch, the 1-2 mm clamp, pads and holes grown by
// the minimum clearance, overlapping covers); walls (off the board, keepouts on their own layers, planes, a
// keepout narrower than a cell); the cheapest path, a via only where it's cheaper, a path's own pads free;
// the layers and vias a path may not use; the same path twice. M7-T11: the layers' preferred directions.

#include "perfboard/solvers/GlobalRouter.hpp"

#include "HandBoards.hpp"
#include "perfboard/model/BoardBuilder.hpp"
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

constexpr std::uint64_t k_front = 0b1;  // F.Cu
constexpr std::uint64_t k_back = 0b100; // B.Cu
constexpr std::uint64_t k_both = k_front | k_back;

// A keepout over x = x0..x1 mm and y = y0..y1 mm, on `layers` (KiCad's names).
RuleArea Keepout(const std::vector<std::string>& layers, const Box& box, const bool noTracks,
                 const bool noVias)
{
    RuleArea area;
    area.id = area.name = "keepout-" + std::to_string(box.min.x.GetValue());
    area.layers = layers;
    area.outlines = {{box.min, {box.max.x, box.min.y}, box.max, {box.min.x, box.max.y}}};
    area.box = box;
    area.noTracks = noTracks;
    area.noVias = noVias;
    return area;
}

// A 20 x 10 mm board with two pads of net 0 (A at x = 2 mm, B at x = 18 mm, both at y = 5 mm), keepouts and
// holes (no net, 1 mm square, at the given points).
struct TestBoard
{
    std::vector<RuleArea> keepouts;
    std::vector<Point> holes;

    [[nodiscard]] Board Build() const
    {
        BoardBuilder builder({"SIG"});
        builder.SetOutlineBox(MmBox(0, 0, 20, 10));
        for (const RuleArea& area : keepouts) {
            builder.AddRuleArea(area);
        }
        for (const auto& [name, x] : {std::pair{"A", 2.0}, std::pair{"B", 18.0}}) {
            const PartIndex part = builder.AddPart(perfboard::solvers::test::Part(name, x, 5.0, 1.0, 1.0));
            builder.AddPad({part, Mm(0, 0), NetIndex{0}, std::nullopt});
        }
        for (std::size_t i = 0; i < holes.size(); ++i) {
            PartInput part = perfboard::solvers::test::Part("H" + std::to_string(i), 0, 0, 1.0, 1.0);
            part.pose.anchor = holes[i];
            const PartIndex index = builder.AddPart(part);
            PadInput pad{index, Mm(0, 0), std::nullopt, std::nullopt};
            pad.libHole = MmBox(-0.5, -0.5, 0.5, 0.5);
            builder.AddPad(pad);
        }
        return builder.Build();
    }
};

// The routing facts for a test board: two layers, each pad 0.2 mm square; net 0 0.2 mm wide with 0.2 mm
// clearance (a 0.4 mm pitch, so 1.6 mm cells); every other net (holes) the same.
struct FactsRecipe
{
    std::uint64_t padLayers = k_front;
    std::uint64_t netLayers = k_both;
    bool canVia = true;
    bool isBackPlane = false;
    Nm minClearance = Nm(200'000);

    [[nodiscard]] RoutingFacts For(const Board& board) const
    {
        RoutingFacts facts;
        facts.padLibCopper.assign(board.PadCount(), MmBox(-0.1, -0.1, 0.1, 0.1));
        facts.padCopperLayers.assign(board.PadCount(), padLayers);
        facts.copperLayers = {{0, "F.Cu", false}, {2, "B.Cu", isBackPlane}};
        facts.minimums.clearance = minClearance;
        facts.minimums.trackWidth = Nm(200'000);
        NetSizes sizes;
        sizes.trackWidth = Nm(200'000);
        sizes.clearance = Nm(200'000);
        sizes.viaDiameter = Nm(600'000);
        sizes.viaDrill = Nm(300'000);
        facts.netSizes.assign(board.NetCount() * 2, sizes);
        facts.netTrackLayers.assign(board.NetCount(), netLayers & (isBackPlane ? k_front : k_both));
        facts.netCanHaveVias.assign(board.NetCount(), canVia ? 1 : 0);
        return facts;
    }
};

RoutingFacts Facts(const Board& board)
{
    return FactsRecipe{}.For(board);
}

const Connection k_aToB{NetIndex{0}, PadIndex{0}, PadIndex{1}};

std::size_t ViaCount(const GlobalPath& path)
{
    std::size_t vias = 0;
    for (std::size_t i = 1; i < path.steps.size(); ++i) {
        if (path.steps[i].layer != path.steps[i - 1].layer) {
            ++vias;
        }
    }
    return vias;
}

std::optional<GlobalPath> Route(const Board& board, const RoutingFacts& facts, const PathCosts& costs = {},
                                const std::uint64_t jobLayers = k_anyLayer)
{
    const RouteGrid grid(board, facts);
    GlobalRouter router(board, facts, grid, costs);
    return router.RouteOne(k_aToB, jobLayers);
}

// The cell size from nets of these pitches (each net two pads on one part, its width half the pitch).
Nm CellFor(const std::vector<double>& pitchesMm)
{
    std::vector<std::string> names;
    for (std::size_t i = 0; i < pitchesMm.size(); ++i) {
        names.push_back("N" + std::to_string(i));
    }
    BoardBuilder builder(names);
    builder.SetOutlineBox(MmBox(0, 0, 20, 10));
    for (std::uint32_t net = 0; net < pitchesMm.size(); ++net) {
        const auto part = perfboard::solvers::test::Part("P" + std::to_string(net), 2.0 + net, 5.0, 1.0, 1.0);
        static_cast<void>(perfboard::solvers::test::AddTwoPadPart(builder, part, net, net));
    }
    const Board board = builder.Build();
    RoutingFacts facts = Facts(board);
    for (std::uint32_t net = 0; net < pitchesMm.size(); ++net) {
        for (std::size_t layer = 0; layer < 2; ++layer) {
            NetSizes& sizes = facts.netSizes[(static_cast<std::size_t>(net) * 2) + layer];
            sizes.trackWidth = sizes.clearance = Nm(std::llround(pitchesMm[net] * 1e6 / 2));
        }
    }
    facts.minimums.trackWidth = facts.minimums.clearance = Nm(50'000);
    return RouteGrid(board, facts).GetCellNm();
}

TEST(RouteGridTest, CellsComeFromTheNetsLowerMedianPitchWithinOneToTwoMillimetres)
{
    EXPECT_EQ(CellFor({0.3, 0.4, 0.5}), Nm(1'600'000)); // the median 0.4: four tracks
    EXPECT_EQ(CellFor({0.3, 0.5}), Nm(1'200'000));      // the lower of the two middles
    EXPECT_EQ(CellFor({0.2}), Nm(1'000'000));           // 0.8 mm, kept at 1 mm
    EXPECT_EQ(CellFor({0.6}), Nm(2'000'000));           // 2.4 mm, kept at 2 mm
}

TEST(RouteGridTest, RoomIsTheStripsGapsInTracks)
{
    const Board board = TestBoard{}.Build();
    const RouteGrid grid(board, Facts(board));
    EXPECT_EQ(grid.GetPitchNm(), Nm(400'000));
    EXPECT_EQ(grid.GetCellNm(), Nm(1'600'000));
    EXPECT_EQ(grid.GetColumns(), 13); // 20 mm / 1.6 mm, rounded up
    EXPECT_EQ(grid.GetRows(), 7);
    const std::uint32_t empty = grid.CellAt(Mm(10, 1));
    EXPECT_EQ(grid.GetRoomEast(empty, 0), 4);
    EXPECT_EQ(grid.GetRoomSouth(empty, 1), 4);
    // Pad A made 1.4 x 0.2 mm, grown by the 0.2 mm clearance: x 1.1..2.9, y 4.7..5.3. The strip south of the
    // cell above A's (x 1.6..3.2) keeps 0.3 mm: no track; the strip east of the cell left of A's (y 4.8..6.4)
    // keeps 1.1 mm: two. Only on the pad's own layer.
    RoutingFacts wide = Facts(board);
    wide.padLibCopper[0] = MmBox(-0.7, -0.1, 0.7, 0.1);
    const RouteGrid crowded(board, wide);
    const std::uint32_t padCell = crowded.CellAt(Mm(2, 5));
    const auto columns = static_cast<std::uint32_t>(crowded.GetColumns());
    EXPECT_EQ(crowded.GetRoomSouth(padCell - columns, 0), 0);
    EXPECT_EQ(crowded.GetRoomEast(padCell - 1, 0), 2);
    EXPECT_EQ(crowded.GetRoomSouth(padCell - columns, 1), 4);
}

// Two 1 mm holes (x 10 and 10.6 mm, y 5 mm) grown by the minimum clearance 0.1 mm (not the net's 0.2 mm):
// x 9.4..11.2 together, y 4.4..5.6, on both layers.
TEST(RouteGridTest, HolesTakeRoomOnEveryLayerGrownByTheMinimumClearance)
{
    TestBoard recipe;
    recipe.holes = {Mm(10, 5), Mm(10.6, 5)};
    const Board board = recipe.Build();
    const RouteGrid grid(board, FactsRecipe{.minClearance = Nm(100'000)}.For(board));
    const auto at = [&grid](const std::int32_t column, const std::int32_t row) {
        return static_cast<std::uint32_t>((row * grid.GetColumns()) + column);
    };
    for (const std::size_t layer : {std::size_t{0}, std::size_t{1}}) {
        EXPECT_EQ(grid.GetRoomEast(at(5, 3), layer),
                  2); // y 4.8..6.4 keeps 5.6..6.4: two (a 0.2 mm growth: one)
        EXPECT_EQ(grid.GetRoomEast(at(5, 2), layer), 3);  // y 3.2..4.8 keeps 3.2..4.4: three
        EXPECT_EQ(grid.GetRoomSouth(at(6, 2), layer), 0); // x 9.6..11.2, covered by the two holes together
        EXPECT_EQ(grid.GetRoomSouth(at(5, 2), layer), 3); // x 8.0..9.6 keeps 8.0..9.4: three
    }
}

// M7b-T11 (the T11 rule, point 5): the board's own copper a route keeps takes room as a pad does, grown by
// half its width and the minimum clearance (0.2 mm): a 0.2 mm track on F.Cu at x 10 mm covers x 9.7..10.3 on
// F.Cu only; a 0.6 mm via at (4, 5) covers x 3.5..4.5, y 4.5..5.5 on both layers.
TEST(RouteGridTest, KeptCopperTakesRoomOnItsLayers)
{
    const Board board = TestBoard{}.Build();
    const RoutingFacts facts = Facts(board);
    SearchCopper track;
    track.net = NetIndex{0};
    track.a = Mm(10, 0.5);
    track.b = Mm(10, 9.5);
    track.widthNm = Nm(200'000);
    track.isLocked = true;
    SearchCopper via = track;
    via.kind = CopperKind::k_Via;
    via.a = Mm(4, 5);
    via.b = via.a;
    via.widthNm = Nm(600'000);
    via.drillNm = Nm(300'000);
    const std::vector<SearchCopper> fixed = {track, via};
    const RouteGrid empty(board, facts);
    const RouteGrid kept(board, facts, fixed);
    const auto at = [&kept](const std::int32_t column, const std::int32_t row) {
        return static_cast<std::uint32_t>((row * kept.GetColumns()) + column);
    };
    for (const std::size_t layer : {std::size_t{0}, std::size_t{1}}) {
        EXPECT_EQ(empty.GetRoomSouth(at(6, 2), layer), 4);
        EXPECT_EQ(empty.GetRoomSouth(at(2, 2), layer), 4);
        EXPECT_EQ(kept.GetRoomSouth(at(2, 2), layer), 0); // x 3.2..4.8 keeps 0.3 mm on each side of the via
    }
    EXPECT_EQ(kept.GetRoomSouth(at(6, 2), 0), 2); // x 9.6..11.2 keeps 9.6..9.7 (none) and 10.3..11.2 (two)
    EXPECT_EQ(kept.GetRoomSouth(at(6, 2), 1), 4); // the track is on F.Cu only
    EXPECT_FALSE(kept.IsWallSouth(at(6, 2), 0));  // room used, not a wall
}

TEST(RouteGridTest, WallsAreOffTheBoardKeepoutsOnTheirLayersAndPlanes)
{
    TestBoard recipe;
    recipe.keepouts = {Keepout({"F.Cu"}, MmBox(9, -1, 11, 11), true, false)};
    const Board board = recipe.Build();
    const RouteGrid grid(board, Facts(board));
    const std::uint32_t inWall = grid.CellAt(Mm(10, 5));
    EXPECT_TRUE(grid.IsBlocked(inWall, 0));
    EXPECT_FALSE(grid.IsBlocked(inWall, 1));     // only the keepout's own layer
    EXPECT_TRUE(grid.IsWallEast(inWall - 1, 0)); // its line at x 9 lies in the strip from x 8.8 to 10.4
    EXPECT_FALSE(grid.IsWallEast(inWall - 1, 1));
    const std::uint32_t viaSize = grid.GetViaSitesConst().GetSizeOf(NetIndex{0});
    EXPECT_TRUE(grid.GetViaSitesConst().HasSite(viaSize, inWall)); // it forbids tracks, not vias
    EXPECT_TRUE(grid.IsBlocked(grid.CellAt(Mm(20, 10)), 0));       // the last cell's centre is off the board
    const RouteGrid planes(board, FactsRecipe{.isBackPlane = true}.For(board));
    EXPECT_TRUE(planes.IsBlocked(planes.CellAt(Mm(4, 5)), 1));
    recipe.keepouts = {Keepout({"F.Cu", "B.Cu"}, MmBox(9, -1, 11, 11), false, true)};
    const Board noVias = recipe.Build();
    const RouteGrid viaWall(noVias, Facts(noVias));
    EXPECT_FALSE(viaWall.GetViaSitesConst().HasSite(viaSize, viaWall.CellAt(Mm(10, 5)))); // ViaSites' job
    EXPECT_FALSE(viaWall.IsBlocked(viaWall.CellAt(Mm(10, 5)), 0));
}

TEST(GlobalRouterTest, TheCheapestPathRunsStraightAlongOneLayer)
{
    const Board board = TestBoard{}.Build();
    const RoutingFacts facts = Facts(board);
    const RouteGrid grid(board, facts);
    GlobalRouter router(board, facts, grid);
    const std::optional<GlobalPath> path = router.RouteOne(k_aToB);
    ASSERT_TRUE(path.has_value());
    const GlobalPath& found = path.value_or(GlobalPath{});
    EXPECT_EQ(found.steps.front(), (GridStep{grid.CellAt(Mm(2, 5)), 0}));
    EXPECT_EQ(found.steps.back(), (GridStep{grid.CellAt(Mm(18, 5)), 0}));
    EXPECT_EQ(found.steps.size(), 11U); // columns 1 to 11
    EXPECT_EQ(found.cost, 1'000);       // 10 steps
    EXPECT_EQ(ViaCount(found), 0U);
    EXPECT_EQ(router.RouteOne(k_aToB), path); // the same path twice
}

// A path's own pads take no room from it: pad A covering its whole cell on F.Cu doesn't send it through vias.
TEST(GlobalRouterTest, APathsOwnPadsDontCostItRoom)
{
    const Board board = TestBoard{}.Build();
    RoutingFacts facts = Facts(board);
    facts.padLibCopper[0] = MmBox(-0.8, -0.8, 0.8, 0.8);
    const std::optional<GlobalPath> path = Route(board, facts);
    ASSERT_TRUE(path.has_value());
    EXPECT_EQ(path.value_or(GlobalPath{}).cost, 1'000);
    EXPECT_EQ(ViaCount(path.value_or(GlobalPath{})), 0U);
}

// A wall on F.Cu with a gap at the bottom (y 8..10): round the gap costs 4 more steps (400); two vias cost
// 1,800 at the default price (900 each), 300 at 150 each. The path takes the cheaper. (Steps cost the same
// both ways here: the layers' preferred directions are the next test's.)
TEST(GlobalRouterTest, AViaOnlyWhereItIsCheaper)
{
    TestBoard recipe;
    recipe.keepouts = {Keepout({"F.Cu"}, MmBox(9, -1, 11, 8), true, false)};
    const Board board = recipe.Build();
    const RoutingFacts facts = Facts(board); // both pads on F.Cu only
    const std::optional<GlobalPath> round = Route(board, facts, PathCosts{.across = 100});
    ASSERT_TRUE(round.has_value());
    EXPECT_EQ(ViaCount(round.value_or(GlobalPath{})), 0U);
    EXPECT_EQ(round.value_or(GlobalPath{}).cost, 1'400);
    const std::optional<GlobalPath> under = Route(board, facts, PathCosts{.via = 150, .across = 100});
    ASSERT_TRUE(under.has_value());
    EXPECT_EQ(ViaCount(under.value_or(GlobalPath{})), 2U);
    EXPECT_EQ(under.value_or(GlobalPath{}).cost, 1'300);
}

// M7-T11: F.Cu runs east-west and B.Cu north-south; a step across a layer's direction costs 300 (M7-T12).
// From the top left to the bottom right (11 steps east, 5 south, pads on both layers): on one layer 1,100 +
// 5 x 300 = 2,600; east on F.Cu, a via (900 since M7-T12i's tuning round, 300 before), south on B.Cu: 2,500.
// With steps the same both ways: one layer, 1,600.
TEST(GlobalRouterTest, APathThatTurnsChangesLayerToGoWithTheGrain)
{
    BoardBuilder builder({"SIG"});
    builder.SetOutlineBox(MmBox(0, 0, 20, 10));
    for (const auto& [name, at] : {std::pair{"A", Mm(1.5, 1.5)}, std::pair{"B", Mm(18.5, 8.5)}}) {
        PartInput part = perfboard::solvers::test::Part(name, 0, 0, 1.0, 1.0);
        part.pose.anchor = at;
        const PartIndex index = builder.AddPart(part);
        builder.AddPad({index, Mm(0, 0), NetIndex{0}, std::nullopt});
    }
    const Board board = builder.Build();
    const RoutingFacts facts = FactsRecipe{.padLayers = k_both}.For(board);
    const std::optional<GlobalPath> turned = Route(board, facts);
    ASSERT_TRUE(turned.has_value());
    EXPECT_EQ(ViaCount(turned.value_or(GlobalPath{})), 1U);
    EXPECT_EQ(turned.value_or(GlobalPath{}).cost, 2'500);
    const std::optional<GlobalPath> flat = Route(board, facts, PathCosts{.across = 100});
    ASSERT_TRUE(flat.has_value());
    EXPECT_EQ(ViaCount(flat.value_or(GlobalPath{})), 0U);
    EXPECT_EQ(flat.value_or(GlobalPath{}).cost, 1'600);
}

TEST(GlobalRouterTest, NoPathUsesALayerOrViaItMayNot)
{
    TestBoard recipe;
    recipe.keepouts = {Keepout({"F.Cu"}, MmBox(9, -1, 11, 11), true, false)};
    const Board board = recipe.Build();
    EXPECT_TRUE(Route(board, Facts(board)).has_value()); // the control: two vias under the wall
    EXPECT_FALSE(Route(board, FactsRecipe{.netLayers = k_front}.For(board)).has_value()); // net's B.Cu closed
    EXPECT_FALSE(Route(board, Facts(board), {}, k_front).has_value());                   // the job: F.Cu only
    EXPECT_FALSE(Route(board, FactsRecipe{.canVia = false}.For(board)).has_value());     // no vias
    EXPECT_FALSE(Route(board, FactsRecipe{.isBackPlane = true}.For(board)).has_value()); // B.Cu a plane
    EXPECT_FALSE(
        Route(board, FactsRecipe{.padLayers = k_back}.For(board), {}, k_front).has_value()); // pads off it
}

// A keepout only 1 mm wide (x 10.5..11.5 mm), between two cell centres (10.4 and 12.0 mm), still stops a path
// on its layer.
TEST(GlobalRouterTest, AKeepoutNarrowerThanACellStillStopsAPath)
{
    TestBoard recipe;
    recipe.keepouts = {Keepout({"F.Cu"}, MmBox(10.5, -1, 11.5, 11), true, false)};
    const Board board = recipe.Build();
    EXPECT_FALSE(Route(board, FactsRecipe{.netLayers = k_front}.For(board)).has_value());
}

// Vias are allowed only under a B.Cu keepout (x 9..11): a via there would land in a wall on B.Cu, so a path
// from F.Cu to B.Cu has nowhere to change layer.
TEST(GlobalRouterTest, AViaNeverLandsInAWall)
{
    TestBoard recipe;
    recipe.keepouts = {Keepout({"B.Cu"}, MmBox(9, -1, 11, 11), true, false),
                       Keepout({"F.Cu", "B.Cu"}, MmBox(-1, -1, 9, 11), false, true),
                       Keepout({"F.Cu", "B.Cu"}, MmBox(11, -1, 21, 11), false, true)};
    const Board board = recipe.Build();
    RoutingFacts facts = Facts(board);
    facts.padCopperLayers[1] = k_back; // pad B on B.Cu only
    EXPECT_FALSE(Route(board, facts).has_value());
}

// M7-T12f: a path pays PathCosts::tightPad to step into a cell that holds another net's tight pad (two pads
// of nets 1 and 2, 0.3 mm apart, on the straight line from A to B). With a high price it goes round them;
// with none it runs straight through.
TEST(GlobalRouterTest, APathGoesRoundAnotherNetsTightPadsWhenTheyCostMore)
{
    BoardBuilder builder({"N0", "N1", "N2"});
    builder.SetOutlineBox(MmBox(0, 0, 20, 10));
    const auto add = [&builder](const std::string& name, const NetIndex net, const double x) {
        const PartIndex part = builder.AddPart(perfboard::solvers::test::Part(name, x, 5.0, 0.4, 0.4));
        builder.AddPad({part, Mm(0, 0), net, std::nullopt});
    };
    add("A", NetIndex{0}, 2.0);
    add("B", NetIndex{0}, 18.0);
    add("T1", NetIndex{1}, 10.0);
    add("T2", NetIndex{2}, 10.5);
    const Board board = builder.Build();
    const RoutingFacts facts = FactsRecipe{.netLayers = k_front, .canVia = false}.For(board);
    const RouteGrid grid(board, facts);
    const std::uint32_t tightCell = grid.CellAt(Mm(10.0, 5.0));
    const auto crosses = [&](const PathCosts& costs) {
        GlobalRouter router(board, facts, grid, costs);
        EXPECT_EQ(router.GetTightPadsConst(), (std::vector<std::uint8_t>{0, 0, 1, 1}));
        const std::optional<GlobalPath> path = router.RouteOne(k_aToB);
        EXPECT_TRUE(path.has_value());
        const GlobalPath found = path.value_or(GlobalPath{});
        return std::ranges::any_of(found.steps,
                                   [tightCell](const GridStep& step) { return step.cell == tightCell; });
    };
    EXPECT_TRUE(crosses(PathCosts{.tightPad = 0}));
    EXPECT_FALSE(crosses(PathCosts{.tightPad = 5'000}));
}

// M7-T12f, at the default price (300): a field of other nets' tight pads three cells long on the straight
// line. Going round it costs two steps across F.Cu's grain (2 x 300) and running through it three cells (3 x
// 300), so the path goes round. (A single tight cell isn't worth going round at this price.)
TEST(GlobalRouterTest, APathGoesRoundAFieldOfTightPadsAtTheDefaultPrice)
{
    BoardBuilder builder({"N0", "N1", "N2"});
    builder.SetOutlineBox(MmBox(0, 0, 20, 10));
    const auto add = [&builder](const std::string& name, const NetIndex net, const double x) {
        const PartIndex part = builder.AddPart(perfboard::solvers::test::Part(name, x, 5.0, 0.4, 0.4));
        builder.AddPad({part, Mm(0, 0), net, std::nullopt});
    };
    add("A", NetIndex{0}, 2.0);
    add("B", NetIndex{0}, 18.0);
    for (const double x : {8.8, 10.4, 12.0}) { // the middles of three cells in a row
        add("T" + std::to_string(static_cast<int>(x * 10)), NetIndex{1}, x);
        add("U" + std::to_string(static_cast<int>(x * 10)), NetIndex{2}, x + 0.3);
    }
    const Board board = builder.Build();
    const RoutingFacts facts = FactsRecipe{.netLayers = k_front, .canVia = false}.For(board);
    const RouteGrid grid(board, facts);
    GlobalRouter router(board, facts, grid);
    const std::optional<GlobalPath> path = router.RouteOne(k_aToB);
    ASSERT_TRUE(path.has_value());
    const GlobalPath found = path.value_or(GlobalPath{});
    for (const double x : {8.8, 10.4, 12.0}) {
        const std::uint32_t tightCell = grid.CellAt(Mm(x, 5.0));
        EXPECT_FALSE(std::ranges::any_of(
            found.steps, [tightCell](const GridStep& step) { return step.cell == tightCell; }))
            << "the path runs through the tight cell at x " << x;
    }
}

} // namespace
