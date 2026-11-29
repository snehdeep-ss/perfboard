// M7b-T12: SpotBetween (solvers/CopperTouch.hpp), where the memory of crowded places is raised (the M7b
// plan's "T12 rule, part 1", point 2): two tracks that cross give the crossing point; two parallel tracks the
// point halfway between them; a via and a track the point halfway between the via's centre and the nearest
// point of the line; a track of no length the same as a via. Swapping the two gives the same spot where the
// shapes are alike seen from both; where several places are as near, the header's order picks, and swapping
// can then give another spot (pinned below).

#include "perfboard/solvers/CopperTouch.hpp"

#include "HandBoards.hpp"
#include "RoutePassesFixture.hpp"

#include <gtest/gtest.h>

namespace {

using perfboard::core::Nm;
using namespace perfboard::model;
using namespace perfboard::solvers;
using perfboard::solvers::test::Mm;
using perfboard::solvers::test::passes::Track;
using perfboard::solvers::test::passes::Via;

constexpr std::size_t k_front = 0;

TEST(SpotBetween, TwoTracksThatCrossGiveTheCrossingPoint)
{
    const SearchCopper across = Track(0, k_front, Mm(0, 0), Mm(10, 0));
    const SearchCopper down = Track(1, k_front, Mm(4, -5), Mm(4, 3));
    EXPECT_EQ(SpotBetween(across, down), Mm(4, 0));
    EXPECT_EQ(SpotBetween(down, across), Mm(4, 0));

    // Two lines at 45°: (0, 0) to (10, 10) and (0, 6) to (6, 0) cross at (3, 3).
    const SearchCopper rising = Track(0, k_front, Mm(0, 0), Mm(10, 10));
    const SearchCopper falling = Track(1, k_front, Mm(0, 6), Mm(6, 0));
    EXPECT_EQ(SpotBetween(rising, falling), Mm(3, 3));
    EXPECT_EQ(SpotBetween(falling, rising), Mm(3, 3));
}

TEST(SpotBetween, ACrossingPointOffTheNanometreGridIsRoundedToWholeNanometres)
{
    // (0, 0) to (3, 1) nm and (0, 1) to (3, 0) nm cross at (1.5, 0.5) nm: rounded half away from nothing.
    const SearchCopper one = Track(0, k_front, Point{Nm(0), Nm(0)}, Point{Nm(3), Nm(1)});
    const SearchCopper other = Track(1, k_front, Point{Nm(0), Nm(1)}, Point{Nm(3), Nm(0)});
    EXPECT_EQ(SpotBetween(one, other), (Point{Nm(2), Nm(1)}));
}

TEST(SpotBetween, AnEndOnTheOtherLineIsTheSpot)
{
    const SearchCopper across = Track(0, k_front, Mm(0, 0), Mm(10, 0));
    const SearchCopper touching = Track(1, k_front, Mm(6, 0), Mm(6, 4)); // a T: its end on the line
    EXPECT_EQ(SpotBetween(across, touching), Mm(6, 0));
    EXPECT_EQ(SpotBetween(touching, across), Mm(6, 0));
}

TEST(SpotBetween, TwoParallelTracksGiveAPointHalfwayBetweenThem)
{
    // Side by side over the same length: halfway between their first ends (the header's order).
    const SearchCopper lower = Track(0, k_front, Mm(0, 0), Mm(10, 0));
    const SearchCopper upper = Track(1, k_front, Mm(0, 2), Mm(10, 2));
    EXPECT_EQ(SpotBetween(lower, upper), Mm(0, 1));
    EXPECT_EQ(SpotBetween(upper, lower), Mm(0, 1));

    // Shifted along: they overlap from x = 4 to 10 mm, and every point there is as near. The first end in
    // the header's order that is as near picks: `one`'s second end (10, 0) first, so the spot is (10, 1);
    // swapped, `one` is the upper track and its first end (4, 2) picks (4, 1). Not the same spot: both lie
    // halfway between the lines, at the two ends of the stretch where they run side by side.
    const SearchCopper shifted = Track(1, k_front, Mm(4, 2), Mm(14, 2));
    EXPECT_EQ(SpotBetween(lower, shifted), Mm(10, 1));
    EXPECT_EQ(SpotBetween(shifted, lower), Mm(4, 1));
}

TEST(SpotBetween, AViaAndATrackGiveThePointHalfwayToTheNearestPointOfTheLine)
{
    const SearchCopper line = Track(0, k_front, Mm(0, 0), Mm(10, 0));
    const SearchCopper above = Via(1, Mm(5, 3));
    EXPECT_EQ(SpotBetween(line, above), Mm(5, 1.5));
    EXPECT_EQ(SpotBetween(above, line), Mm(5, 1.5));

    // Past the line's end: the nearest point of the line is its end.
    const SearchCopper beyond = Via(1, Mm(14, 3));
    EXPECT_EQ(SpotBetween(line, beyond), Mm(12, 1.5));
    EXPECT_EQ(SpotBetween(beyond, line), Mm(12, 1.5));

    // Two vias: halfway between their centres.
    EXPECT_EQ(SpotBetween(Via(0, Mm(1, 1)), Via(1, Mm(2, 3))), Mm(1.5, 2));
}

TEST(SpotBetween, ATrackOfNoLengthIsTakenAsItsOnePoint)
{
    const SearchCopper line = Track(0, k_front, Mm(0, 0), Mm(10, 0));
    const SearchCopper dot = Track(1, k_front, Mm(3, 3), Mm(3, 3));
    EXPECT_EQ(SpotBetween(line, dot), Mm(3, 1.5));
    EXPECT_EQ(SpotBetween(dot, line), Mm(3, 1.5));

    const SearchCopper onTheLine = Track(1, k_front, Mm(7, 0), Mm(7, 0));
    EXPECT_EQ(SpotBetween(line, onTheLine), Mm(7, 0));
    EXPECT_EQ(SpotBetween(onTheLine, line), Mm(7, 0));

    EXPECT_EQ(SpotBetween(dot, dot), Mm(3, 3));
}

} // namespace
