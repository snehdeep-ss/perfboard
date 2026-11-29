// The walls as plain data (M7b-T7, RoutingWalls.hpp): a shape's box as KiCad gives it, an arc's chain (its
// points on the arc, its ends the arc's, its width grown), and CheckRoutingWalls passing sound walls.

#include "perfboard/model/RoutingWalls.hpp"

#include <cmath>
#include <cstdint>
#include <gtest/gtest.h>
#include <numbers>

namespace {

using perfboard::core::Nm;
using namespace perfboard::model;

Point P(const std::int64_t x, const std::int64_t y)
{
    return {Nm(x), Nm(y)};
}

TEST(RoutingWallsTest, BoundsAreKicadsBoxes)
{
    WallShape line;
    line.kind = WallShapeKind::k_Line;
    line.a = P(0, 0);
    line.b = P(1'000, -2'000);
    line.widthNm = Nm(301); // KiCad's SHAPE_SEGMENT grows its box by (301 + 1) / 2 = 151
    EXPECT_EQ(BoundsOf(line), (Box{P(-151, -2'151), P(1'151, 151)}));
    WallShape circle;
    circle.kind = WallShapeKind::k_Circle;
    circle.a = P(10, 10);
    circle.b = circle.a;
    circle.widthNm = Nm(20);
    EXPECT_EQ(BoundsOf(circle), (Box{P(0, 0), P(20, 20)}));
    WallShape polygon;
    polygon.kind = WallShapeKind::k_Polygon;
    polygon.points = {P(0, 5), P(7, -3), P(2, 9)};
    EXPECT_EQ(BoundsOf(polygon), (Box{P(0, -3), P(7, 9)}));
}

TEST(RoutingWallsTest, AnArcsChainRunsOnTheArcFromItsStartToItsEnd)
{
    // Half a circle of radius 1 mm round the origin, from (1, 0) through (0, 1) to (-1, 0) mm.
    const WallShape chain =
        ArcChain(P(0, 0), P(1'000'000, 0), P(0, 1'000'000), P(-1'000'000, 0), Nm(100'000));
    ASSERT_EQ(chain.kind, WallShapeKind::k_Chain);
    EXPECT_EQ(chain.points.front(), P(1'000'000, 0));
    EXPECT_EQ(chain.points.back(), P(-1'000'000, 0));
    EXPECT_EQ(chain.widthNm, Nm(100'000 + (2 * k_arcGrowthNm)));
    for (const Point& point : chain.points) {
        const double r =
            std::hypot(static_cast<double>(point.x.GetValue()), static_cast<double>(point.y.GetValue()));
        EXPECT_NEAR(r, 1'000'000.0, 1.0);
        EXPECT_GE(point.y.GetValue(), 0); // through (0, 1) mm, not the other way round
    }
    // Each chord's sagitta is at most k_arcSagittaNm: r (1 - cos(step / 2)).
    const double step = std::numbers::pi / static_cast<double>(chain.points.size() - 1);
    EXPECT_LE(1'000'000.0 * (1.0 - std::cos(step / 2.0)), static_cast<double>(k_arcSagittaNm));
    // A whole circle: start and end meet.
    const WallShape full = ArcChain(P(0, 0), P(500'000, 0), P(-500'000, 0), P(500'000, 0), Nm(0));
    EXPECT_EQ(full.points.front(), full.points.back());
    EXPECT_GE(full.points.size(), 5U);
}

TEST(RoutingWallsTest, SoundWallsPassTheCheck)
{
    RoutingWalls walls;
    Wall wall;
    wall.kind = WallKind::k_Keepout;
    wall.shape.kind = WallShapeKind::k_Polygon;
    wall.shape.points = {P(0, 0), P(1, 0), P(0, 1)};
    wall.layers = 0b10;
    wall.noVias = true;
    walls.walls.push_back(wall);
    CheckRoutingWalls(walls, 2, 0, 0); // stops the program if not
    EXPECT_STREQ(WallKindName(WallKind::k_DrawnCopper), "drawn_copper");
}

} // namespace
