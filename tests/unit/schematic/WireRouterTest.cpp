// schematic WireRouter (M8b2-T5): known answers, each worked out by hand from the lead's rules (T2.8 in
// docs/plan/milestones/M8b2-readable-drawing.md) before the code ran. Points are G(column, row) of the area;
// a price is steps x 1 + bends x 3 + crossings x 16. "From the front / side / behind" is said of a terminal's
// way out. Ties (T2.8 rule 12) are worked out where a case has them: the queue takes the lowest price plus
// estimate, then the lowest estimate, then the lowest state number (point index x 4 + way: right 0, up 1,
// left 2, down 3).

#include "perfboard/schematic/WireRouter.hpp"

#include "RouterTestSupport.hpp"

#include <cstdint>
#include <gtest/gtest.h>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::AddNet;
using test_support::Box;
using test_support::G;
using test_support::k_startLimits;
using test_support::LonePin;
using test_support::Net;
using test_support::W;

using Wires = std::vector<WireNm>;

// R1.1 at G(10, 10) with its stub to G(12, 10) (terminal out to the right), R2.1 at G(30, 10) with its stub
// to G(28, 10) (terminal out to the left): the pair most cases join.
NetToRoute FacingPair()
{
    return Net("A",
               {LonePin("R1", G(10, 10), Direction::k_Right), LonePin("R2", G(30, 10), Direction::k_Left)});
}

RoutedNet RouteOne(RoutingGrid& grid, const NetToRoute& net, const RouterLimits& limits = k_startLimits)
{
    AddNet(grid, net);
    WireRouter router(limits);
    return router.RouteNet(grid, net);
}

TEST(WireRouterTest, TwoTerminalsInLineGiveOneStraightWire)
{
    // R2 searches from G(28, 10) out to the left and reaches R1's terminal G(12, 10) from the front: 16
    // steps, no bend, price 16. The queue takes the start and the 16 points to the goal (each turn off the
    // line costs 4 more and never comes up): 17 visits. KiCad's form merges both stubs and the wire into one
    // wire.
    RoutingGrid grid(PageSize::k_A3);
    const RoutedNet routed = RouteOne(grid, FacingPair());
    ASSERT_EQ(routed.attempts.size(), 1U);
    const JoinAttempt& join = routed.attempts[0];
    EXPECT_FALSE(join.failure.has_value());
    EXPECT_EQ(join.piece, 1);
    EXPECT_EQ(join.joinedTo, 0);
    EXPECT_EQ(join.steps, 16);
    EXPECT_EQ(join.bends, 0);
    EXPECT_EQ(join.crossings, 0);
    EXPECT_EQ(join.price, 16);
    EXPECT_EQ(join.straightSteps, 16);
    EXPECT_EQ(join.visits, 17);
    EXPECT_EQ(join.wires, (Wires{W(G(28, 10), G(12, 10))}));
    EXPECT_EQ(routed.wiring.wires, (Wires{W(G(10, 10), G(30, 10))}));
    EXPECT_TRUE(routed.wiring.junctions.empty());
    EXPECT_EQ(routed.pieces, (std::vector<std::vector<std::int32_t>>{{0, 1}}));
    EXPECT_EQ(routed.joins, 1);
    EXPECT_EQ(routed.failedJoins, 0);
}

TEST(WireRouterTest, OneBend)
{
    // R2.1 at G(20, 18), stub up to G(20, 16). Its first step must be up; the one path with one bend runs up
    // to G(20, 10) and left into R1's terminal from the front: 6 + 8 steps, 1 bend, price 17. Any other way
    // has 2 bends or more. The bend G(20, 10) has 2 exits: no junction.
    RoutingGrid grid(PageSize::k_A3);
    const NetToRoute net =
        Net("A", {LonePin("R1", G(10, 10), Direction::k_Right), LonePin("R2", G(20, 18), Direction::k_Up)});
    const RoutedNet routed = RouteOne(grid, net);
    const JoinAttempt& join = routed.attempts.at(0);
    EXPECT_FALSE(join.failure.has_value());
    EXPECT_EQ(join.price, 17);
    EXPECT_EQ(join.bends, 1);
    EXPECT_EQ(join.wires, (Wires{W(G(20, 16), G(20, 10)), W(G(20, 10), G(12, 10))}));
    EXPECT_EQ(routed.wiring.wires, (Wires{W(G(10, 10), G(20, 10)), W(G(20, 10), G(20, 18))}));
    EXPECT_TRUE(routed.wiring.junctions.empty());
}

TEST(WireRouterTest, AroundABoxTheShortestWayByTheTieRule)
{
    // A wall over columns 18 to 22, rows 9 to 14, between the pair. Over the top (row 8): 20 steps, 3 bends,
    // price 29; under it (row 15): 26 steps, price 35. Over the top, the climb may be at any column from 27
    // down to 23, all at 29. The tie: G(22, 8) going left is first reached from the climb at column 23 (its
    // state has price plus estimate 23, against 26 for the run along row 8), so the wire climbs at column 23,
    // next to the wall. Then left along row 8 to column 12 and down into R1's terminal from the side (2 exits
    // there: no junction).
    RoutingGrid grid(PageSize::k_A3);
    grid.AddWall(Box(G(18, 9), G(22, 14)));
    const RoutedNet routed = RouteOne(grid, FacingPair());
    const JoinAttempt& join = routed.attempts.at(0);
    EXPECT_FALSE(join.failure.has_value());
    EXPECT_EQ(join.steps, 20);
    EXPECT_EQ(join.bends, 3);
    EXPECT_EQ(join.price, 29);
    EXPECT_EQ(join.wires, (Wires{W(G(28, 10), G(23, 10)), W(G(23, 10), G(23, 8)), W(G(23, 8), G(12, 8)),
                                 W(G(12, 8), G(12, 10))}));
    EXPECT_EQ(routed.wiring.wires,
              (Wires{W(G(12, 8), G(23, 8)), W(G(12, 8), G(12, 10)), W(G(23, 8), G(23, 10)),
                     W(G(10, 10), G(12, 10)), W(G(23, 10), G(30, 10))}));
    EXPECT_TRUE(routed.wiring.junctions.empty());
}

TEST(WireRouterTest, AThirdPieceMakesATeeAndOneJunction)
{
    // R1 and R2 join first (the straight wire of the first case). R3.1 at G(20, 18), stub up to G(20, 16): it
    // climbs 6 steps to G(20, 10), an inner point of the first join's wire, reached at right angles: a tee,
    // price
    // 6. The wire along row 10 is cut there, and the junction is the only one (3 exits).
    RoutingGrid grid(PageSize::k_A3);
    const NetToRoute net =
        Net("A", {LonePin("R1", G(10, 10), Direction::k_Right), LonePin("R2", G(30, 10), Direction::k_Left),
                  LonePin("R3", G(20, 18), Direction::k_Up)});
    const RoutedNet routed = RouteOne(grid, net);
    ASSERT_EQ(routed.attempts.size(), 2U);
    EXPECT_EQ(routed.attempts[0].price, 16);
    const JoinAttempt& tee = routed.attempts[1];
    EXPECT_FALSE(tee.failure.has_value());
    EXPECT_EQ(tee.price, 6);
    EXPECT_EQ(tee.joinedTo, 1); // the wire R2's join drew
    EXPECT_EQ(tee.wires, (Wires{W(G(20, 16), G(20, 10))}));
    EXPECT_EQ(routed.wiring.wires,
              (Wires{W(G(10, 10), G(20, 10)), W(G(20, 10), G(30, 10)), W(G(20, 10), G(20, 18))}));
    EXPECT_EQ(routed.wiring.junctions, (std::vector<PointNm>{G(20, 10)}));
    EXPECT_EQ(routed.pieces, (std::vector<std::vector<std::int32_t>>{{0, 1, 2}}));
}

TEST(WireRouterTest, AForcedCrossingIsStraightThroughAndPaysItsPrice)
{
    // Net X's wire runs down column 20 over the whole area (rows 0 to 190: no way round). The pair's wire
    // crosses it straight through at G(20, 10), an inner point of both: 16 steps + 16 = 32, 1 crossing, no
    // junction.
    RoutingGrid grid(PageSize::k_A3);
    grid.AddWire("X", G(20, 0), G(20, 190));
    const RoutedNet routed = RouteOne(grid, FacingPair());
    const JoinAttempt& join = routed.attempts.at(0);
    EXPECT_FALSE(join.failure.has_value());
    EXPECT_EQ(join.crossings, 1);
    EXPECT_EQ(join.price, 32);
    EXPECT_EQ(routed.wiring.wires, (Wires{W(G(10, 10), G(30, 10))}));
    EXPECT_TRUE(routed.wiring.junctions.empty());
}

TEST(WireRouterTest, ADetourCheaperThanACrossingIsTaken)
{
    // X runs from G(20, 9) to G(20, 11). Through it: 16 + 16 = 32. Round it over row 8 or under row 12: 20
    // steps, 3 bends, 29 either way. The goal's last two states: over the top, G(12, 9) going down (price 28,
    // estimate 1); under, G(12, 11) going up (the same). G(12, 9) has the lower state number, so it is taken
    // first and puts the goal G(12, 10) entered going down on the queue with estimate 0, which is taken
    // before G(12, 11). The climb is at column 21, next to X (as the box case). So: over the top.
    RoutingGrid grid(PageSize::k_A3);
    grid.AddWire("X", G(20, 9), G(20, 11));
    const RoutedNet routed = RouteOne(grid, FacingPair());
    const JoinAttempt& join = routed.attempts.at(0);
    EXPECT_FALSE(join.failure.has_value());
    EXPECT_EQ(join.crossings, 0);
    EXPECT_EQ(join.price, 29);
    EXPECT_EQ(join.wires, (Wires{W(G(28, 10), G(21, 10)), W(G(21, 10), G(21, 8)), W(G(21, 8), G(12, 8)),
                                 W(G(12, 8), G(12, 10))}));
}

TEST(WireRouterTest, ACrossingCheaperThanADetourIsTaken)
{
    // X runs from G(20, 5) to G(20, 15). Round it over row 4: 28 steps, 3 bends, 37; through it: 32.
    RoutingGrid grid(PageSize::k_A3);
    grid.AddWire("X", G(20, 5), G(20, 15));
    const RoutedNet routed = RouteOne(grid, FacingPair());
    const JoinAttempt& join = routed.attempts.at(0);
    EXPECT_FALSE(join.failure.has_value());
    EXPECT_EQ(join.crossings, 1);
    EXPECT_EQ(join.price, 32);
    EXPECT_EQ(routed.wiring.wires, (Wires{W(G(10, 10), G(30, 10))}));
}

TEST(WireRouterTest, AJoinOutsideAThreesAreaIsDrawnOnTheSheetsOwnPage)
{
    // B868: a sheet on A2 (441 x 281 points) is routed on A2's grid. The pair sits at rows 250 and columns
    // 330 to 350, past A3's last row (190) and column (310): on an A3 grid neither terminal has a point, and
    // nothing is joined; on A2's the pair joins as on A3 at G(10..30, 10): one straight wire of 16 steps.
    const NetToRoute far = Net(
        "A", {LonePin("R1", G(330, 250), Direction::k_Right), LonePin("R2", G(350, 250), Direction::k_Left)});
    RoutingGrid onA3(PageSize::k_A3);
    EXPECT_FALSE(onA3.IndexOf(G(330, 250)).has_value());
    EXPECT_EQ(RouteOne(onA3, far).joins, 0);
    RoutingGrid onA2(PageSize::k_A2);
    EXPECT_EQ(onA2.Columns(), 441);
    EXPECT_EQ(onA2.Rows(), 281);
    EXPECT_EQ(onA2.PointOf(onA2.IndexOf(G(440, 280)).value_or(-1)), G(440, 280));
    EXPECT_FALSE(onA2.IndexOf(G(441, 280)).has_value());
    const RoutedNet routed = RouteOne(onA2, far);
    ASSERT_EQ(routed.attempts.size(), 1U);
    EXPECT_FALSE(routed.attempts[0].failure.has_value());
    EXPECT_EQ(routed.attempts[0].steps, 16);
    EXPECT_EQ(routed.wiring.wires, (Wires{W(G(330, 250), G(350, 250))}));
}

// RoutingGrid::OpenWall (B919, its own test since M8b2-T8f, B929): it opens the one point it is given and
// nothing round it, leaves what else the point holds as it was, and does nothing for a point outside the area
// or off the grid.
TEST(WireRouterTest, OpenWallOpensOnePointAndNothingOutsideTheArea)
{
    RoutingGrid grid(PageSize::k_A3);
    grid.AddWall(Box(G(10, 10), G(12, 12)));
    grid.AddConnectionPoint(G(11, 11), "A");
    const RoutingGrid walled = grid;
    grid.OpenWall(G(11, 11));
    for (std::int64_t x = 9; x <= 13; ++x) {
        for (std::int64_t y = 9; y <= 13; ++y) {
            const std::int32_t index = grid.IndexOf(G(x, y)).value_or(-1);
            ASSERT_GE(index, 0);
            const bool isWall = x >= 10 && x <= 12 && y >= 10 && y <= 12 && (x != 11 || y != 11);
            EXPECT_EQ(grid.IsWall(index), isWall) << x << ", " << y;
            EXPECT_EQ(grid.ConnectionNet(index), walled.ConnectionNet(index)) << x << ", " << y;
        }
    }
    RoutingGrid outside = walled;
    outside.OpenWall(G(400, 10));                                   // past A3's last column
    outside.OpenWall(PointNm{G(11, 11).xNm + 1, G(11, 11).yNm});    // off the grid
    outside.OpenWall(PointNm{G(0, 0).xNm - k_gridNm, G(0, 0).yNm}); // before the area
    for (std::int32_t index = 0; index < outside.PointCount(); ++index) {
        EXPECT_EQ(outside.IsWall(index), walled.IsWall(index)) << outside.PointOf(index).xNm;
    }
}

} // namespace
