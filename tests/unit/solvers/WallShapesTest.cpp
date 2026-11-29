// M7b-T7: the walls' shape arithmetic (solvers::WallShapes, the M7b plan's rule for T6 to T10, points 2 and
// 3). The exact check: known distances for each shape kind, a gap exactly at the clearance is clear and 1 nm
// less is short by 1, and coordinates near KiCad's 32-bit limit don't overflow. The clearances: drawn copper
// with a net walls other nets only, text every net, a via never goes in a pad (its own net's too), a via's
// hole keeps the hole-to-hole distance from every hole (its own net's too) and two holes never overlap where
// the minimum is 0, keepouts and the edge. The marking: on a grid of the search's cells, for each shape kind,
// no cell is left free whose track would come closer than the clearance, and no closed cell is more than 2 µm
// beyond what the shape needs.

#include "perfboard/solvers/WallShapes.hpp"

#include "perfboard/model/RoutingWalls.hpp"
#include "perfboard/solvers/WallDistance.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <numbers>
#include <optional>
#include <string>
#include <vector>

namespace {

using perfboard::core::Nm;
using namespace perfboard::model;
using namespace perfboard::solvers;

Point P(const std::int64_t x, const std::int64_t y)
{
    return {Nm(x), Nm(y)};
}

WallShape Circle(const Point centre, const std::int64_t diameterNm)
{
    WallShape shape;
    shape.kind = WallShapeKind::k_Circle;
    shape.a = centre;
    shape.b = centre;
    shape.widthNm = Nm(diameterNm);
    return shape;
}

WallShape Line(const Point a, const Point b, const std::int64_t widthNm)
{
    WallShape shape;
    shape.kind = WallShapeKind::k_Line;
    shape.a = a;
    shape.b = b;
    shape.widthNm = Nm(widthNm);
    return shape;
}

WallShape BoxShape(const Box& box)
{
    WallShape shape;
    shape.kind = WallShapeKind::k_Box;
    shape.box = box;
    return shape;
}

WallShape Polygon(std::vector<Point> points)
{
    WallShape shape;
    shape.kind = WallShapeKind::k_Polygon;
    shape.points = std::move(points);
    return shape;
}

// A rounded box as KiCad's router holds it: its corners cut into short lines, the error outside (each
// corner's points on a circle a little larger than the corner's, so the lines stay outside the true corner).
WallShape RoundedBox(const Point centre, const std::int64_t halfX, const std::int64_t halfY,
                     const std::int64_t radius)
{
    constexpr int k_steps = 4;
    const double outer = static_cast<double>(radius) / std::cos(std::numbers::pi / 4.0 / k_steps);
    std::vector<Point> points;
    const std::array<std::int64_t, 4> cornerX{halfX - radius, -(halfX - radius), -(halfX - radius),
                                              halfX - radius};
    const std::array<std::int64_t, 4> cornerY{halfY - radius, halfY - radius, -(halfY - radius),
                                              -(halfY - radius)};
    for (int corner = 0; corner < 4; ++corner) {
        for (int k = 0; k <= k_steps; ++k) {
            const double angle = (std::numbers::pi / 2.0) * (corner + (static_cast<double>(k) / k_steps));
            const double r = (k == 0 || k == k_steps) ? static_cast<double>(radius) : outer;
            points.push_back(P(centre.x.GetValue() + cornerX.at(static_cast<std::size_t>(corner)) +
                                   std::llround(r * std::cos(angle)),
                               centre.y.GetValue() + cornerY.at(static_cast<std::size_t>(corner)) +
                                   std::llround(r * std::sin(angle))));
        }
    }
    return Polygon(std::move(points));
}

// Facts for two nets on F.Cu and B.Cu: clearance 0.2 mm (net 1: 0.25 mm on B.Cu), board minimum 0.15 mm.
RoutingFacts Facts()
{
    RoutingFacts facts;
    facts.copperLayers = {{0, "F.Cu", false}, {2, "B.Cu", false}};
    facts.minimums.clearance = Nm(150'000);
    facts.minimums.holeClearance = Nm(250'000);
    facts.minimums.holeToHole = Nm(250'000);
    facts.minimums.copperEdgeClearance = Nm(500'000);
    const NetSizes normal{Nm(200'000), Nm(200'000), Nm(600'000), Nm(300'000)};
    NetSizes wide = normal;
    wide.clearance = Nm(250'000);
    facts.netSizes = {normal, normal, normal, wide};
    return facts;
}

Wall WallOf(const WallKind kind, WallShape shape, const std::optional<NetIndex> net,
            const std::uint64_t layers = 0b11)
{
    Wall wall;
    wall.kind = kind;
    wall.shape = std::move(shape);
    wall.layers = layers;
    wall.net = net;
    return wall;
}

WallPiece Track(const Point a, const Point b, const std::uint32_t net, const std::size_t layer = 0)
{
    return {PieceKind::k_Track, a, b, Nm(200'000), Nm(0), layer, {net}};
}

WallPiece Via(const Point at, const std::uint32_t net)
{
    return {PieceKind::k_Via, at, at, Nm(600'000), Nm(300'000), 0, {net}};
}

TEST(WallShapesTest, KnownDistancesForEachShapeKind)
{
    // A line 1 mm above a 0.4 mm circle: gap 0.8 mm; a 0.2 mm track there: 0.7 mm.
    const WallShape circle = Circle(P(0, 0), 400'000);
    EXPECT_EQ(GapNm(circle, P(-500'000, 1'000'000), P(500'000, 1'000'000)), 800'000);
    EXPECT_EQ(ShortOf(circle, P(-500'000, 1'000'000), P(500'000, 1'000'000), 200'000, 700'000), std::nullopt);
    EXPECT_EQ(ShortOf(circle, P(-500'000, 1'000'000), P(500'000, 1'000'000), 200'000, 700'001), 1);
    // A 3-4-5 corner: a point 3 mm right of and 4 mm below a line's end, the line 0.2 mm wide: gap 4.9 mm.
    const WallShape line = Line(P(0, 0), P(-2'000'000, 0), 200'000);
    EXPECT_EQ(GapNm(line, P(3'000'000, 4'000'000), P(3'000'000, 4'000'000)), 4'900'000);
    // Lines that cross: no gap, so short by the whole clearance and both half widths.
    EXPECT_EQ(ShortOf(line, P(-1'000'000, -1'000'000), P(-1'000'000, 1'000'000), 200'000, 100'000), 300'000);
    // A box, and a track along its side 0.25 mm off: gap 0.15 mm after the track's half width.
    const WallShape box = BoxShape({P(0, 0), P(1'000'000, 500'000)});
    EXPECT_EQ(GapNm(box, P(-250'000, -1'000'000), P(-250'000, 2'000'000)), 250'000);
    EXPECT_EQ(ShortOf(box, P(-250'000, -1'000'000), P(-250'000, 2'000'000), 200'000, 150'000), std::nullopt);
    EXPECT_EQ(ShortOf(box, P(-250'000, -1'000'000), P(-250'000, 2'000'000), 200'000, 150'001), 1);
    // A track wholly inside a polygon: no gap.
    const WallShape square = Polygon({P(0, 0), P(1'000'000, 0), P(1'000'000, 1'000'000), P(0, 1'000'000)});
    EXPECT_EQ(GapNm(square, P(400'000, 400'000), P(600'000, 600'000)), 0);
    // A diagonal: gap from (0, 0) to the line x + y = 2 mm is sqrt(2) mm, rounded down.
    const WallShape diagonal = Line(P(2'000'000, 0), P(0, 2'000'000), 0);
    EXPECT_EQ(GapNm(diagonal, P(0, 0), P(0, 0)), 1'414'213);
    EXPECT_EQ(ShortOf(diagonal, P(0, 0), P(0, 0), 0, 1'414'213), std::nullopt);
    EXPECT_EQ(ShortOf(diagonal, P(0, 0), P(0, 0), 0, 1'414'214), 1);
}

TEST(WallShapesTest, CoordinatesNearKicadsLimitDontOverflow)
{
    constexpr std::int64_t k_far = (std::int64_t{1} << 31) - 1;
    const WallShape line = Line(P(-k_far, -k_far), P(k_far, k_far - 1), 0);
    // A point beside the long diagonal's middle: its distance, worked out in long double.
    const Point p = P(1'000, -1'000);
    const long double dx = 2.0L * k_far;
    const long double dy = (2.0L * k_far) - 1.0L;
    const long double cross = std::fabs((dx * (p.y.GetValue() + k_far)) - (dy * (p.x.GetValue() + k_far)));
    const auto expected = static_cast<std::int64_t>(std::floor(cross / std::sqrt((dx * dx) + (dy * dy))));
    EXPECT_EQ(GapNm(line, p, p), expected);
}

TEST(WallShapesTest, DrawnCopperWithANetWallsOtherNetsOnlyAndTextEveryNet)
{
    const RoutingFacts facts = Facts();
    RoutingWalls walls;
    const WallShape rectangle = BoxShape({P(0, 0), P(1'000'000, 5'000'000)});
    walls.walls.push_back(WallOf(WallKind::k_DrawnCopper, rectangle, NetIndex{0}, 0b01));
    walls.walls.push_back(WallOf(WallKind::k_Text, rectangle, std::nullopt, 0b01));
    const WallPiece across = Track(P(-1'000'000, 1'000'000), P(2'000'000, 1'000'000), 0);
    EXPECT_FALSE(CheckPiece(walls, 0, across, facts).has_value()); // its own net's copper
    EXPECT_TRUE(CheckPiece(walls, 1, across, facts).has_value());  // text: no net
    const WallPiece other = Track(P(-1'000'000, 1'000'000), P(2'000'000, 1'000'000), 1);
    const std::optional<WallHit> hit = CheckPiece(walls, 0, other, facts);
    ASSERT_TRUE(hit.has_value());
    EXPECT_EQ(hit.value_or(WallHit{}).clearanceNm, 200'000);
    EXPECT_EQ(hit.value_or(WallHit{}).shortNm, 300'000);
    // On B.Cu the walls aren't there.
    EXPECT_FALSE(CheckPiece(walls, 0, Track(P(-1'000'000, 1'000'000), P(2'000'000, 1'000'000), 1, 1), facts));
    // Net 1's clearance on B.Cu (0.25 mm) is the larger of the two there.
    walls.walls[0].layers = 0b11;
    const std::optional<WallHit> back =
        CheckPiece(walls, 0, Track(P(-300'000, 0), P(-300'000, 1'000'000), 1, 1), facts);
    ASSERT_TRUE(back.has_value());
    EXPECT_EQ(back.value_or(WallHit{}).clearanceNm, 250'000);
    EXPECT_EQ(back.value_or(WallHit{}).shortNm, 50'000); // gap 0.3 mm - 0.1 mm
}

TEST(WallShapesTest, AViaNeverGoesInAPadAndKeepsHoleToHoleFromEveryHole)
{
    const RoutingFacts facts = Facts();
    RoutingWalls walls;
    walls.walls.push_back(WallOf(WallKind::k_PadCopper, Circle(P(0, 0), 1'000'000), NetIndex{0}));
    walls.walls.push_back(WallOf(WallKind::k_Hole, Circle(P(0, 0), 600'000), NetIndex{0}));
    // A via of the pad's own net, 1.2 mm off: copper gap 1.2 - 0.5 - 0.3 = 0.4 mm, clear of 0.2 mm; hole gap
    // 1.2 - 0.3 - 0.15 = 0.75 mm, clear of 0.25 mm.
    EXPECT_FALSE(CheckPiece(walls, 0, Via(P(1'200'000, 0), 0), facts).has_value());
    EXPECT_FALSE(CheckPiece(walls, 1, Via(P(1'200'000, 0), 0), facts).has_value());
    // 0.9 mm off: in the pad's clearance (own net too), and only 0.45 mm hole to hole: short by 0.1 mm.
    const std::optional<WallHit> inPad = CheckPiece(walls, 0, Via(P(900'000, 0), 0), facts);
    ASSERT_TRUE(inPad.has_value());
    EXPECT_EQ(inPad.value_or(WallHit{}).shortNm, 100'000);
    // 0.6 mm off: holes 0.15 mm apart against 0.25 mm, its own net's hole.
    const std::optional<WallHit> holes = CheckPiece(walls, 1, Via(P(600'000, 0), 0), facts);
    ASSERT_TRUE(holes.has_value());
    EXPECT_TRUE(holes.value_or(WallHit{}).isHoleToHole);
    EXPECT_EQ(holes.value_or(WallHit{}).shortNm, 100'000);
    // A track of the pad's own net passes over its hole.
    EXPECT_FALSE(CheckPiece(walls, 1, Track(P(-1'000'000, 0), P(1'000'000, 0), 0), facts).has_value());
}

TEST(WallShapesTest, TwoHolesNeverOverlapWhereTheMinimumIsZero)
{
    EXPECT_EQ(ViaHoleShort(P(0, 0), Nm(300'000), P(300'000, 0), Nm(300'000), Nm(0)),
              std::nullopt); // touching
    EXPECT_EQ(ViaHoleShort(P(0, 0), Nm(300'000), P(299'999, 0), Nm(300'000), Nm(0)), 1);
    EXPECT_EQ(ViaHoleShort(P(0, 0), Nm(300'000), P(77'500, 0), Nm(300'000), Nm(249'500)), 472'000); // B379's
}

TEST(WallShapesTest, KeepoutsForbidOnlyWhatTheySayAndTheEdgeKeepsItsClearance)
{
    const RoutingFacts facts = Facts();
    RoutingWalls walls;
    Wall keepout =
        WallOf(WallKind::k_Keepout, Polygon({P(0, 0), P(1'000'000, 0), P(0, 1'000'000)}), std::nullopt);
    keepout.noVias = true;
    walls.walls.push_back(keepout);
    walls.walls.push_back(
        WallOf(WallKind::k_Edge, Line(P(0, 5'000'000), P(9'000'000, 5'000'000), 0), std::nullopt));
    EXPECT_FALSE(CheckPiece(walls, 0, Track(P(100'000, 100'000), P(200'000, 200'000), 0), facts).has_value());
    const std::optional<WallHit> via = CheckPiece(walls, 0, Via(P(-200'000, 500'000), 1), facts);
    ASSERT_TRUE(via.has_value());
    EXPECT_EQ(via.value_or(WallHit{}).clearanceNm, 0);
    EXPECT_EQ(via.value_or(WallHit{}).shortNm, 100'000);
    const std::optional<WallHit> edge =
        CheckPiece(walls, 1, Track(P(0, 4'500'000), P(1'000'000, 4'500'000), 1), facts);
    ASSERT_TRUE(edge.has_value());
    EXPECT_EQ(edge.value_or(WallHit{}).shortNm, 100'000);
}

// The marking (the header's point 3) for one shape on the search's grid (25 µm cells) round it: every cell
// whose centre is too close for a 0.2 mm track at 0.1 mm clearance is covered, and no covered cell's centre
// is further from the shape than that reach plus `overNm`.
void ExpectMarksAreTight(const WallShape& shape, const std::int64_t overNm, const std::string& what)
{
    constexpr std::int64_t k_cell = 25'000;
    constexpr std::int64_t k_halfWidth = 100'000;
    constexpr std::int64_t k_clearance = 100'000;
    constexpr std::int64_t k_reach = k_halfWidth + k_clearance;
    std::vector<MarkShape> marks;
    MarksOf(shape, k_reach, marks);
    const Box bounds = BoundsOf(shape);
    std::int64_t free = 0;
    std::int64_t closed = 0;
    for (std::int64_t y = bounds.min.y.GetValue() - (2 * k_reach);
         y <= bounds.max.y.GetValue() + (2 * k_reach); y += k_cell) {
        for (std::int64_t x = bounds.min.x.GetValue() - (2 * k_reach);
             x <= bounds.max.x.GetValue() + (2 * k_reach); x += k_cell) {
            const Point centre =
                P((x / k_cell * k_cell) + (k_cell / 2), (y / k_cell * k_cell) + (k_cell / 2));
            const bool isCovered =
                std::ranges::any_of(marks, [&](const MarkShape& mark) { return IsCovered(mark, centre); });
            const bool isTooClose = ShortOf(shape, centre, centre, 2 * k_halfWidth, k_clearance).has_value();
            ASSERT_FALSE(isTooClose && !isCovered) << what << ": a free cell too close at " << x << ", " << y;
            if (isCovered) {
                ASSERT_LE(GapNm(shape, centre, centre), k_reach + overNm) << what << " at " << x << ", " << y;
                ++closed;
            } else {
                ++free;
            }
        }
    }
    EXPECT_GT(closed, 0) << what;
    EXPECT_GT(free, 0) << what;
}

TEST(WallShapesTest, MarksCoverEveryCellTooCloseAndLittleMore)
{
    ExpectMarksAreTight(Circle(P(1'012'345, 2'000'001), 450'001), 1, "round pad");
    ExpectMarksAreTight(Line(P(0, 0), P(300'000, 0), 250'000), 1, "oval pad");
    ExpectMarksAreTight(Line(P(0, 0), P(1'234'567, 765'432), 150'000), 1, "drawn line");
    ExpectMarksAreTight(BoxShape({P(-140'000, -387'500), P(140'000, 387'500)}), 1, "box pad");
    ExpectMarksAreTight(RoundedBox(P(5'000'000, 5'000'000), 400'000, 125'000, 62'500), 1, "rounded box");
    ExpectMarksAreTight(Polygon({P(0, 0), P(700'000, 300'000), P(400'000, 1'000'000), P(-300'000, 700'000)}),
                        1, "turned box");
    // Text as KiCad's router has it: one outline, not convex (an "L").
    ExpectMarksAreTight(Polygon({P(0, 0), P(150'000, 0), P(150'000, 850'000), P(600'000, 850'000),
                                 P(600'000, 1'000'000), P(0, 1'000'000)}),
                        1, "text");
}

TEST(WallShapesTest, AnArcsChainCoversTheArcAndIsAtMostAbout1umWider)
{
    // A quarter arc of radius 3 mm, 0.2 mm wide, round (1, 1) mm.
    const Point centre = P(1'000'000, 1'000'000);
    const WallShape chain =
        ArcChain(centre, P(4'000'000, 1'000'000), P(1'000'000 + 2'121'320, 1'000'000 + 2'121'320),
                 P(1'000'000, 4'000'000), Nm(200'000));
    ASSERT_EQ(chain.kind, WallShapeKind::k_Chain);
    ASSERT_GE(chain.points.size(), 3U);
    // Points just outside the arc's true band (radius 3 mm ± 0.1 mm, + 1 nm) are inside the chain's band; and
    // points 1.1 µm further out are outside it.
    for (int k = 0; k <= 90; ++k) {
        const double angle = std::numbers::pi / 2.0 * k / 90.0;
        for (const double r : {3'100'000.0 - 1.0, 2'900'000.0 + 1.0}) {
            const Point on = P(1'000'000 + std::llround(r * std::cos(angle)),
                               1'000'000 + std::llround(r * std::sin(angle)));
            EXPECT_EQ(GapNm(chain, on, on), 0) << k;
        }
        const double far = 3'100'000.0 + 1'100.0;
        const Point out = P(1'000'000 + std::llround(far * std::cos(angle)),
                            1'000'000 + std::llround(far * std::sin(angle)));
        EXPECT_GT(GapNm(chain, out, out), 0) << k;
    }
    ExpectMarksAreTight(chain, 1, "arc");
}

TEST(WallShapesTest, TheSameAnswersEveryTime)
{
    const WallShape shape = RoundedBox(P(0, 0), 300'000, 100'000, 50'000);
    const std::optional<std::int64_t> first =
        ShortOf(shape, P(0, 210'000), P(400'000, 260'000), 200'000, 200'000);
    for (int k = 0; k < 3; ++k) {
        EXPECT_EQ(ShortOf(shape, P(0, 210'000), P(400'000, 260'000), 200'000, 200'000), first);
    }
}

TEST(WallShapesTest, ThePassesCallGivesEveryWallAPieceHits)
{
    const RoutingFacts facts = Facts();
    RoutingWalls walls;
    walls.walls.push_back(WallOf(WallKind::k_PadCopper, Circle(P(0, 0), 1'000'000), NetIndex{0}));
    walls.walls.push_back(WallOf(WallKind::k_Hole, Circle(P(0, 0), 600'000), NetIndex{0}));
    SearchCopper track;
    track.net = NetIndex{1};
    track.a = P(-2'000'000, 600'000);
    track.b = P(2'000'000, 600'000);
    track.widthNm = Nm(200'000);
    const std::vector<WallHit> trackHits = WallHitsOf(track, walls, facts);
    ASSERT_EQ(trackHits.size(), 2U); // the pad (touching: gap 0) and the hole (0.2 mm against 0.25 mm)
    EXPECT_EQ(trackHits[0].wall, 0U);
    EXPECT_EQ(trackHits[0].shortNm, 200'000);
    EXPECT_EQ(trackHits[1].shortNm, 50'000);
    SearchCopper via;
    via.kind = CopperKind::k_Via;
    via.net = NetIndex{0};
    via.a = P(3'000'000, 0);
    via.b = via.a;
    via.widthNm = Nm(600'000);
    via.drillNm = Nm(300'000);
    EXPECT_TRUE(WallHitsOf(via, walls, facts).empty());
}

TEST(WallShapesTest, CentreReachIsTheOneRuleWithTheWallsOwnClearanceAndNetTies)
{
    const RoutingFacts facts = Facts();
    Wall pad = WallOf(WallKind::k_PadCopper, Circle(P(0, 0), 1'000'000), NetIndex{0});
    SearchCopper track;
    track.net = NetIndex{1};
    track.widthNm = Nm(200'001); // an odd width: its half is rounded up
    EXPECT_EQ(CentreReachNm(pad, track, facts), 100'001 + 200'000);
    pad.clearanceNm = Nm(1'500'000); // the pad's own clearance, larger: it stays
    EXPECT_EQ(CentreReachNm(pad, track, facts), 100'001 + 1'500'000);
    pad.clearanceNm = Nm(127'000); // smaller than the search's own rule: the rule stays
    EXPECT_EQ(CentreReachNm(pad, track, facts), 100'001 + 200'000);
    track.layer = 1;
    pad.layers = 0b01; // F.Cu only, the track on B.Cu
    EXPECT_EQ(CentreReachNm(pad, track, facts), std::nullopt);
    // A net tie's copper asks nothing of the nets it ties in the reach (the search's marking), and asks as
    // any wall of other nets.
    Wall tie = WallOf(WallKind::k_DrawnCopper, BoxShape({P(0, 0), P(1'000'000, 200'000)}), std::nullopt);
    tie.tiedPads = {{NetIndex{1}, 0b11, BoxShape({P(0, -100'000), P(300'000, 300'000)})}};
    track.layer = 0;
    EXPECT_EQ(CentreReachNm(tie, track, facts), std::nullopt);
    track.net = NetIndex{0};
    EXPECT_EQ(CentreReachNm(tie, track, facts), 100'001 + 200'000);
    // The exact check frees a tied net's piece only on its tied pad, as KiCad does.
    RoutingWalls ties;
    ties.walls.push_back(tie);
    track.net = NetIndex{1};
    track.a = P(100'000, 100'000);
    track.b = P(200'000, 100'000); // on the tied pad
    EXPECT_FALSE(CheckCopper(ties, 0, track, facts).has_value());
    track.a = P(600'000, 100'000);
    track.b = P(700'000, 100'000); // on the tie's copper, off the pad
    EXPECT_TRUE(CheckCopper(ties, 0, track, facts).has_value());
    // A via against a pad's hole: the larger of copper (0.3 + 0.25) and hole to hole (0.15 + 0.25).
    const Wall hole = WallOf(WallKind::k_Hole, Circle(P(0, 0), 600'000), NetIndex{0});
    SearchCopper via;
    via.kind = CopperKind::k_Via;
    via.net = NetIndex{1};
    via.widthNm = Nm(600'000);
    via.drillNm = Nm(300'000);
    EXPECT_EQ(CentreReachNm(hole, via, facts), 300'000 + 250'000);
    via.net = NetIndex{0}; // its own net's hole: hole to hole only
    EXPECT_EQ(CentreReachNm(hole, via, facts), 150'000 + 250'000);
    // The exact check is ShortOf on that reach.
    RoutingWalls walls;
    walls.walls.push_back(hole);
    via.a = P(500'000, 0);
    via.b = via.a;
    const std::optional<WallHit> hit = CheckCopper(walls, 0, via, facts);
    ASSERT_TRUE(hit.has_value());
    EXPECT_TRUE(hit.value_or(WallHit{}).isHoleToHole);
    EXPECT_EQ(hit.value_or(WallHit{}).shortNm, ShortOf(hole.shape, via.a, via.b, 0, 400'000));
}

} // namespace
