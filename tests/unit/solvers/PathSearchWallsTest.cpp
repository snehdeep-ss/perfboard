// M7b-T8: the search marking its walls from KiCad's router's own shapes (PathQuery::walls,
// model/RoutingWalls.hpp; the M7b plan's "The rule for T6 to T10", point 2), on a small hand-made board:
// copper drawn on the board is a wall for other nets and free for its own; with walls given, the model's own
// pad boxes no longer count; and every path the search finds passes the exact check against the same walls.

#include "HandBoards.hpp"
#include "perfboard/model/BoardBuilder.hpp"
#include "perfboard/model/RoutingWalls.hpp"
#include "perfboard/solvers/PathSearch.hpp"
#include "perfboard/solvers/RoutePasses.hpp"
#include "perfboard/solvers/RoutePieces.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <tuple>
#include <vector>

namespace {

using perfboard::core::Nm;
using namespace perfboard::model;
using namespace perfboard::solvers;
using perfboard::solvers::test::Mm;
using perfboard::solvers::test::MmBox;

constexpr std::uint64_t k_frontOnly = 0b01;
constexpr Connection k_aToB{NetIndex{0}, PadIndex{0}, PadIndex{1}};

// A 20 x 10 mm board: net 0's pads A (2, 5) and B (18, 5), net 1's pad D (10, 5) right between them, each a
// 0.4 mm square on F.Cu. Two layers; 0.2 mm tracks with 0.2 mm clearance.
struct Fixture
{
    Board board = Build();
    RoutingFacts facts = Facts(board);

    static Board Build()
    {
        BoardBuilder builder({"N0", "N1"});
        builder.SetOutlineBox(MmBox(0, 0, 20, 10));
        const std::vector<std::tuple<std::string, double, double, std::uint32_t>> pads = {
            {"A", 2.0, 5.0, 0}, {"B", 18.0, 5.0, 0}, {"D", 10.0, 5.0, 1}};
        for (const auto& [name, x, y, net] : pads) {
            const PartIndex part = builder.AddPart(perfboard::solvers::test::Part(name, x, y, 1.0, 1.0));
            builder.AddPad({part, Mm(0, 0), NetIndex{net}, std::nullopt});
        }
        return builder.Build();
    }

    static RoutingFacts Facts(const Board& board)
    {
        RoutingFacts facts;
        facts.padLibCopper.assign(board.PadCount(), MmBox(-0.2, -0.2, 0.2, 0.2));
        facts.padCopperLayers.assign(board.PadCount(), 0b1);
        facts.copperLayers = {{0, "F.Cu", false}, {2, "B.Cu", false}};
        facts.minimums.clearance = Nm(200'000);
        facts.minimums.trackWidth = Nm(200'000);
        facts.minimums.holeClearance = Nm(250'000);
        facts.minimums.holeToHole = Nm(250'000);
        NetSizes sizes;
        sizes.trackWidth = Nm(200'000);
        sizes.clearance = Nm(200'000);
        sizes.viaDiameter = Nm(600'000);
        sizes.viaDrill = Nm(300'000);
        facts.netSizes.assign(board.NetCount() * 2, sizes);
        facts.netTrackLayers.assign(board.NetCount(), 0b101);
        facts.netCanHaveVias.assign(board.NetCount(), 1);
        return facts;
    }
};

// A pad's copper as a wall: a box on F.Cu.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the pad, then its net
Wall PadWall(const std::uint32_t pad, const std::uint32_t net, const Box& box)
{
    Wall wall;
    wall.kind = WallKind::k_PadCopper;
    wall.shape.kind = WallShapeKind::k_Box;
    wall.shape.box = box;
    wall.layers = 0b01;
    wall.net = NetIndex{net};
    wall.pad = PadIndex{pad};
    return wall;
}

// A rectangle of copper drawn on F.Cu, on `net`, as a polygon.
Wall DrawnRectangle(const std::uint32_t net, const Box& box)
{
    Wall wall;
    wall.kind = WallKind::k_DrawnCopper;
    wall.shape.kind = WallShapeKind::k_Polygon;
    wall.shape.points = {box.min, {box.max.x, box.min.y}, box.max, {box.min.x, box.max.y}};
    wall.layers = 0b01;
    wall.net = NetIndex{net};
    return wall;
}

// The walls of the fixture's two net 0 pads (pad D is left out by the tests that say so).
RoutingWalls OwnPads()
{
    RoutingWalls walls;
    walls.walls.push_back(PadWall(0, 0, MmBox(1.8, 4.8, 2.2, 5.2)));
    walls.walls.push_back(PadWall(1, 0, MmBox(17.8, 4.8, 18.2, 5.2)));
    return walls;
}

PathQuery Query(const RoutingWalls* walls)
{
    PathQuery query{k_aToB.from, k_aToB.to, k_aToB.net, k_frontOnly, {}, Nm(6'000'000), {}};
    query.walls = walls;
    return query;
}

// Whether any corner of `path` lies in `box`.
bool HasCornerIn(const FoundPath& path, const Box& box)
{
    return std::ranges::any_of(path.corners, [&box](const PathCorner& corner) {
        return box.min.x <= corner.at.x && corner.at.x <= box.max.x && box.min.y <= corner.at.y &&
               corner.at.y <= box.max.y;
    });
}

TEST(PathSearchWallsTest, WithWallsGivenTheModelsOwnPadBoxesNoLongerCount)
{
    const Fixture fixture;
    PathSearch search(fixture.board, fixture.facts);

    // By the model, net 1's pad D stands in the straight way. The walls here hold no pad D: the way is free.
    const std::optional<FoundPath> byModel = search.Find(Query(nullptr), {});
    const RoutingWalls walls = OwnPads();
    const std::optional<FoundPath> byWalls = search.Find(Query(&walls), {});

    ASSERT_TRUE(byModel.has_value());
    ASSERT_TRUE(byWalls.has_value());
    EXPECT_GT(byModel.value_or(FoundPath{}).corners.size(), 2U); // round pad D
    EXPECT_EQ(byWalls.value_or(FoundPath{}).corners.size(), 2U); // straight
}

TEST(PathSearchWallsTest, CopperDrawnOnTheBoardIsAWallForOtherNetsAndFreeForItsOwn)
{
    const Fixture fixture;
    PathSearch search(fixture.board, fixture.facts);
    const Box rectangle = MmBox(9.5, 3, 10.5, 7);
    RoutingWalls others = OwnPads();
    others.walls.push_back(DrawnRectangle(1, rectangle));
    RoutingWalls own = OwnPads();
    own.walls.push_back(DrawnRectangle(0, rectangle));

    const std::optional<FoundPath> roundIt = search.Find(Query(&others), {});
    const std::optional<FoundPath> throughIt = search.Find(Query(&own), {});

    ASSERT_TRUE(roundIt.has_value());
    ASSERT_TRUE(throughIt.has_value());
    const FoundPath round = roundIt.value_or(FoundPath{});
    EXPECT_GT(round.corners.size(), 2U);
    // No corner within the track's half width and the clearance (0.3 mm) of the rectangle.
    EXPECT_FALSE(HasCornerIn(round, MmBox(9.2, 2.7, 10.8, 7.3)));
    EXPECT_EQ(throughIt.value_or(FoundPath{}).corners.size(), 2U);
}

TEST(PathSearchWallsTest, APathTheSearchFindsPassesTheExactCheckAgainstTheSameWalls)
{
    const Fixture fixture;
    PathSearch search(fixture.board, fixture.facts);
    RoutingWalls walls = OwnPads();
    walls.walls.push_back(DrawnRectangle(1, MmBox(9.5, 3, 10.5, 7)));
    // A round pad of net 1 as a circle, right in the way the path takes round the rectangle's corner.
    Wall round;
    round.kind = WallKind::k_PadCopper;
    round.shape.kind = WallShapeKind::k_Circle;
    round.shape.a = Mm(9.0, 2.2);
    round.shape.b = Mm(9.0, 2.2);
    round.shape.widthNm = Nm(600'000);
    round.layers = 0b01;
    round.net = NetIndex{1};
    walls.walls.push_back(round);
    const ShapeWalls exact(walls, fixture.facts);

    const std::optional<FoundPath> found = search.Find(Query(&walls), {});

    ASSERT_TRUE(found.has_value());
    const std::vector<SearchCopper> pieces =
        PathCopper(found.value_or(FoundPath{}), k_aToB, fixture.board, fixture.facts);
    ASSERT_FALSE(pieces.empty());
    for (const SearchCopper& piece : pieces) {
        EXPECT_TRUE(exact.IsClear(piece));
    }
}

TEST(PathSearchWallsTest, ANewViaKeepsItsHoleFromAViaOfItsOwnNetOrStandsOnIt)
{
    const Fixture fixture;
    PathSearch search(fixture.board, fixture.facts);
    // A wall of net 1's copper across F.Cu at x = 10: the way from A to B must hop over it on B.Cu. A via of
    // net 0 stands already near where the hop would start, 0.2 mm off the straight line.
    RoutingWalls walls = OwnPads();
    walls.walls.push_back(DrawnRectangle(1, MmBox(9.8, -20, 10.2, 30)));
    SearchCopper ownVia;
    ownVia.kind = CopperKind::k_Via;
    ownVia.net = NetIndex{0};
    ownVia.a = Mm(9.2625, 5.2125); // a cell's centre
    ownVia.b = ownVia.a;
    ownVia.widthNm = Nm(600'000);
    ownVia.drillNm = Nm(300'000);
    const std::vector<SearchCopper> copper = {ownVia};
    const std::vector<std::int64_t> prices = {0};
    PathQuery query{k_aToB.from, k_aToB.to, k_aToB.net, 0b11, {}, Nm(6'000'000), prices};
    query.walls = &walls;

    const std::optional<FoundPath> found = search.Find(query, copper);

    ASSERT_TRUE(found.has_value());
    const FoundPath path = found.value_or(FoundPath{});
    EXPECT_EQ(path.vias, 2);
    // Two 0.3 mm holes and 0.25 mm between them: the centres 0.55 mm apart at least, or the very same spot.
    std::size_t layer = path.corners.front().layer;
    for (const PathCorner& corner : path.corners) {
        if (corner.layer != layer) {
            const double dx = static_cast<double>((corner.at.x - ownVia.a.x).GetValue());
            const double dy = static_cast<double>((corner.at.y - ownVia.a.y).GetValue());
            const double apart = std::hypot(dx, dy);
            EXPECT_TRUE(apart == 0.0 || apart >= 550'000.0) << "a via " << apart << " nm from its net's own";
            layer = corner.layer;
        }
    }
}

} // namespace
