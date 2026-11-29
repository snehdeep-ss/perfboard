// model Regions (M4-T10, D1-T4): points and boxes against rule-area outlines and the board outline, exactly:
// edges and vertices count as inside, a concave (U-shaped) outline, two outlines, a notch reaching into a
// box, holes, a box exactly over a hole, coordinates near KiCad's 32-bit limit; box-in-outline against a
// brute-force check of every point on a fine lattice (notched, arc and holed outlines); OutlineTest against
// the exact test; the outline's area with holes, islands and separate boards (D1-T17d).

#include "perfboard/model/Regions.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <gtest/gtest.h>
#include <numbers>
#include <random>
#include <vector>

namespace {

using perfboard::core::Nm;
using namespace perfboard::model;

Point P(const std::int64_t x, const std::int64_t y)
{
    return {Nm(x), Nm(y)};
}

Box B(const std::int64_t x0, const std::int64_t y0, const std::int64_t x1, const std::int64_t y1)
{
    return {P(x0, y0), P(x1, y1)};
}

RuleArea Area(std::vector<std::vector<Point>> outlines)
{
    RuleArea area;
    area.outlines = std::move(outlines);
    return area;
}

// A U opening upwards (y down, as KiCad): 0..30 wide, 0..20 tall, with a notch 10..20 wide from the top to
// y 10.
RuleArea U()
{
    return Area({{P(0, 0), P(10, 0), P(10, 10), P(20, 10), P(20, 0), P(30, 0), P(30, 20), P(0, 20)}});
}

TEST(RegionsTest, PointsOnEdgesAndVerticesAreInside)
{
    const RuleArea square = Area({{P(0, 0), P(10, 0), P(10, 10), P(0, 10)}});
    EXPECT_TRUE(IsInside(square, P(5, 5)));
    EXPECT_TRUE(IsInside(square, P(0, 5)));   // on an edge
    EXPECT_TRUE(IsInside(square, P(10, 10))); // a vertex
    EXPECT_FALSE(IsInside(square, P(11, 5)));
    EXPECT_FALSE(IsInside(square, P(-1, -1)));
}

TEST(RegionsTest, AConcaveOutlineHasItsNotchOutside)
{
    const RuleArea u = U();
    EXPECT_TRUE(IsInside(u, P(5, 5)));   // left arm
    EXPECT_TRUE(IsInside(u, P(25, 5)));  // right arm
    EXPECT_FALSE(IsInside(u, P(15, 5))); // in the notch
    EXPECT_TRUE(IsInside(u, P(15, 10))); // the notch's floor is an edge
    EXPECT_TRUE(IsInside(u, P(15, 15))); // below the notch
}

TEST(RegionsTest, TwoOutlinesAndTooShortOnes)
{
    const RuleArea two =
        Area({{P(0, 0), P(10, 0), P(10, 10), P(0, 10)}, {P(20, 0), P(30, 0), P(30, 10), P(20, 10)}});
    EXPECT_TRUE(IsInside(two, P(5, 5)));
    EXPECT_TRUE(IsInside(two, P(25, 5)));
    EXPECT_FALSE(IsInside(two, P(15, 5)));
    EXPECT_FALSE(IsInside(Area({{P(0, 0), P(10, 10)}}), P(5, 5))); // fewer than 3 points: no area
    EXPECT_FALSE(IsInside(Area({}), P(0, 0)));
}

TEST(RegionsTest, ABoxCoveringANotchIsNotInsideEvenWithItsCornersInside)
{
    const RuleArea u = U();
    EXPECT_TRUE(IsBoxInside(u, B(2, 2, 8, 18)));     // in the left arm
    EXPECT_TRUE(IsBoxInside(u, B(0, 10, 30, 20)));   // the bottom bar, edges on the outline
    EXPECT_FALSE(IsBoxInside(u, B(5, 5, 25, 15)));   // all four corners inside, but the notch reaches in
    EXPECT_FALSE(IsBoxInside(u, B(25, 15, 35, 18))); // sticks out on the right
}

TEST(RegionsTest, TouchesFindsAnyCommonPoint)
{
    const RuleArea u = U();
    EXPECT_FALSE(Touches(u, B(12, 2, 18, 8)));  // wholly in the notch
    EXPECT_TRUE(Touches(u, B(12, 2, 18, 10)));  // reaches the notch's floor
    EXPECT_TRUE(Touches(u, B(-5, -5, 35, 25))); // the whole area inside the box
    EXPECT_TRUE(Touches(u, B(30, 20, 40, 30))); // only a corner point in common
    EXPECT_FALSE(Touches(u, B(31, 0, 40, 30)));
}

TEST(RegionsTest, CoordinatesNearKicadsLimitStayExact)
{
    constexpr std::int64_t k_far = 2'100'000'000; // about KiCad's 32-bit limit (2,147 mm)
    const RuleArea big = Area({{P(-k_far, -k_far), P(k_far, -k_far), P(k_far, k_far), P(-k_far, k_far)}});
    EXPECT_TRUE(IsInside(big, P(k_far, 0)));
    EXPECT_FALSE(IsInside(big, P(k_far + 1, 0)));
    EXPECT_TRUE(IsBoxInside(big, B(-k_far, -k_far, k_far, k_far)));
    EXPECT_FALSE(IsBoxInside(big, B(-k_far, -k_far, k_far + 1, k_far)));
}

TEST(RegionsTest, ABoxExactlyOverAnAreasGapIsNotInside)
{
    // Two areas side by side leave a 10 x 10 gap between their arms; a box that is exactly the gap has all
    // its corners and sides on the areas' edges, but its inside is outside.
    const RuleArea arms = Area({{P(0, 0), P(10, 0), P(10, 10), P(0, 10)},
                                {P(20, 0), P(30, 0), P(30, 10), P(20, 10)},
                                {P(0, 10), P(30, 10), P(30, 20), P(0, 20)},
                                {P(0, -10), P(30, -10), P(30, 0), P(0, 0)}});
    EXPECT_FALSE(IsBoxInside(arms, B(10, 0, 20, 10)));
    EXPECT_TRUE(IsBoxInside(arms, B(0, 0, 10, 10)));
}

using Rings = std::vector<std::vector<Point>>;

// A 30 x 20 board with a 10 x 10 square hole at (10..20, 5..15).
Rings HoledBoard()
{
    return {{P(0, 0), P(30, 0), P(30, 20), P(0, 20)}, {P(10, 5), P(20, 5), P(20, 15), P(10, 15)}};
}

TEST(OutlineRingsTest, HolesAreOffTheBoardAndTheirEdgesOn)
{
    const Rings board = HoledBoard();
    EXPECT_TRUE(IsInsideRings(board, P(5, 5)));
    EXPECT_FALSE(IsInsideRings(board, P(15, 10))); // in the hole
    EXPECT_TRUE(IsInsideRings(board, P(10, 10)));  // on the hole's edge
    EXPECT_TRUE(IsInsideRings(board, P(20, 15)));  // a corner of the hole
    EXPECT_FALSE(IsInsideRings(board, P(31, 10)));
    EXPECT_FALSE(IsInsideRings({}, P(0, 0))); // no outline: no board
}

TEST(OutlineRingsTest, TheAreaTakesHolesOutAndAddsSeparateBoards)
{
    EXPECT_DOUBLE_EQ(OutlineAreaNm2(HoledBoard()), 30.0 * 20.0 - 10.0 * 10.0);
    // the same rings the other way round, and a second board beside the first
    Rings two = {{P(0, 20), P(30, 20), P(30, 0), P(0, 0)},
                 {P(10, 5), P(20, 5), P(20, 15), P(10, 15)},
                 {P(40, 0), P(50, 0), P(50, 10), P(40, 10)}};
    EXPECT_DOUBLE_EQ(OutlineAreaNm2(two), 500.0 + 100.0);
    // an island inside the hole is board again
    two.push_back({P(12, 7), P(18, 7), P(18, 13), P(12, 13)});
    EXPECT_DOUBLE_EQ(OutlineAreaNm2(two), 500.0 + 100.0 + 36.0);
    EXPECT_DOUBLE_EQ(OutlineAreaNm2({}), 0.0);
    EXPECT_DOUBLE_EQ(OutlineAreaNm2(Rings{{P(0, 0), P(10, 0)}}), 0.0); // too short to be a ring
    // a board out to KiCad's 32-bit limit (2 m each way from 0, in nm): twice its area passes 64 bits
    const std::int64_t m = 2'000'000'000;
    EXPECT_DOUBLE_EQ(OutlineAreaNm2(Rings{{P(-m, -m), P(m, -m), P(m, m), P(-m, m)}}), 1.6e19);
}

TEST(OutlineRingsTest, ABoxIsOnTheBoardOnlyIfNoHoleOrNotchReachesIn)
{
    const Rings board = HoledBoard();
    EXPECT_TRUE(IsBoxInsideRings(board, B(0, 0, 30, 5)));     // the strip above the hole, edges on edges
    EXPECT_TRUE(IsBoxInsideRings(board, B(1, 1, 9, 19)));     // left of the hole
    EXPECT_FALSE(IsBoxInsideRings(board, B(5, 2, 25, 18)));   // around the hole: corners on, the hole inside
    EXPECT_FALSE(IsBoxInsideRings(board, B(10, 5, 20, 15)));  // exactly the hole: corners and sides on edges
    EXPECT_FALSE(IsBoxInsideRings(board, B(12, 7, 18, 13)));  // inside the hole
    EXPECT_FALSE(IsBoxInsideRings(board, B(25, 10, 31, 12))); // sticks out on the right
    // A box with no inside: its ends and its middle.
    EXPECT_TRUE(IsBoxInsideRings(board, B(2, 2, 2, 2)));
    EXPECT_FALSE(IsBoxInsideRings(board, B(15, 10, 15, 10)));
    EXPECT_FALSE(IsBoxInsideRings(board, B(5, 10, 25, 10))); // a line across the hole: its middle is in it
}

TEST(OutlineRingsTest, CoordinatesNearKicadsLimitStayExact)
{
    constexpr std::int64_t k_far = 2'147'483'647; // KiCad's largest coordinate: doubled, still exact
    const Rings big{{P(-k_far, -k_far), P(k_far, -k_far), P(k_far, k_far), P(-k_far, k_far)}};
    EXPECT_TRUE(IsBoxInsideRings(big, B(-k_far, -k_far, k_far, k_far)));
    EXPECT_TRUE(IsBoxInsideRings(big, B(k_far - 1, k_far - 1, k_far, k_far)));
    EXPECT_FALSE(IsBoxInsideRings(big, B(k_far - 1, 0, k_far + 1, 1)));
    const OutlineTest fast(big, Nm(1'000'000));
    EXPECT_TRUE(fast.IsBoxInside(B(-k_far, -k_far, k_far, k_far)));
    EXPECT_FALSE(fast.IsBoxInside(B(k_far - 1, 0, k_far + 1, 1)));
}

// The outlines of the brute-force tests, in small units.
// A 64 x 48 board with a square notch and a 45° notch in its top edge and a 45° hole (a diamond); every
// corner on a multiple of 4.
Rings NotchedBoard()
{
    return {{P(0, 0), P(16, 0), P(16, 12), P(28, 12), P(28, 0), P(40, 0), P(48, 8), P(56, 0), P(64, 0),
             P(64, 48), P(0, 48)},
            {P(32, 24), P(40, 32), P(32, 40), P(24, 32)}};
}

// Points along an arc (y grows downwards, angles as in maths on x and y), both ends included, each rounded to
// a whole unit: as KiCad turns an arc into short lines.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): centre, radius, then the angles, as in maths
std::vector<Point> ArcPoints(const double cx, const double cy, const double r, const double fromDegrees,
                             const double toDegrees, const int steps)
{
    std::vector<Point> points;
    for (int i = 0; i <= steps; ++i) {
        const double a = (fromDegrees + (toDegrees - fromDegrees) * i / steps) * std::numbers::pi / 180.0;
        points.push_back(P(std::lround(cx + r * std::cos(a)), std::lround(cy + r * std::sin(a))));
    }
    return points;
}

// A 64 x 48 board with rounded corners (radius 12), a round bite out of its top edge (radius 10, going into
// the board) and a round hole (radius 8).
Rings ArcBoard()
{
    std::vector<Point> ring;
    for (const std::vector<Point>& arc :
         {ArcPoints(12, 12, 12, 180, 270, 8), ArcPoints(32, 0, 10, 180, 0, 12),
          ArcPoints(52, 12, 12, 270, 360, 8), ArcPoints(52, 36, 12, 0, 90, 8),
          ArcPoints(12, 36, 12, 90, 180, 8)}) {
        ring.insert(ring.end(), arc.begin(), arc.end());
    }
    std::vector<Point> hole = ArcPoints(32, 30, 8, 0, 360, 16);
    hole.pop_back(); // the last point is the first again
    return {ring, hole};
}

Rings Scaled(const Rings& rings, const std::int64_t scale)
{
    Rings scaled = rings;
    for (std::vector<Point>& ring : scaled) {
        for (Point& point : ring) {
            point = {point.x * scale, point.y * scale};
        }
    }
    return scaled;
}

// Every point of the box on a lattice `scale` times finer than the units (the rings already scaled by it),
// each tested alone.
bool IsBoxOnByBruteForce(const Rings& scaledRings, const Box& box, const std::int64_t scale)
{
    for (std::int64_t x = box.min.x.GetValue() * scale; x <= box.max.x.GetValue() * scale; ++x) {
        for (std::int64_t y = box.min.y.GetValue() * scale; y <= box.max.y.GetValue() * scale; ++y) {
            if (!IsInsideRings(scaledRings, P(x, y))) {
                return false;
            }
        }
    }
    return true;
}

// A box somewhere over the rings' board or a little past it, `minSide` to a quarter of the board's width a
// side.
Box RandomBox(std::mt19937_64& rng, const Rings& rings, const std::int64_t minSide)
{
    const auto draw = [&rng](const std::int64_t low, const std::int64_t high) {
        return low + static_cast<std::int64_t>(rng() % static_cast<std::uint64_t>(high - low + 1));
    };
    std::int64_t width = 0;
    std::int64_t height = 0;
    for (const Point& point : rings.front()) {
        width = std::max(width, point.x.GetValue());
        height = std::max(height, point.y.GetValue());
    }
    const std::int64_t x = draw(-4, width + 2);
    const std::int64_t y = draw(-4, height + 2);
    const std::int64_t side = std::max<std::int64_t>(width / 4, minSide);
    return B(x, y, x + draw(minSide, side), y + draw(minSide, side));
}

TEST(OutlineRingsTest, BoxInsideEqualsABruteForceCheckOnNotchedArcAndHoledOutlines)
{
    constexpr std::int64_t k_scale = 8; // 8 lattice points per unit each way
    std::mt19937_64 rng(11);            // NOLINT(cert-msc32-c,cert-msc51-cpp): a fixed seed is the point
    for (const Rings& rings : {NotchedBoard(), ArcBoard(), HoledBoard()}) {
        const Rings scaled = Scaled(rings, k_scale);
        int on = 0;
        for (int i = 0; i < 400; ++i) {
            const Box box = RandomBox(rng, rings, 1); // with an inside: see Regions.hpp for boxes without one
            const bool isOn = IsBoxInsideRings(rings, box);
            ASSERT_EQ(isOn, IsBoxOnByBruteForce(scaled, box, k_scale))
                << "box " << box.min.x.GetValue() << "," << box.min.y.GetValue() << " "
                << box.max.x.GetValue() << "," << box.max.y.GetValue();
            on += isOn ? 1 : 0;
        }
        EXPECT_GT(on, 40); // both answers come up often
        EXPECT_LT(on, 360);
    }
}

TEST(OutlineTestTest, TheFastTestEqualsTheExactOneAtAnyCellSize)
{
    std::mt19937_64 rng(12); // NOLINT(cert-msc32-c,cert-msc51-cpp): a fixed seed is the point
    for (const Rings& rings : {NotchedBoard(), ArcBoard(), HoledBoard()}) {
        for (const std::int64_t cell : {1, 3, 7, 20, 100}) {
            const OutlineTest fast(rings, Nm(cell));
            for (int i = 0; i < 2000; ++i) {
                const Box box = RandomBox(rng, rings, 0); // boxes with no inside too
                ASSERT_EQ(fast.IsBoxInside(box), IsBoxInsideRings(rings, box))
                    << "cell " << cell << ", box " << box.min.x.GetValue() << "," << box.min.y.GetValue()
                    << " " << box.max.x.GetValue() << "," << box.max.y.GetValue();
            }
        }
    }
}

TEST(OutlineTestTest, AtBoardSizeTooWithCellsOfEveryKind)
{
    constexpr std::int64_t k_unitNm = 250'000; // the 64 x 48 board becomes 16 x 12 mm
    std::mt19937_64 rng(13); // NOLINT(cert-msc32-c,cert-msc51-cpp): a fixed seed is the point
    for (const Rings& small : {NotchedBoard(), ArcBoard()}) {
        const Rings rings = Scaled(small, k_unitNm);
        const OutlineTest fast(rings, Nm(500'000));
        const OutlineTest::CellCounts cells = fast.CountCells();
        EXPECT_GT(cells.on, 0);
        EXPECT_GT(cells.off, 0);
        EXPECT_GT(cells.edge, 0);
        for (int i = 0; i < 4000; ++i) {
            const auto draw = [&rng](const std::int64_t range) {
                return static_cast<std::int64_t>(rng() % static_cast<std::uint64_t>(range));
            };
            const std::int64_t x = draw(17'000'000) - 500'000;
            const std::int64_t y = draw(13'000'000) - 500'000;
            const Box box = B(x, y, x + draw(3'000'000), y + draw(3'000'000));
            ASSERT_EQ(fast.IsBoxInside(box), IsBoxInsideRings(rings, box)) << "box " << i;
        }
    }
}

TEST(OutlineTestTest, ForAnAreaWithOneOutlineItEqualsTheAreasOwnTest)
{
    const RuleArea u = U(); // the scorer's fast test for a placement area with one outline (Score.hpp)
    const OutlineTest fast(u.outlines, Nm(4));
    std::mt19937_64 rng(14); // NOLINT(cert-msc32-c,cert-msc51-cpp): a fixed seed is the point
    for (int i = 0; i < 2000; ++i) {
        const Box box = RandomBox(rng, u.outlines, 0);
        ASSERT_EQ(fast.IsBoxInside(box), IsBoxInside(u, box)) << "box " << i;
    }
}

TEST(OutlineTestTest, FurthestOutIsTheBoardEdgeStraightOutFromASpan)
{
    const OutlineTest board(NotchedBoard(), Nm(4)); // 64 x 48, a square notch at x 16..28 down to y 12
    EXPECT_EQ(board.FurthestOut(BoardEdge::k_Bottom, Nm(10), Nm(20)), Nm(48));
    EXPECT_EQ(board.FurthestOut(BoardEdge::k_Top, Nm(18), Nm(26)), Nm(12)); // under the notch: its floor
    EXPECT_EQ(board.FurthestOut(BoardEdge::k_Top, Nm(10), Nm(20)), Nm(0));  // partly beside it: the top edge
    EXPECT_EQ(board.FurthestOut(BoardEdge::k_Top, Nm(42), Nm(46)), Nm(2));  // in the 45° notch, cut at x 42
    EXPECT_EQ(board.FurthestOut(BoardEdge::k_Left, Nm(10), Nm(20)), Nm(0));
    EXPECT_EQ(board.FurthestOut(BoardEdge::k_Right, Nm(0), Nm(4)), Nm(64));
    EXPECT_FALSE(board.FurthestOut(BoardEdge::k_Left, Nm(100), Nm(110)).has_value()); // beside the board
    EXPECT_FALSE(OutlineTest({}, Nm(1)).FurthestOut(BoardEdge::k_Left, Nm(0), Nm(1)).has_value());
}

TEST(OutlineTestTest, WithNoOutlineEveryBoxIsOnTheBoard)
{
    const OutlineTest none({}, Nm(1));
    EXPECT_TRUE(none.IsBoxInside(B(-5, -5, 5, 5)));
    EXPECT_EQ(none.GetBytes(), 0U);
}

} // namespace
