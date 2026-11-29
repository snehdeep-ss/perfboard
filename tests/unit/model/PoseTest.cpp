// model::Pose (M4-T4): KiCad's exact pad math, the search form, the flip rule, the angle folds.
// The odd-angle values were worked out by hand with KiCad's steps (scale, RotatePoint, anchor, KiROUND, in
// Python with the same C maths library); M4-T5 checks the same code against KiCad itself on every board.

#include "perfboard/model/Pose.hpp"

#include <array>
#include <gtest/gtest.h>

namespace {

using perfboard::core::Ddeg;
using perfboard::core::Nm;
using namespace perfboard::model;

Point P(const std::int64_t x, const std::int64_t y)
{
    return {Nm(x), Nm(y)};
}

TEST(PoseTest, QuarterTurnsAreWholeNumbersAndSearchEqualsExact)
{
    const Point lib = P(1'000'000, -270'000);
    const Point anchor = P(50'000'000, 20'000'000);
    struct Case
    {
        int ddeg = 0;
        Point expected;
    };
    const std::array<Case, 5> cases{{{0, P(51'000'000, 19'730'000)},
                                     {900, P(49'730'000, 19'000'000)}, // KiCad: (x, y) → (y, -x)
                                     {1800, P(49'000'000, 20'270'000)},
                                     {-900, P(50'270'000, 21'000'000)},
                                     {2700, P(50'270'000, 21'000'000)}}}; // 270° is -90°
    for (const auto& c : cases) {
        SCOPED_TRACE(c.ddeg);
        EXPECT_EQ(ApplySearch(lib, {anchor, Ddeg(c.ddeg)}), c.expected);
        EXPECT_EQ(ApplyExact(lib, {anchor, c.ddeg / 10.0, 1.0, 1.0}), c.expected);
    }
}

TEST(PoseTest, FourQuarterTurnsAndTwoFlipsGiveBackTheStart)
{
    const Point start = P(1'234'567, -7'654'321);
    Point p = start;
    for (int i = 0; i < 4; ++i) {
        p = ApplySearch(p, {P(0, 0), Ddeg(900)});
    }
    EXPECT_EQ(p, start);
    EXPECT_EQ(FlipLib(FlipLib(start)), start);
    EXPECT_EQ(FlipLib(start), P(1'234'567, 7'654'321));
    for (const double angle : {0.0, 33.3, 90.0, 180.0, -180.0, -123.4}) {
        SCOPED_TRACE(angle);
        EXPECT_EQ(FlipAngle(FlipAngle(angle)), Normalize180(angle)); // exactly, not to a few last bits
    }
    EXPECT_EQ(FlipAngle(90.0), -90.0);
    EXPECT_EQ(FlipAngle(180.0), 180.0); // -180 folds to 180, as KiCad's Normalize180
}

TEST(PoseTest, OddAnglesAndScaleFollowKicadsSteps)
{
    const Point lib = P(1'000'000, 500'000);
    const Point anchor = P(10'000'000, 20'000'000);
    // 11110318.770367336, 19868880.862686004 before rounding
    EXPECT_EQ(ApplyExact(lib, {anchor, 33.3, 1.0, 1.0}), P(11'110'319, 19'868'881));
    EXPECT_EQ(ApplySearch(lib, {anchor, Ddeg(333)}), P(11'110'319, 19'868'881));
    // Scaled 1.5 first, then turned: 11665478.155551005, 19803321.294029005
    EXPECT_EQ(ApplyExact(lib, {anchor, 33.3, 1.5, 1.5}), P(11'665'478, 19'803'321));
    // A negative angle is first folded into [0, 360) (236.6°): 337964.293..., -2819624.112...
    EXPECT_EQ(ApplyExact(P(-2'540'000, 1'270'000), {P(0, 0), -123.4, 1.0, 1.0}), P(337'964, -2'819'624));
}

TEST(PoseTest, AFlippedPartLandsWhereKicadPutsIt)
{
    // A flip about the anchor: lib y negated, angle negated and folded (PAD::Flip, FOOTPRINT::Flip).
    const Point lib = P(1'000'000, 500'000);
    const Point anchor = P(10'000'000, 20'000'000);
    // 33.3° flipped is -33.3°: 11110318.770367336, 20131119.137313996 before rounding
    EXPECT_EQ(ApplyExact(FlipLib(lib), {anchor, FlipAngle(33.3), 1.0, 1.0}), P(11'110'319, 20'131'119));
    // 90° flipped is -90°: (x, -y) turned by 270° is (y, x): exact
    EXPECT_EQ(ApplyExact(FlipLib(lib), {anchor, FlipAngle(90.0), 1.0, 1.0}), P(10'500'000, 21'000'000));
    EXPECT_EQ(ApplySearch(FlipLib(lib), {anchor, Ddeg(-900)}), P(10'500'000, 21'000'000));
}

TEST(PoseTest, FortyFiveDegreesUsesKicadsExactSineAndCosine)
{
    // sqrt(2)/2 exactly, as EDA_ANGLE::Sin / Cos: 707106.7811865476, -707106.7811865476 before rounding
    EXPECT_EQ(ApplyExact(P(1'000'000, 0), {P(0, 0), 45.0, 1.0, 1.0}), P(707'107, -707'107));
    EXPECT_EQ(ApplySearch(P(1'000'000, 0), {P(0, 0), Ddeg(450)}), P(707'107, -707'107));
}

TEST(PoseTest, InverseApplyUndoesApplyExactly)
{
    // Back into the part's frame, no rounding: for 90° steps and scale 1 it gives whole numbers back exactly.
    const ExactPose quarter{P(10'000'000, 20'000'000), 90.0, 1.0, 1.0};
    const PointD back = InverseApplyExact(ApplyExact(P(1'000'000, -500'000), quarter), quarter);
    EXPECT_EQ(back.x, 1'000'000.0);
    EXPECT_EQ(back.y, -500'000.0);
    // At an odd angle and a scale it comes back within the rounding of the forward step (under 1 nm).
    const ExactPose odd{P(10'000'000, 20'000'000), 33.3, 1.5, 1.5};
    const PointD near = InverseApplyExact(ApplyExact(P(1'000'000, 500'000), odd), odd);
    EXPECT_NEAR(near.x, 1'000'000.0, 1.0);
    EXPECT_NEAR(near.y, 500'000.0, 1.0);
}

TEST(PoseTest, RoundingIsHalfAwayFromZeroLikeKiround)
{
    EXPECT_EQ(KicadRound(0.5), 1);
    EXPECT_EQ(KicadRound(-0.5), -1);
    EXPECT_EQ(KicadRound(2.5), 3);
    EXPECT_EQ(KicadRound(-2.5), -3);
    EXPECT_EQ(KicadRound(1e12), 2'147'483'647); // limited to 32 bits, as KiROUND's default int
    EXPECT_EQ(KicadRound(-1e12), -2'147'483'648);
    // Through the transform: scale 0.5 makes 1 nm into 0.5 nm.
    EXPECT_EQ(ApplyExact(P(1, -1), {P(0, 0), 0.0, 0.5, 0.5}), P(1, -1));
}

TEST(PoseTest, AnglesFoldLikeKicad)
{
    EXPECT_EQ(Normalize360(-90.0), 270.0);
    EXPECT_EQ(Normalize360(720.0), 0.0);
    EXPECT_EQ(Normalize360(360.0), 0.0);
    EXPECT_EQ(Normalize180(270.0), -90.0);
    EXPECT_EQ(Normalize180(-180.0), 180.0);
    EXPECT_EQ(NormalizeDdeg(Ddeg(-1800)), Ddeg(1800));
    EXPECT_EQ(NormalizeDdeg(Ddeg(2700)), Ddeg(-900));
    EXPECT_EQ(NormalizeDdeg(Ddeg(3600)), Ddeg(0));
    EXPECT_EQ(NormalizeDdeg(Ddeg(-4500)), Ddeg(-900));
}

TEST(PoseTest, BoxAtTurnsTheCornersAndGrowsAtOddAngles)
{
    const Box lib{P(-1'000'000, -500'000), P(1'000'000, 500'000)};
    EXPECT_EQ(BoxAt(lib, {P(0, 0), Ddeg(900)}), (Box{P(-500'000, -1'000'000), P(500'000, 1'000'000)}));
    const Box turned = BoxAt(lib, {P(0, 0), Ddeg(450)});
    EXPECT_GT(turned.max.x.GetValue(), 1'000'000); // the box of a turned box: never smaller
    EXPECT_GT(turned.max.y.GetValue(), 500'000);
}

} // namespace
