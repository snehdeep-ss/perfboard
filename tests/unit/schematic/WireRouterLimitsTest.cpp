// schematic WireRouter (M8b2-T5): each limit of T2.8 rule 13 at its edge on both sides, the visit limit, and
// the order rules (rule 14, W3). Points are G(column, row); price = steps + 3 x bends + 16 x crossings.

#include "RouterTestSupport.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/schematic/WireRouter.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <format>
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

RoutedNet RouteOne(RoutingGrid& grid, const NetToRoute& net, const RouterLimits& limits = k_startLimits)
{
    AddNet(grid, net);
    WireRouter router(limits);
    return router.RouteNet(grid, net);
}

// R1 out to the right from G(columnA, 10), R2 out to the left from G(columnB, 10): a straight join of
// columnB - columnA steps.
NetToRoute InLine(const std::int64_t columnA, const std::int64_t columnB)
{
    return Net("A", {LonePin("R1", G(columnA - 2, 10), Direction::k_Right),
                     LonePin("R2", G(columnB + 2, 10), Direction::k_Left)});
}

TEST(WireRouterLimitsTest, AWireOf120StepsIsDrawnAndOf121IsTooLong)
{
    // Straight: 120 steps (the detour limit, 2 x 120 + 12, does not bind).
    RoutingGrid at(PageSize::k_A3);
    const RoutedNet drawn = RouteOne(at, InLine(10, 130));
    EXPECT_FALSE(drawn.attempts.at(0).failure.has_value());
    EXPECT_EQ(drawn.attempts.at(0).steps, 120);

    RoutingGrid over(PageSize::k_A3);
    const RoutedNet failed = RouteOne(over, InLine(10, 131));
    EXPECT_EQ(failed.attempts.at(0).failure, RouteFailure::k_TooLong);
    EXPECT_EQ(failed.attempts.at(0).steps, 121);
    EXPECT_TRUE(failed.attempts.at(0).wires.empty());
    EXPECT_EQ(failed.pieces, (std::vector<std::vector<std::int32_t>>{{0}, {1}}));
    EXPECT_EQ(failed.failedJoins, 1);
}

TEST(WireRouterLimitsTest, TheDetourLimitAtItsEdge)
{
    // R1's terminal G(10, 10) out right, R2's G(14, 10) out left: 4 steps apart, so at most 2 x 4 + 12 = 20
    // steps. A wall down column 12 from row `top` to the bottom of the area: the wire climbs column 13 to row
    // top - 1, crosses, and comes down column 10 into R1's terminal from the side: 4 + 2 x (11 - top) steps.
    // top = 3: 20 steps, drawn; top = 2: 22, too long. (A path of 21 steps can't exist here: its steps and
    // the straight distance are both even.)
    const auto join = [](const std::int64_t top) {
        RoutingGrid grid(PageSize::k_A3);
        grid.AddWall(Box(G(12, top), G(12, 190)));
        return RouteOne(grid, InLine(10, 14)).attempts.at(0);
    };
    const JoinAttempt at = join(3);
    EXPECT_FALSE(at.failure.has_value());
    EXPECT_EQ(at.steps, 20);
    EXPECT_EQ(at.straightSteps, 4);
    const JoinAttempt over = join(2);
    EXPECT_EQ(over.failure, RouteFailure::k_TooLong);
    EXPECT_EQ(over.steps, 22);
}

TEST(WireRouterLimitsTest, TheDetourLimitIsMeasuredToTheGoalReached)
{
    // Piece 0: R1 far away, terminal G(40, 10) out left. Piece 1: R2's terminal G(10, 4) out downward, walled
    // in on every side it could be reached from (its own join: no way, 1 visit). Piece 2: R3 out right from
    // G(10, 10). It reaches R1 straight: 30 steps, straight distance 30, limit 72: drawn. Measured to the
    // nearer goal, R2's terminal (6 steps away, limit 24), or to the goals' box (0), it would be too long.
    RoutingGrid grid(PageSize::k_A3);
    grid.AddWall(Box(G(9, 5), G(11, 5)));
    grid.AddWall(Box(G(9, 3), G(9, 4)));
    grid.AddWall(Box(G(11, 3), G(11, 4)));
    const NetToRoute net =
        Net("A", {LonePin("R1", G(42, 10), Direction::k_Left), LonePin("R2", G(10, 2), Direction::k_Down),
                  LonePin("R3", G(8, 10), Direction::k_Right)});
    const RoutedNet routed = RouteOne(grid, net);
    ASSERT_EQ(routed.attempts.size(), 2U);
    EXPECT_EQ(routed.attempts[0].failure, RouteFailure::k_NoPath);
    EXPECT_EQ(routed.attempts[0].visits, 1);
    const JoinAttempt& join = routed.attempts[1];
    EXPECT_FALSE(join.failure.has_value());
    EXPECT_EQ(join.joinedTo, 0);
    EXPECT_EQ(join.steps, 30);
    EXPECT_EQ(join.straightSteps, 30);
}

TEST(WireRouterLimitsTest, ThreeCrossingsAreDrawnAndFourAreTooMany)
{
    // Wires of other nets down whole columns (no way round), between the terminals G(12, 10) and G(28, 10).
    const auto join = [](const std::vector<std::int64_t>& columns) {
        RoutingGrid grid(PageSize::k_A3);
        for (const std::int64_t column : columns) {
            grid.AddWire(std::format("X{}", column), G(column, 0), G(column, 190));
        }
        return RouteOne(grid, InLine(12, 28)).attempts.at(0);
    };
    const JoinAttempt three = join({14, 16, 18});
    EXPECT_FALSE(three.failure.has_value());
    EXPECT_EQ(three.crossings, 3);
    EXPECT_EQ(three.price, 16 + 3 * 16);
    const JoinAttempt four = join({14, 16, 18, 20});
    EXPECT_EQ(four.failure, RouteFailure::k_TooManyCrossings);
    EXPECT_EQ(four.crossings, 4);
    EXPECT_TRUE(four.wires.empty());
}

TEST(WireRouterLimitsTest, TheVisitLimitAtItsEdge)
{
    // The straight join of 16 steps takes 17 states off the queue (WireRouterTest): a limit of 17 draws it,
    // 16 stops it with 16 visits.
    RouterLimits limits = k_startLimits;
    limits.visitLimit = 17;
    RoutingGrid at(PageSize::k_A3);
    EXPECT_FALSE(RouteOne(at, InLine(12, 28), limits).attempts.at(0).failure.has_value());
    limits.visitLimit = 16;
    RoutingGrid over(PageSize::k_A3);
    const JoinAttempt stopped = RouteOne(over, InLine(12, 28), limits).attempts.at(0);
    EXPECT_EQ(stopped.failure, RouteFailure::k_VisitLimit);
    EXPECT_EQ(stopped.visits, 16);
}

TEST(WireRouterLimitsTest, ANetOverTheVisitLimitKeepsTwoPieces)
{
    // R1's terminal G(150, 100) is walled in; R2 searches the open page for it and stops at 40,000 visits
    // (the page has 237,604 states). The net stays in two pieces, each with its own label to come (rule 16).
    RoutingGrid grid(PageSize::k_A3);
    grid.AddWall(Box(G(149, 98), G(151, 98)));
    grid.AddWall(Box(G(149, 99), G(149, 100)));
    grid.AddWall(Box(G(151, 99), G(151, 100)));
    grid.AddWall(Box(G(149, 101), G(151, 101)));
    const NetToRoute net = Net(
        "A", {LonePin("R1", G(150, 98), Direction::k_Down, 2), LonePin("R2", G(20, 20), Direction::k_Right)});
    const RoutedNet routed = RouteOne(grid, net);
    const JoinAttempt& join = routed.attempts.at(0);
    EXPECT_EQ(join.failure, RouteFailure::k_VisitLimit);
    EXPECT_EQ(join.visits, k_startLimits.visitLimit);
    EXPECT_EQ(routed.pieces, (std::vector<std::vector<std::int32_t>>{{0}, {1}}));
    EXPECT_EQ(routed.joins, 0);
    EXPECT_EQ(routed.failedJoins, 1);
}

TEST(WireRouterLimitsTest, NoPathWhenTheStartIsWalledIn)
{
    // R2's pin, stub and terminal G(28, 10) inside a ring of wall round columns 26 to 30, rows 8 to 12: 25
    // points, 22 of them free. The search wanders inside (at most 4 states a point) and ends before its
    // limit.
    RoutingGrid grid(PageSize::k_A3);
    grid.AddWall(Box(G(25, 7), G(31, 7)));
    grid.AddWall(Box(G(25, 13), G(31, 13)));
    grid.AddWall(Box(G(25, 8), G(25, 12)));
    grid.AddWall(Box(G(31, 8), G(31, 12)));
    const NetToRoute net =
        Net("A", {LonePin("R1", G(10, 10), Direction::k_Right), LonePin("R2", G(30, 10), Direction::k_Left)});
    const JoinAttempt join = RouteOne(grid, net).attempts.at(0);
    EXPECT_EQ(join.failure, RouteFailure::k_NoPath);
    EXPECT_GT(join.visits, 1);
    EXPECT_LE(join.visits, 4 * 22);
}

// ---- The order (rule 14, W3) ----

TEST(WireRouterLimitsTest, OrderPiecesPutsTheLabelPinsPieceFirstThenTheNearest)
{
    // Label pin R3.1 at G(50, 10). R1 at G(10, 10) is 40 steps from it, R2 at G(60, 20) 20, R4 at G(40, 0)
    // 20: R3, then R2 and R4 (tied at 20: by their first pin, R2.1 before R4.1), then R1.
    NetToRoute net =
        Net("A", {LonePin("R1", G(10, 10), Direction::k_Right), LonePin("R4", G(40, 0), Direction::k_Down),
                  LonePin("R3", G(50, 10), Direction::k_Left), LonePin("R2", G(60, 20), Direction::k_Up)});
    net.labelPin = PinRef{"R3", "1"};
    OrderPieces(net);
    std::vector<std::string> order;
    order.reserve(net.pieces.size());
    for (const NetPiece& piece : net.pieces) {
        order.push_back(piece.pins.front().pin.refdes);
    }
    EXPECT_EQ(order, (std::vector<std::string>{"R3", "R2", "R4", "R1"}));
    // With no label pin: the first pin by PinRef, R1.1, goes first.
    net.labelPin = PinRef{};
    OrderPieces(net);
    EXPECT_EQ(net.pieces.front().pins.front().pin.refdes, "R1");
}

TEST(WireRouterLimitsTest, RouteSheetOrdersNetsByGroupThenHalfPerimeterThenName)
{
    // B (group 0, half-perimeter 20 steps), A (group 0, 30), C (group 1, 6): B, A, C, whatever order given
    // in.
    std::vector<NetToRoute> nets{
        Net("C", {LonePin("R5", G(10, 50), Direction::k_Right), LonePin("R6", G(16, 50), Direction::k_Left)}),
        Net("A", {LonePin("R1", G(10, 30), Direction::k_Right), LonePin("R2", G(40, 30), Direction::k_Left)}),
        Net("B", {LonePin("R3", G(10, 10), Direction::k_Right), LonePin("R4", G(30, 10), Direction::k_Left)}),
    };
    nets[0].group = 1;
    for (const bool isReversed : {false, true}) {
        std::vector<NetToRoute> given = nets;
        if (isReversed) {
            std::ranges::reverse(given);
        }
        RoutingGrid grid(PageSize::k_A3);
        for (const NetToRoute& net : given) {
            AddNet(grid, net);
        }
        const std::vector<RoutedNet> routed = RouteSheet(grid, given, k_startLimits);
        ASSERT_EQ(routed.size(), 3U);
        EXPECT_EQ(routed[0].name, "B");
        EXPECT_EQ(routed[1].name, "A");
        EXPECT_EQ(routed[2].name, "C");
    }
}

TEST(WireRouterLimitsTest, RouteSheetBreaksATieByName)
{
    // D and E: one group, the same half-perimeter (10 steps): D before E, given in either order.
    const std::vector<NetToRoute> nets{
        Net("E",
            {LonePin("R9", G(10, 70), Direction::k_Right), LonePin("R10", G(20, 70), Direction::k_Left)}),
        Net("D", {LonePin("R7", G(10, 60), Direction::k_Right), LonePin("R8", G(20, 60), Direction::k_Left)}),
    };
    for (const bool isReversed : {false, true}) {
        std::vector<NetToRoute> given = nets;
        if (isReversed) {
            std::ranges::reverse(given);
        }
        RoutingGrid grid(PageSize::k_A3);
        for (const NetToRoute& net : given) {
            AddNet(grid, net);
        }
        const std::vector<RoutedNet> routed = RouteSheet(grid, given, k_startLimits);
        ASSERT_EQ(routed.size(), 2U);
        EXPECT_EQ(routed[0].name, "D");
        EXPECT_EQ(routed[1].name, "E");
    }
}

// ---- Bad input throws, in Release too (the Release build has PB_PRECONDITION off) ----

// Every cell of the grid, to see that a throw left it as it was.
std::vector<std::array<std::int32_t, 6>> Cells(const RoutingGrid& grid)
{
    std::vector<std::array<std::int32_t, 6>> cells;
    cells.reserve(static_cast<std::size_t>(grid.PointCount()));
    for (std::int32_t index = 0; index < grid.PointCount(); ++index) {
        cells.push_back({grid.IsWall(index) ? 1 : 0, grid.ConnectionNet(index), grid.RoomNet(index),
                         grid.LabelNet(index), grid.WireAlongX(index), grid.WireAlongY(index)});
    }
    return cells;
}

// The throw is INTERNAL (a caller's bug), and it comes before the grid is touched.
template <typename TCall> void ExpectInternalAndGridUnchanged(RoutingGrid& grid, TCall call)
{
    const auto before = Cells(grid);
    try {
        call();
        ADD_FAILURE() << "no throw";
    } catch (const perfboard::core::EngineException& error) {
        EXPECT_EQ(error.GetCode(), perfboard::core::ErrorCode::k_Internal);
    }
    EXPECT_EQ(Cells(grid), before);
}

TEST(WireRouterLimitsTest, AWireThatIsNoGridWireThrows)
{
    const WireNm zero = W(G(1, 1), G(1, 1));
    const WireNm diagonal = W(G(1, 1), G(3, 2));
    const WireNm offGrid = W(G(1, 1), {G(4, 1).xNm + 5, G(1, 1).yNm});
    for (const WireNm& bad : {zero, diagonal, offGrid}) {
        RoutingGrid grid(PageSize::k_A3);
        grid.AddWire("B", G(20, 20), G(25, 20)); // something already on the grid
        ExpectInternalAndGridUnchanged(grid, [&] { grid.AddWire("A", bad.aNm, bad.bNm); });
        EXPECT_THROW((void)CanonicalWires({bad}, {}), perfboard::core::EngineException);
        EXPECT_THROW((void)PruneWires({bad}, {}), perfboard::core::EngineException);
        NetPiece piece = LonePin("R1", G(10, 10), Direction::k_Right);
        piece.wires.push_back(bad);
        WireRouter router;
        ExpectInternalAndGridUnchanged(grid, [&] {
            (void)router.RouteNet(grid, Net("A", {piece, LonePin("R2", G(30, 10), Direction::k_Left)}));
        });
    }
}

TEST(WireRouterLimitsTest, TwoNetsOfOneNameThrow)
{
    std::vector<NetToRoute> nets{Net("A", {LonePin("R1", G(10, 10), Direction::k_Right)}),
                                 Net("A", {LonePin("R2", G(10, 20), Direction::k_Right)})};
    RoutingGrid grid(PageSize::k_A3);
    grid.AddWire("B", G(20, 20), G(25, 20));
    ExpectInternalAndGridUnchanged(grid, [&] { (void)RouteSheet(grid, nets); });
}

} // namespace
