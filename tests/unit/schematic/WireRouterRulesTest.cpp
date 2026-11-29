// schematic WireRouter (M8b2-T5): each thing a wire may never do (T2.8 rules 3 to 6 on another net, rules 7
// to 9 on its own), as a case where the cheap path would do it and the router must go round, with the answer
// worked out by hand. Points are G(column, row); price = steps + 3 x bends + 16 x crossings; ties as
// WireRouterTest says.

#include "RouterTestSupport.hpp"
#include "perfboard/schematic/WireRouter.hpp"

#include <gtest/gtest.h>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::AddNet;
using test_support::Box;
using test_support::G;
using test_support::LonePin;
using test_support::Net;
using test_support::W;

using Wires = std::vector<WireNm>;

NetToRoute FacingPair()
{
    return Net("A",
               {LonePin("R1", G(10, 10), Direction::k_Right), LonePin("R2", G(30, 10), Direction::k_Left)});
}

RoutedNet RouteOne(RoutingGrid& grid, const NetToRoute& net)
{
    AddNet(grid, net);
    WireRouter router(test_support::k_startLimits);
    return router.RouteNet(grid, net);
}

// ---- Rules 3 to 6: another net ----

TEST(WireRouterRulesTest, NeverOverAnOpenPinsEnd)
{
    // An open pin's end at G(20, 10), on the straight line (16 steps, price 16). Round it over row 9 or under
    // row 11: 18 steps, 3 bends, 27 each (hugging the point with 4 bends is 30). Here the last bend is into
    // the goal itself: G(12, 9) going left and G(12, 11) going left (price 23, estimate 1) each put a goal
    // state on the queue at 27 with estimate 0, and of those two the one entered going up (way 1) has the
    // lower state number than the one entered going down (way 3). So: under, by row 11, dropping at
    // column 21.
    RoutingGrid grid(PageSize::k_A3);
    grid.AddConnectionPoint(G(20, 10), "");
    const RoutedNet routed = RouteOne(grid, FacingPair());
    const JoinAttempt& join = routed.attempts.at(0);
    EXPECT_FALSE(join.failure.has_value());
    EXPECT_EQ(join.price, 27);
    EXPECT_EQ(join.wires, (Wires{W(G(28, 10), G(21, 10)), W(G(21, 10), G(21, 11)), W(G(21, 11), G(12, 11)),
                                 W(G(12, 11), G(12, 10))}));
}

TEST(WireRouterRulesTest, NeverABendOnAnotherNetsWire)
{
    // X runs down column 12 from row 5 to row 15. R1's terminal is G(12, 16), out upward (pin G(12, 18)),
    // right under X's end. The cheap path, left along row 10 and down column 12, would bend on X's inner
    // point G(12, 10) and run along X: 22 steps, 1 bend, 25. Allowed: down at a column of 13 to 27, along row
    // 16 and into the terminal from the side: 22 steps, 2 bends, 28; the tie goes to column 13 (G(12, 16)
    // going left is first reached from the drop at column 13, price plus estimate 25 against 28).
    RoutingGrid grid(PageSize::k_A3);
    grid.AddWire("X", G(12, 5), G(12, 15));
    const NetToRoute net =
        Net("A", {LonePin("R1", G(12, 18), Direction::k_Up), LonePin("R2", G(30, 10), Direction::k_Left)});
    const RoutedNet routed = RouteOne(grid, net);
    const JoinAttempt& join = routed.attempts.at(0);
    EXPECT_FALSE(join.failure.has_value());
    EXPECT_EQ(join.price, 28);
    EXPECT_EQ(join.crossings, 0);
    EXPECT_EQ(join.wires, (Wires{W(G(28, 10), G(13, 10)), W(G(13, 10), G(13, 16)), W(G(13, 16), G(12, 16))}));
}

TEST(WireRouterRulesTest, NeverThroughAnotherNetsRoom)
{
    // Net Y's pin at G(20, 7) and its room's lane points G(20, 8) to G(20, 11), across the straight line.
    // Over the top is closed at row 7 (Y's pin end); over row 6: 24 steps, 33. Under row 12: 20 steps, 3
    // bends, 29, dropping at column 21.
    RoutingGrid grid(PageSize::k_A3);
    grid.AddConnectionPoint(G(20, 7), "Y");
    for (std::int64_t row = 8; row <= 11; ++row) {
        grid.Reserve(G(20, row), "Y");
    }
    const RoutedNet routed = RouteOne(grid, FacingPair());
    const JoinAttempt& join = routed.attempts.at(0);
    EXPECT_FALSE(join.failure.has_value());
    EXPECT_EQ(join.price, 29);
    EXPECT_EQ(join.wires, (Wires{W(G(28, 10), G(21, 10)), W(G(21, 10), G(21, 12)), W(G(21, 12), G(12, 12)),
                                 W(G(12, 12), G(12, 10))}));
}

TEST(WireRouterRulesTest, ALanePointBelongsToItsOwnPinUnderAnotherNetsLabel)
{
    // Net Y's label box covers columns 13 to 27, rows 9 to 11. Row 10 from column 13 to 27 is a lane of net
    // A's own room: open to A (A5: a lane point belongs to its own pin's room and to no other), so the
    // straight wire,
    // 16. Without the room, the first step out of R2's terminal is under Y's label: no way at all.
    RoutingGrid withRoom(PageSize::k_A3);
    withRoom.AddLabelBox(Box(G(13, 9), G(27, 11)), "Y");
    for (std::int64_t column = 13; column <= 27; ++column) {
        withRoom.Reserve(G(column, 10), "A");
    }
    const RoutedNet open = RouteOne(withRoom, FacingPair());
    EXPECT_FALSE(open.attempts.at(0).failure.has_value());
    EXPECT_EQ(open.attempts.at(0).price, 16);

    RoutingGrid withoutRoom(PageSize::k_A3);
    withoutRoom.AddLabelBox(Box(G(13, 9), G(27, 11)), "Y");
    const RoutedNet closed = RouteOne(withoutRoom, FacingPair());
    EXPECT_EQ(closed.attempts.at(0).failure, RouteFailure::k_NoPath);
    EXPECT_EQ(closed.attempts.at(0).visits, 1);
}

TEST(WireRouterRulesTest, NeverThroughTwoOtherNetsCrossing)
{
    // X (column 20, the whole height) and Z (row 10, columns 15 to 25) cross at G(20, 10): closed to a third
    // net. Z's ends G(15, 10) and G(25, 10) are on the line too, so the pair goes round Z (columns 15 to 25),
    // and it must cross X somewhere off row 10: under, at row 11, 18 steps, 3 bends, 1 crossing, 43.
    RoutingGrid grid(PageSize::k_A3);
    grid.AddWire("X", G(20, 0), G(20, 190));
    grid.AddWire("Z", G(15, 10), G(25, 10));
    const RoutedNet routed = RouteOne(grid, FacingPair());
    const JoinAttempt& join = routed.attempts.at(0);
    EXPECT_FALSE(join.failure.has_value());
    EXPECT_EQ(join.crossings, 1);
    EXPECT_EQ(join.price, 43);
    for (const WireNm& wire : join.wires) {
        EXPECT_FALSE(IsOnWire(wire, G(20, 10)));
    }
}

// ---- Rules 7 to 9: its own net ----

TEST(WireRouterRulesTest, NeverATeeOnAStub)
{
    // R1's stub runs down from its pin G(12, 4) to its terminal G(12, 8) (out downward). R2 at G(30, 6), out
    // to the left from G(28, 6). The cheap path is straight along row 6 to G(12, 6), a tee on R1's stub: 16.
    // A stub is closed but at its terminal, and the terminal can't be reached from behind (going down). So:
    // along row 6, down at column 13 (the tie, as in the box case), into the terminal from the side: 18
    // steps, 2 bends, 24.
    RoutingGrid grid(PageSize::k_A3);
    const NetToRoute net =
        Net("A", {LonePin("R1", G(12, 4), Direction::k_Down, 4), LonePin("R2", G(30, 6), Direction::k_Left)});
    const RoutedNet routed = RouteOne(grid, net);
    const JoinAttempt& join = routed.attempts.at(0);
    EXPECT_FALSE(join.failure.has_value());
    EXPECT_EQ(join.price, 24);
    EXPECT_EQ(join.wires, (Wires{W(G(28, 6), G(13, 6)), W(G(13, 6), G(13, 8)), W(G(13, 8), G(12, 8))}));
    EXPECT_TRUE(routed.wiring.junctions.empty());
}

TEST(WireRouterRulesTest, ATeeOnItsOwnWireOutsideARoomButNotInside)
{
    // R1's pin G(12, 2) has a plain wire down to G(12, 10) (its terminal, out downward); its room's lane
    // points are G(12, 2) to G(12, 8). R2 out to the left from G(28, 6): a tee at G(12, 6) (16) is in the
    // room: closed. The first tee outside the room is G(12, 9): along row 6, down at column 13, left into it
    // at right angles: 19 steps, 2 bends, 25 (the terminal from the side would be 26). One junction, at the
    // tee.
    RoutingGrid grid(PageSize::k_A3);
    NetPiece r1;
    r1.pins.push_back({PinRef{"R1", "1"}, G(12, 2)});
    r1.wires.push_back(W(G(12, 2), G(12, 10)));
    r1.terminals.push_back({G(12, 10), Direction::k_Down});
    for (std::int64_t row = 2; row <= 8; ++row) {
        grid.Reserve(G(12, row), "A");
    }
    const NetToRoute net = Net("A", {r1, LonePin("R2", G(30, 6), Direction::k_Left)});
    const RoutedNet routed = RouteOne(grid, net);
    const JoinAttempt& join = routed.attempts.at(0);
    EXPECT_FALSE(join.failure.has_value());
    EXPECT_EQ(join.price, 25);
    EXPECT_EQ(join.wires, (Wires{W(G(28, 6), G(13, 6)), W(G(13, 6), G(13, 9)), W(G(13, 9), G(12, 9))}));
    EXPECT_EQ(routed.wiring.junctions, (std::vector<PointNm>{G(12, 9)}));
}

TEST(WireRouterRulesTest, NeverThroughItsOwnPinEnd)
{
    // Three pieces in order: R1 (terminal G(12, 10), out right), R2 (pin G(20, 10), stub up to its terminal
    // G(20, 8)), R3 (terminal G(28, 10), out left). R2 joins first: up to row 7, left to column 12, down into
    // R1's terminal from the side: 12 steps, 2 bends, 18. R3's cheap path, straight to R2's pin end G(20, 10)
    // (a free wire end there, 8), is closed: every pin end is. Allowed: the bend G(20, 7) of R2's wire,
    // reached from the right: up at column 21, 11 steps, 2 bends, 17. The bend then has 3 exits and the one
    // junction.
    RoutingGrid grid(PageSize::k_A3);
    const NetToRoute net =
        Net("A", {LonePin("R1", G(10, 10), Direction::k_Right), LonePin("R2", G(20, 10), Direction::k_Up),
                  LonePin("R3", G(30, 10), Direction::k_Left)});
    const RoutedNet routed = RouteOne(grid, net);
    ASSERT_EQ(routed.attempts.size(), 2U);
    EXPECT_EQ(routed.attempts[0].price, 18);
    EXPECT_EQ(routed.attempts[0].wires,
              (Wires{W(G(20, 8), G(20, 7)), W(G(20, 7), G(12, 7)), W(G(12, 7), G(12, 10))}));
    const JoinAttempt& third = routed.attempts[1];
    EXPECT_FALSE(third.failure.has_value());
    EXPECT_EQ(third.price, 17);
    EXPECT_EQ(third.wires, (Wires{W(G(28, 10), G(21, 10)), W(G(21, 10), G(21, 7)), W(G(21, 7), G(20, 7))}));
    EXPECT_EQ(
        routed.wiring.wires,
        (Wires{W(G(12, 7), G(20, 7)), W(G(12, 7), G(12, 10)), W(G(20, 7), G(21, 7)), W(G(20, 7), G(20, 10)),
               W(G(21, 7), G(21, 10)), W(G(10, 10), G(12, 10)), W(G(21, 10), G(30, 10))}));
    EXPECT_EQ(routed.wiring.junctions, (std::vector<PointNm>{G(20, 7)}));
}

TEST(WireRouterRulesTest, NeverAFourthExit)
{
    // The tee case's three pieces, then R4 at G(20, 2), out downward from G(20, 4). Straight down onto the
    // junction G(20, 10) would make a fourth exit: closed. The nearest tees are G(19, 10) and G(21, 10), each
    // 7 steps and 2 bends, 13; both goal states come on the queue at 13 with estimate 0, and G(19, 10) has
    // the lower number.
    RoutingGrid grid(PageSize::k_A3);
    const NetToRoute net =
        Net("A", {LonePin("R1", G(10, 10), Direction::k_Right), LonePin("R2", G(30, 10), Direction::k_Left),
                  LonePin("R3", G(20, 18), Direction::k_Up), LonePin("R4", G(20, 2), Direction::k_Down)});
    const RoutedNet routed = RouteOne(grid, net);
    ASSERT_EQ(routed.attempts.size(), 3U);
    const JoinAttempt& fourth = routed.attempts[2];
    EXPECT_FALSE(fourth.failure.has_value());
    EXPECT_EQ(fourth.price, 13);
    EXPECT_EQ(fourth.wires, (Wires{W(G(20, 4), G(20, 9)), W(G(20, 9), G(19, 9)), W(G(19, 9), G(19, 10))}));
    EXPECT_EQ(routed.wiring.junctions, (std::vector<PointNm>{G(19, 10), G(20, 10)}));
    EXPECT_EQ(
        routed.wiring.wires,
        (Wires{W(G(20, 2), G(20, 9)), W(G(19, 9), G(20, 9)), W(G(19, 9), G(19, 10)), W(G(10, 10), G(19, 10)),
               W(G(19, 10), G(20, 10)), W(G(20, 10), G(30, 10)), W(G(20, 10), G(20, 18))}));
}

TEST(WireRouterRulesTest, NeverATerminalFromBehind)
{
    // R1's stub comes up from its pin G(12, 12) to G(12, 10), but its terminal there leaves to the right: so
    // "behind" is from the left. R2 at G(2, 10), out to the right from G(4, 10): straight into G(12, 10) from
    // the left (8) is from behind. From the front needs 4 bends; from above (the side): right to column 11,
    // up 1, right 1, down 1: 10 steps, 3 bends, 19 (the climb at column 11, by the tie).
    RoutingGrid grid(PageSize::k_A3);
    NetPiece r1;
    r1.pins.push_back({PinRef{"R1", "1"}, G(12, 12)});
    r1.stubs.push_back(W(G(12, 12), G(12, 10)));
    r1.terminals.push_back({G(12, 10), Direction::k_Right});
    const NetToRoute net = Net("A", {r1, LonePin("R2", G(2, 10), Direction::k_Right)});
    const RoutedNet routed = RouteOne(grid, net);
    const JoinAttempt& join = routed.attempts.at(0);
    EXPECT_FALSE(join.failure.has_value());
    EXPECT_EQ(join.price, 19);
    EXPECT_EQ(join.wires, (Wires{W(G(4, 10), G(11, 10)), W(G(11, 10), G(11, 9)), W(G(11, 9), G(12, 9)),
                                 W(G(12, 9), G(12, 10))}));
}

TEST(WireRouterRulesTest, AGoalCountsWhenTakenOffTheQueueNotWhenSeen)
{
    // Piece 0: R1 at G(16, 10), terminal G(14, 10) out to the left. Piece 1: R2's stub G(11, 3) to G(11, 5)
    // and a plain wire on to a free end G(11, 9); no terminal, so its own join finds no path (0 visits).
    // Piece 2: R3, out to the right from G(10, 10). The first goal it sees is R2's free end G(11, 9), from
    // G(11, 10) going up (4 + 1 = 5, seen on the 2nd visit); the cheapest is R1's terminal from the front,
    // straight, 4, taken on the 5th visit.
    RoutingGrid grid(PageSize::k_A3);
    NetPiece r2;
    r2.pins.push_back({PinRef{"R2", "1"}, G(11, 3)});
    r2.stubs.push_back(W(G(11, 3), G(11, 5)));
    r2.wires.push_back(W(G(11, 5), G(11, 9)));
    const NetToRoute net = Net(
        "A", {LonePin("R1", G(16, 10), Direction::k_Left), r2, LonePin("R3", G(8, 10), Direction::k_Right)});
    const RoutedNet routed = RouteOne(grid, net);
    ASSERT_EQ(routed.attempts.size(), 2U);
    EXPECT_EQ(routed.attempts[0].failure, RouteFailure::k_NoPath);
    EXPECT_EQ(routed.attempts[0].visits, 0);
    const JoinAttempt& join = routed.attempts[1];
    EXPECT_FALSE(join.failure.has_value());
    EXPECT_EQ(join.price, 4);
    EXPECT_EQ(join.visits, 5);
    EXPECT_EQ(join.joinedTo, 0);
    EXPECT_EQ(routed.pieces, (std::vector<std::vector<std::int32_t>>{{0, 2}, {1}}));
    EXPECT_EQ(routed.wiring.wires, (Wires{W(G(11, 3), G(11, 9)), W(G(8, 10), G(16, 10))}));
}

TEST(WireRouterRulesTest, AUsedTerminalIsNotAGoalAgain)
{
    // R1 and R2 join straight (R2's wire ends at R1's terminal G(12, 10), which is now used: a terminal takes
    // one wire end, rule 9). R3 at G(12, 16), out upward from G(12, 14): straight up into G(12, 10) would be
    // 4, a third exit on R1's stub end. Closed; the nearest tee is G(13, 10) on the drawn wire: 5 steps, 2
    // bends, 11, with the step right at row 13, 12 or 11. The tie: the goal state (G(13, 10), going up) is
    // first reached from G(13, 11) going right (price 7 + estimate 1 = 8), taken long before G(13, 11) going
    // up (10 + 1 = 11): so up 3, right 1, up 1. (G(11, 10) is R1's stub.)
    RoutingGrid grid(PageSize::k_A3);
    const NetToRoute net =
        Net("A", {LonePin("R1", G(10, 10), Direction::k_Right), LonePin("R2", G(30, 10), Direction::k_Left),
                  LonePin("R3", G(12, 16), Direction::k_Up)});
    const RoutedNet routed = RouteOne(grid, net);
    const JoinAttempt& third = routed.attempts.at(1);
    EXPECT_FALSE(third.failure.has_value());
    EXPECT_EQ(third.price, 11);
    EXPECT_EQ(third.wires,
              (Wires{W(G(12, 14), G(12, 11)), W(G(12, 11), G(13, 11)), W(G(13, 11), G(13, 10))}));
    EXPECT_EQ(routed.wiring.junctions, (std::vector<PointNm>{G(13, 10)}));
}

TEST(WireRouterRulesTest, APieceAfterTheOneSearchingIsNotAGoal)
{
    // Order R1, R2, R3. R3's stub comes down from G(20, 8) to its terminal G(20, 10), on R2's straight line.
    // R2 may only join pieces before it (R1): R3's points are closed to it, so it goes under them by row 11
    // (27, as round an open pin's end). Then R3 steps down once onto that wire: a tee, 1.
    RoutingGrid grid(PageSize::k_A3);
    const NetToRoute net =
        Net("A", {LonePin("R1", G(10, 10), Direction::k_Right), LonePin("R2", G(30, 10), Direction::k_Left),
                  LonePin("R3", G(20, 8), Direction::k_Down)});
    const RoutedNet routed = RouteOne(grid, net);
    ASSERT_EQ(routed.attempts.size(), 2U);
    EXPECT_EQ(routed.attempts[0].joinedTo, 0);
    EXPECT_EQ(routed.attempts[0].price, 27);
    EXPECT_EQ(routed.attempts[1].price, 1);
    EXPECT_EQ(routed.wiring.junctions, (std::vector<PointNm>{G(20, 11)}));
}

TEST(WireRouterRulesTest, NeverOnItsOwnPinEndAtAPlainWiresEnd)
{
    // R1's pin G(12, 2) is the free end of a plain wire (not a stub) down to its terminal G(12, 10). R2 out
    // to the left from G(28, 2): straight onto the pin end would be 16 (a free end with one exit, but a pin
    // end: closed). The nearest tee is G(12, 3): left to column 13 (the drop comes as late as it can, as in
    // the stub case), down 1, left 1: 17 steps, 2 bends, 23.
    RoutingGrid grid(PageSize::k_A3);
    NetPiece r1;
    r1.pins.push_back({PinRef{"R1", "1"}, G(12, 2)});
    r1.wires.push_back(W(G(12, 2), G(12, 10)));
    r1.terminals.push_back({G(12, 10), Direction::k_Down});
    const NetToRoute net = Net("A", {r1, LonePin("R2", G(30, 2), Direction::k_Left)});
    const RoutedNet routed = RouteOne(grid, net);
    const JoinAttempt& join = routed.attempts.at(0);
    EXPECT_FALSE(join.failure.has_value());
    EXPECT_EQ(join.price, 23);
    EXPECT_EQ(join.wires, (Wires{W(G(28, 2), G(13, 2)), W(G(13, 2), G(13, 3)), W(G(13, 3), G(12, 3))}));
    EXPECT_EQ(routed.wiring.junctions, (std::vector<PointNm>{G(12, 3)}));
}

// R3.1 at G(20, `pinRow`) facing up with a stub of 2, its room's lane points from its pin up to row `pinRow`
// - 8, reserved in the grid and handed to the router as the piece's room points.
NetPiece PieceWithRoom(const std::int64_t pinRow, RoutingGrid& grid)
{
    NetPiece r3 = LonePin("R3", G(20, pinRow), Direction::k_Up);
    for (std::int64_t row = pinRow; row >= pinRow - 8; --row) {
        r3.roomPoints.push_back(G(20, row));
        grid.Reserve(G(20, row), "A");
    }
    return r3;
}

TEST(WireRouterRulesTest, AnEarlierJoinLeavesALaterPiecesLaneFree)
{
    // The review's probe, with the lead's rule of 2026-11-22. R1 out right from G(12, 11), R2 out left from
    // G(28, 11), R3 at G(20, 14) facing up, its room G(20, 14) to G(20, 6). R2 joins first and may not cross
    // R3's lane at G(20, 11): under it by row 15 (over it by row 5 would be 28 steps, 37): down at column 21
    // (as late as it can), left to column 12, up into R1's terminal from the side: 24 steps, 3 bends, 33.
    // Then R3 steps up its own lane to G(20, 11) and right onto the bend G(21, 11) of R2's wire: 2 steps, 1
    // bend, 5; the bend gets its third exit and the junction. (Before the rule R2 ran straight across the
    // lane, and R3, whose one way out is up its lane onto a wire in a room, found no path.)
    RoutingGrid grid(PageSize::k_A3);
    const NetPiece r3 = PieceWithRoom(14, grid);
    const NetToRoute net = Net(
        "A", {LonePin("R1", G(10, 11), Direction::k_Right), LonePin("R2", G(30, 11), Direction::k_Left), r3});
    const RoutedNet routed = RouteOne(grid, net);
    ASSERT_EQ(routed.attempts.size(), 2U);
    EXPECT_EQ(routed.attempts[0].price, 33);
    EXPECT_EQ(routed.attempts[0].wires, (Wires{W(G(28, 11), G(21, 11)), W(G(21, 11), G(21, 15)),
                                               W(G(21, 15), G(12, 15)), W(G(12, 15), G(12, 11))}));
    const JoinAttempt& third = routed.attempts[1];
    EXPECT_FALSE(third.failure.has_value());
    EXPECT_EQ(third.price, 5);
    EXPECT_EQ(third.wires, (Wires{W(G(20, 12), G(20, 11)), W(G(20, 11), G(21, 11))}));
    EXPECT_EQ(routed.wiring.wires,
              (Wires{W(G(10, 11), G(12, 11)), W(G(12, 11), G(12, 15)), W(G(20, 11), G(21, 11)),
                     W(G(20, 11), G(20, 14)), W(G(21, 11), G(30, 11)), W(G(21, 11), G(21, 15)),
                     W(G(12, 15), G(21, 15))}));
    EXPECT_EQ(routed.wiring.junctions, (std::vector<PointNm>{G(21, 11)}));
}

TEST(WireRouterRulesTest, AJoinNeverCrossesALaterPiecesLaneEvenIfThatIsTheOnlyWay)
{
    // Walls fill columns 13 to 27 but for row 11 and column 20, so R2's only way to R1 runs along row 11
    // through G(20, 11). R3 (pin G(20, 16), facing up) has its lane on column 20 from row 16 to row 8: R2 may
    // not cross it. Its start leaves left into the corridor and can't turn back, so its search runs out of
    // states: no path. Then R3 climbs its own lane to row 11 and turns onto it. Without R3's room the same
    // join is the straight wire, 16.
    const auto addWalls = [](RoutingGrid& grid) {
        grid.AddWall(Box(G(13, 0), G(19, 10)));
        grid.AddWall(Box(G(21, 0), G(27, 10)));
        grid.AddWall(Box(G(13, 12), G(19, 190)));
        grid.AddWall(Box(G(21, 12), G(27, 190)));
    };
    RoutingGrid grid(PageSize::k_A3);
    addWalls(grid);
    const NetPiece r3 = PieceWithRoom(16, grid);
    const RoutedNet routed = RouteOne(grid, Net("A", {LonePin("R1", G(10, 11), Direction::k_Right),
                                                      LonePin("R2", G(30, 11), Direction::k_Left), r3}));
    const JoinAttempt& blocked = routed.attempts.at(0);
    EXPECT_EQ(blocked.failure, RouteFailure::k_NoPath);
    EXPECT_TRUE(blocked.wires.empty());
    const JoinAttempt& climbs = routed.attempts.at(1);
    EXPECT_FALSE(climbs.failure.has_value());
    // R3 joins R1, at R1's terminal (the end of its stub, G(12, 11)); R2 stays a piece of its own.
    EXPECT_EQ(climbs.joinedTo, 0);
    ASSERT_FALSE(climbs.wires.empty());
    EXPECT_EQ(climbs.wires.back().bNm, G(12, 11));
    EXPECT_EQ(routed.pieces, (std::vector<std::vector<std::int32_t>>{{0, 2}, {1}}));
    // No wire passes G(20, 11): it is an end (R3's wire turns there), never an inner point.
    for (const WireNm& wire : routed.wiring.wires) {
        EXPECT_TRUE(!IsOnWire(wire, G(20, 11)) || wire.aNm == G(20, 11) || wire.bNm == G(20, 11));
    }

    RoutingGrid open(PageSize::k_A3);
    addWalls(open);
    const RoutedNet straight = RouteOne(open, Net("A", {LonePin("R1", G(10, 11), Direction::k_Right),
                                                        LonePin("R2", G(30, 11), Direction::k_Left)}));
    EXPECT_EQ(straight.attempts.at(0).price, 16);
}

TEST(WireRouterRulesTest, EachUnitOfAPartIsASymbolOfItsOwn)
{
    // Two pins of U1, of its units A and B, end at one point with one stub: KiCad counts a wire end and two
    // symbols, 3 exits, a junction. With no unit given, the refdes stands for the symbol: one symbol, 2
    // exits.
    NetPiece piece;
    piece.pins = {{PinRef{"U1", "1"}, G(5, 5), "U1 unit A"}, {PinRef{"U1", "7"}, G(5, 5), "U1 unit B"}};
    piece.stubs = {W(G(5, 5), G(5, 7))};
    RoutingGrid grid(PageSize::k_A3);
    EXPECT_EQ(RouteOne(grid, Net("A", {piece})).wiring.junctions, (std::vector<PointNm>{G(5, 5)}));
    piece.pins[0].symbol.clear();
    piece.pins[1].symbol.clear();
    RoutingGrid same(PageSize::k_A3);
    EXPECT_TRUE(RouteOne(same, Net("A", {piece})).wiring.junctions.empty());
}

} // namespace
