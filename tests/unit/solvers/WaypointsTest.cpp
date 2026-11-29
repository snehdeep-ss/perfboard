// What Loom's drawing takes from the global plan (M7-T11): the order to draw the connections in, and each
// path as waypoints and vias (Waypoints.hpp), on a 20 x 10 mm hand-made board's grid.

#include "perfboard/solvers/Waypoints.hpp"

#include "HandBoards.hpp"
#include "perfboard/model/BoardBuilder.hpp"
#include "perfboard/solvers/GlobalRouter.hpp"
#include "perfboard/solvers/RouteGrid.hpp"

#include <cmath>
#include <cstdint>
#include <gtest/gtest.h>
#include <vector>

namespace {

using perfboard::core::Nm;
using namespace perfboard::model;
using namespace perfboard::solvers;
using perfboard::solvers::test::Mm;
using perfboard::solvers::test::MmBox;

// An empty 20 x 10 mm board with one net; its routing facts give 0.4 mm tracks of 0.4 mm clearance, so cells
// of 2 mm (four 0.8 mm tracks, kept at most 2 mm): 10 columns, 5 rows.
struct Grid
{
    Board board;
    RoutingFacts facts;
    RouteGrid grid;

    Grid() : board(BuildBoard()), facts(BuildFacts(board)), grid(board, facts) {}

    static Board BuildBoard()
    {
        BoardBuilder builder({"N0"});
        builder.SetOutlineBox(MmBox(0, 0, 20, 10));
        return builder.Build();
    }

    static RoutingFacts BuildFacts(const Board& board)
    {
        RoutingFacts facts;
        facts.copperLayers = {{0, "F.Cu", false}, {4, "In1.Cu", false}, {2, "B.Cu", false}};
        facts.minimums.clearance = Nm(400'000);
        facts.minimums.trackWidth = Nm(400'000);
        NetSizes sizes;
        sizes.trackWidth = Nm(400'000);
        sizes.clearance = Nm(400'000);
        facts.netSizes.assign(board.NetCount() * 3, sizes);
        facts.netTrackLayers.assign(board.NetCount(), 0b10101);
        facts.netCanHaveVias.assign(board.NetCount(), 1);
        return facts;
    }

    // The cell in `column` and `row`.
    [[nodiscard]] std::uint32_t Cell(const int column, const int row) const
    {
        return static_cast<std::uint32_t>((row * grid.GetColumns()) + column);
    }

    [[nodiscard]] Point Centre(const int column, const int row) const
    {
        return grid.GetCellCentre(Cell(column, row));
    }
};

double Distance(const Point a, const Point b)
{
    return std::hypot(static_cast<double>((a.x - b.x).GetValue()),
                      static_cast<double>((a.y - b.y).GetValue()));
}

// The distance from `point` to the line from `a` to `b`.
double DistanceToLine(const Point a, const Point b, const Point point)
{
    const double length = Distance(a, b);
    if (length == 0.0) {
        return Distance(a, point);
    }
    const double dx = static_cast<double>((b.x - a.x).GetValue());
    const double dy = static_cast<double>((b.y - a.y).GetValue());
    const double px = static_cast<double>((point.x - a.x).GetValue());
    const double py = static_cast<double>((point.y - a.y).GetValue());
    const double along = std::clamp(((px * dx) + (py * dy)) / (length * length), 0.0, 1.0);
    return std::hypot(px - (along * dx), py - (along * dy));
}

// Every cell of `path` lies within one cell of the line the drawing follows (from, the waypoints, to).
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the path's first place, then its last
bool IsInsideCorridor(const Grid& g, const GlobalPath& path, const DrawPath& drawn, const Point from,
                      const Point to)
{
    std::vector<Point> line{from};
    for (const Waypoint& waypoint : drawn.waypoints) {
        line.push_back(waypoint.at);
    }
    line.push_back(to);
    const auto cell = static_cast<double>(g.grid.GetCellNm().GetValue());
    for (const GridStep& step : path.steps) {
        const Point centre = g.grid.GetCellCentre(step.cell);
        double nearest = Distance(centre, from);
        for (std::size_t i = 1; i < line.size(); ++i) {
            nearest = std::min(nearest, DistanceToLine(line[i - 1], line[i], centre));
        }
        if (nearest > cell) {
            return false;
        }
    }
    return true;
}

TEST(WaypointsTest, TheGridIsAsTheTestsAssume)
{
    const Grid g;
    EXPECT_EQ(g.grid.GetCellNm(), Nm(2'000'000));
    EXPECT_EQ(g.grid.GetColumns(), 10);
    EXPECT_EQ(g.grid.GetRows(), 5);
}

TEST(WaypointsTest, AStraightPathHasNoWaypoints)
{
    const Grid g;
    GlobalPath path;
    for (int column = 1; column <= 8; ++column) {
        path.steps.push_back({g.Cell(column, 2), 2});
    }
    const DrawPath drawn = ToDrawPath(g.grid, path, NetIndex{0}, g.Centre(1, 2), g.Centre(8, 2));
    EXPECT_EQ(drawn.startLayer, 2U);
    EXPECT_TRUE(drawn.waypoints.empty());
}

// A staircase that keeps within a cell of its straight line needs no waypoint either.
TEST(WaypointsTest, AStaircaseNearItsLineHasNoWaypoints)
{
    const Grid g;
    GlobalPath path;
    for (int i = 0; i < 4; ++i) {
        path.steps.push_back({g.Cell(1 + i, i), 0});
        path.steps.push_back({g.Cell(2 + i, i), 0});
    }
    path.steps.push_back({g.Cell(5, 4), 0});
    const DrawPath drawn = ToDrawPath(g.grid, path, NetIndex{0}, g.Centre(1, 0), g.Centre(5, 4));
    EXPECT_TRUE(drawn.waypoints.empty());
}

// Along the top row, then down the right side: one waypoint near the corner keeps the drawing in the
// planned corridor.
TEST(WaypointsTest, ABendGetsAWaypointAndTheDrawingStaysInTheCorridor)
{
    const Grid g;
    GlobalPath path;
    for (int column = 0; column <= 9; ++column) {
        path.steps.push_back({g.Cell(column, 0), 0});
    }
    for (int row = 1; row <= 4; ++row) {
        path.steps.push_back({g.Cell(9, row), 0});
    }
    const Point from = g.Centre(0, 0);
    const Point to = g.Centre(9, 4);
    const DrawPath drawn = ToDrawPath(g.grid, path, NetIndex{0}, from, to);
    ASSERT_EQ(drawn.waypoints.size(), 1U);
    EXPECT_EQ(drawn.waypoints[0].layer, 0U);
    EXPECT_LE(Distance(drawn.waypoints[0].at, g.Centre(9, 0)), 2.0 * 2e6); // near the corner
    EXPECT_TRUE(IsInsideCorridor(g, path, drawn, from, to));
    // With no waypoint, the straight line would leave the corridor.
    EXPECT_FALSE(IsInsideCorridor(g, path, DrawPath{}, from, to));
}

// A via is a waypoint where the run before it ends; it names the layer the route goes on with.
TEST(WaypointsTest, AViaIsAWaypointToTheNextLayer)
{
    const Grid g;
    GlobalPath path;
    for (int column = 1; column <= 5; ++column) {
        path.steps.push_back({g.Cell(column, 2), 0});
    }
    for (int column = 5; column <= 8; ++column) {
        path.steps.push_back({g.Cell(column, 2), 2});
    }
    const DrawPath drawn = ToDrawPath(g.grid, path, NetIndex{0}, g.Centre(1, 2), g.Centre(8, 2));
    EXPECT_EQ(drawn.startLayer, 0U);
    ASSERT_EQ(drawn.waypoints.size(), 1U);
    EXPECT_EQ(drawn.waypoints[0], (Waypoint{g.Centre(5, 2), 2}));
}

// A path that starts with a via in its first pad's cell (its pad only on the first layer) gets that via as
// its first waypoint, at the cell's via site, not at the pad's place (M7-T12e: this board has no pads and its
// via no size, so the site is the cell's centre; ViaSitesTest shows a site off the centre).
TEST(WaypointsTest, AViaInTheFirstCellIsAtTheCellsSite)
{
    const Grid g;
    const GlobalPath path{{{g.Cell(1, 2), 0}, {g.Cell(1, 2), 2}, {g.Cell(2, 2), 2}, {g.Cell(3, 2), 2}}, 0};
    const Point pad = Mm(2.5, 4.5);
    const DrawPath drawn = ToDrawPath(g.grid, path, NetIndex{0}, pad, g.Centre(3, 2));
    EXPECT_EQ(drawn.startLayer, 0U);
    ASSERT_EQ(drawn.waypoints.size(), 1U);
    EXPECT_EQ(drawn.waypoints[0], (Waypoint{g.Centre(1, 2), 2}));
}

// Two vias in one cell (F.Cu to In1.Cu to B.Cu) are one through via, straight to the last layer.
TEST(WaypointsTest, TwoViasInOneCellAreOne)
{
    const Grid g;
    const GlobalPath path{
        {{g.Cell(1, 2), 0}, {g.Cell(2, 2), 0}, {g.Cell(2, 2), 1}, {g.Cell(2, 2), 2}, {g.Cell(3, 2), 2}}, 0};
    const DrawPath drawn = ToDrawPath(g.grid, path, NetIndex{0}, g.Centre(1, 2), g.Centre(3, 2));
    ASSERT_EQ(drawn.waypoints.size(), 1U);
    EXPECT_EQ(drawn.waypoints[0], (Waypoint{g.Centre(2, 2), 2}));
}

// The most crowded first: the most history, then the fewest steps (M7-T12), then the lower index; no path
// last.
TEST(WaypointsTest, DrawOrderPutsTheMostCrowdedThenTheShortestFirst)
{
    GlobalPlan plan;
    const auto steps = [](const std::size_t count) {
        return GlobalPath{std::vector<GridStep>(count, GridStep{}), 0};
    };
    plan.paths = {steps(3), steps(0), steps(5), steps(2), steps(5)};
    plan.history = {0, 0, 0, 100, 0};
    EXPECT_EQ(DrawOrder(plan), (std::vector<std::uint32_t>{3, 0, 2, 4, 1}));
}

// M7-T12f: the connections marked first (Loom: a tight pad at either end) come before the others, each group
// in the usual order; a marked one with no path still comes last.
TEST(WaypointsTest, DrawOrderPutsTheMarkedConnectionsFirst)
{
    GlobalPlan plan;
    const auto steps = [](const std::size_t count) {
        return GlobalPath{std::vector<GridStep>(count, GridStep{}), 0};
    };
    plan.paths = {steps(3), steps(0), steps(5), steps(2), steps(5)};
    plan.history = {0, 0, 0, 100, 0};
    const std::vector<std::uint8_t> isFirst = {0, 1, 1, 0, 1};
    EXPECT_EQ(DrawOrder(plan, isFirst), (std::vector<std::uint32_t>{2, 4, 3, 0, 1}));
}

} // namespace
