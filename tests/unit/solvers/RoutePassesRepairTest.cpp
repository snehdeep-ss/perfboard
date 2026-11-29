// M7b-T10b: RoutePasses' repair after a new wall (solvers::RoutePasses::RunRepair; the M7b plan's "T10b
// rule", point 4), on the hand-made board of RoutePassesFixture.hpp. A keep-clear ring put up after the
// route: only the copper too near it is taken out, only the connections that opened are drawn again, round
// it; the counts still add up; a stop that has come takes nothing out, and one that comes after the take-out
// leaves the connection open and counted; copper too near an older wall is not the repair's matter; a pad the
// route found walled off is still counted after a repair elsewhere; and a ring over another net's pad closes
// that pad (BACKLOG B408). Not pinned here: a repair's own try that opens another connection (BACKLOG B410).

#include "HandBoards.hpp"
#include "RoutePassesFixture.hpp"
#include "perfboard/model/RoutingWalls.hpp"
#include "perfboard/solvers/RoutePasses.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <utility>
#include <vector>

namespace {

using perfboard::core::Nm;
using namespace perfboard::model;
using namespace perfboard::solvers;
using namespace perfboard::solvers::test::passes;
using perfboard::solvers::test::Mm;
using perfboard::solvers::test::MmBox;

// A keep-clear ring that comes after the route (M7b-T10b): a box on F.Cu with 0.3 mm of clearance of its
// own, as the engine adds one round a starved pad; net 1's (round its pad D) unless told otherwise.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): a box, then whose ring: the net and its pad
Wall RingWall(const Box& box, const std::uint32_t net = 1, const std::uint32_t pad = 2)
{
    Wall wall;
    wall.kind = WallKind::k_ThermalRing;
    wall.shape.kind = WallShapeKind::k_Box;
    wall.shape.box = box;
    wall.layers = 0b01;
    wall.net = NetIndex{net};
    wall.pad = PadIndex{pad};
    wall.clearanceNm = Nm(300'000);
    return wall;
}

// M7b-T10b: a ring put up after the route, as kernel::OwnRoute puts one up: into the walls every search and
// check sees (`all`), and alone into the walls the repair is told are new.
struct NewRing
{
    NewRing(RoutingWalls& all, const Wall& ring, const RoutingFacts& facts) : check(added, facts)
    {
        added.walls.push_back(ring);
        all.walls.push_back(ring);
    }

    RoutingWalls added;
    ShapeWalls check;
};

// Connection 0 (A to B) drawn straight on F.Cu, for the repair's tests: with no wall yet and only that
// connection tried, unless told otherwise. The members' order matters: the job points at the walls and the
// tried list, the passes at all of them.
struct DrawnStraight
{
    explicit DrawnStraight(std::vector<Wall> wallsAtStart = {}, std::vector<std::uint8_t> tried = {1, 0})
        : onlyFirst(std::move(tried))
    {
        walls.walls = std::move(wallsAtStart);
        passes.Run(NeverStop);
        EXPECT_TRUE(store.AreJoined(PadIndex{0}, PadIndex{1}));
    }

    [[nodiscard]] PassJob StraightJob() const
    {
        PassJob made = fixture.Job(k_frontOnly);
        made.walls = &walls;
        made.isTried = onlyFirst;
        return made;
    }

    Fixture fixture;
    RoutingWalls walls; // filled before the route (the constructor's body runs it)
    ShapeWalls exactCheck{walls, fixture.facts};
    RouteCopper store{fixture.board, fixture.facts};
    std::vector<std::uint8_t> onlyFirst;
    PassJob job = StraightJob();
    RoutePasses passes{fixture.board, fixture.facts, store, job, &exactCheck};
};

// M7b-T10b: a ring put up after the route. The copper too near it is taken out and its connection is drawn
// again round it: the search sees the new wall, and the exact check holds every new piece to it. Net 1's own
// copper may stand in its ring. The counts still add up, and the route's pass count is not the repair's.
TEST(RoutePassesRepairTest, ARepairDrawsAgainWhatANewWallIsTooNear)
{
    DrawnStraight drawn;
    RoutePasses& passes = drawn.passes;
    const std::int32_t passesBefore = passes.GetCounts().passes;
    const PieceId own =
        drawn.store.Add(Track(1, k_front, Mm(9.5, 4.8), Mm(10.5, 4.8))); // net 1's, in its ring

    // Across the straight way; a way round stays.
    const NewRing ring(drawn.walls, RingWall(MmBox(9, 4.5, 11, 5.5)), drawn.fixture.facts);
    RoutePasses::RepairCounts repair;
    EXPECT_TRUE(passes.RunRepair(NeverStop, ring.check, repair));

    EXPECT_GE(repair.piecesTakenOut, 1);
    EXPECT_EQ(repair.connectionsOpened, 1);
    EXPECT_EQ(repair.connectionsLeftOpen, 0);
    EXPECT_EQ(passes.GetRepairLeft(), 0);
    EXPECT_TRUE(passes.GetLeft().empty());
    EXPECT_TRUE(drawn.store.AreJoined(PadIndex{0}, PadIndex{1}));
    EXPECT_TRUE(drawn.store.IsIn(own));
    for (const SearchCopper& piece : drawn.store.GetLive()) {
        EXPECT_TRUE(drawn.exactCheck.IsClear(piece));
    }
    EXPECT_EQ(passes.GetCounts().ownCheckRefused, 0); // the search saw the ring: nothing was refused
    EXPECT_EQ(passes.GetCounts().drawnFirst + passes.GetCounts().drawnInPasses, 1);
    EXPECT_EQ(passes.GetCounts().passes, passesBefore);
}

// Where the new wall leaves no way, the connection is left, with none of its copper in the store, and the
// counts say so; and with no new wall a repair changes nothing.
TEST(RoutePassesRepairTest, ARepairThatFindsNoWayLeavesTheConnectionAndNoLooseCopper)
{
    DrawnStraight drawn;
    RoutePasses& passes = drawn.passes;
    const std::size_t before = drawn.store.GetLive().size();
    ASSERT_GT(before, 0U);

    const RoutingWalls none;
    const ShapeWalls noNewWall(none, drawn.fixture.facts);
    RoutePasses::RepairCounts nothing;
    EXPECT_TRUE(passes.RunRepair(NeverStop, noNewWall, nothing));
    EXPECT_EQ(nothing.piecesTakenOut, 0);
    EXPECT_EQ(nothing.connectionsOpened, 0);
    EXPECT_EQ(drawn.store.GetLive().size(), before);

    // From far above the board to far below it.
    const NewRing ring(drawn.walls, RingWall(MmBox(9, -30, 11, 40)), drawn.fixture.facts);
    RoutePasses::RepairCounts repair;
    EXPECT_TRUE(passes.RunRepair(NeverStop, ring.check, repair));
    EXPECT_EQ(repair.connectionsOpened, 1);
    EXPECT_EQ(repair.connectionsLeftOpen, 1);
    EXPECT_EQ(passes.GetRepairLeft(), 1);
    EXPECT_EQ(passes.GetLeft(), std::vector<std::uint32_t>{0});
    EXPECT_TRUE(drawn.store.GetLive().empty());
    // One was drawn and none is joined now: the passes' gain took the loss, so the counts add up.
    EXPECT_EQ(passes.GetCounts().drawnFirst + passes.GetCounts().drawnInPasses, 0);
}

// Only copper too near a wall that is new in this call is taken out. Copper that stands too near an older
// wall (here one the route never knew, as the fallback's copper can be for our check) is not the repair's
// matter: with a new ring far from everything, nothing is touched.
TEST(RoutePassesRepairTest, ARepairTakesOutOnlyWhatIsTooNearItsNewWalls)
{
    DrawnStraight drawn;
    RoutePasses& passes = drawn.passes;
    const std::vector<SearchCopper> before(drawn.store.GetLive().begin(), drawn.store.GetLive().end());
    const std::vector<PieceId> idsBefore(drawn.store.GetLiveIds().begin(), drawn.store.GetLiveIds().end());
    drawn.walls.walls.push_back(RingWall(MmBox(9, 4.5, 11, 5.5))); // an older wall, across the track
    ASSERT_TRUE(std::ranges::any_of(
        before, [&drawn](const SearchCopper& piece) { return !drawn.exactCheck.IsClear(piece); }));

    const NewRing farOff(drawn.walls, RingWall(MmBox(1, 8, 2, 9)), drawn.fixture.facts);
    RoutePasses::RepairCounts repair;
    EXPECT_TRUE(passes.RunRepair(NeverStop, farOff.check, repair));

    EXPECT_EQ(repair.piecesTakenOut, 0);
    EXPECT_EQ(repair.connectionsOpened, 0);
    EXPECT_TRUE(std::ranges::equal(drawn.store.GetLiveIds(), idsBefore)); // the very same pieces
}

// A stop that has come already: nothing is taken out.
TEST(RoutePassesRepairTest, ARepairAskedToStopFirstTakesNothingOut)
{
    DrawnStraight drawn;
    const std::size_t before = drawn.store.GetLive().size();

    const NewRing ring(drawn.walls, RingWall(MmBox(9, 4.5, 11, 5.5)), drawn.fixture.facts);
    RoutePasses::RepairCounts repair;
    EXPECT_FALSE(drawn.passes.RunRepair([] { return true; }, ring.check, repair));

    EXPECT_EQ(repair.piecesTakenOut, 0);
    EXPECT_EQ(drawn.store.GetLive().size(), before);
    EXPECT_TRUE(drawn.store.AreJoined(PadIndex{0}, PadIndex{1}));
}

// A stop that comes after the take-out: the connection stays open, nothing of it is left in the store, and
// the counts say so.
TEST(RoutePassesRepairTest, AStopAfterTheTakeOutLeavesTheConnectionOpenAndCounted)
{
    DrawnStraight drawn;
    RoutePasses& passes = drawn.passes;

    const NewRing ring(drawn.walls, RingWall(MmBox(9, 4.5, 11, 5.5)), drawn.fixture.facts);
    int asked = 0;
    RoutePasses::RepairCounts repair;
    EXPECT_FALSE(passes.RunRepair([&asked] { return ++asked > 1; }, ring.check, repair));

    EXPECT_GE(repair.piecesTakenOut, 1);
    EXPECT_EQ(repair.connectionsOpened, 1);
    EXPECT_EQ(repair.connectionsLeftOpen, 1);
    EXPECT_EQ(passes.GetRepairLeft(), 1);
    EXPECT_EQ(passes.GetLeft(), std::vector<std::uint32_t>{0});
    EXPECT_TRUE(drawn.store.GetLive().empty());
    EXPECT_EQ(passes.GetCounts().drawnFirst + passes.GetCounts().drawnInPasses, 0);
}

// A pad the route found walled off is "no access" for good: a repair elsewhere, which asks the other pads'
// layers again, still counts it. Here net 0's wall over net 1's pad D closes connection 1 from the start.
TEST(RoutePassesRepairTest, APadFoundWalledOffIsStillCountedAfterARepairElsewhere)
{
    DrawnStraight drawn({RingWall(MmBox(9.5, 0, 10.5, 1), 0, 0)}, {1, 1});
    RoutePasses& passes = drawn.passes;
    ASSERT_EQ(passes.GetNoAccess(), 1);
    ASSERT_EQ(passes.GetLeft(), std::vector<std::uint32_t>{1});

    const NewRing ring(drawn.walls, RingWall(MmBox(9, 4.5, 11, 5.5)), drawn.fixture.facts);
    RoutePasses::RepairCounts repair;
    EXPECT_TRUE(passes.RunRepair(NeverStop, ring.check, repair));

    EXPECT_EQ(repair.connectionsOpened, 1);
    EXPECT_EQ(repair.connectionsLeftOpen, 0);
    EXPECT_EQ(passes.GetNoAccess(), 1);
    EXPECT_EQ(passes.GetLeft(), std::vector<std::uint32_t>{1});
}

// BACKLOG B408: a ring walls off every pad of another net that stands inside it. Net 1's ring here covers
// net 0's pad B, which has copper on F.Cu only: its connection is opened, can't be drawn again, and counts
// as "no access". Today's behaviour, pinned so that a change to it is seen.
TEST(RoutePassesRepairTest, ARingOverAnotherNetsPadLeavesThatPadNoAccess)
{
    DrawnStraight drawn;
    RoutePasses& passes = drawn.passes;

    const NewRing ring(drawn.walls, RingWall(MmBox(17.5, 4.5, 18.5, 5.5)), drawn.fixture.facts);
    RoutePasses::RepairCounts repair;
    EXPECT_TRUE(passes.RunRepair(NeverStop, ring.check, repair));

    EXPECT_EQ(repair.connectionsOpened, 1);
    EXPECT_EQ(repair.connectionsLeftOpen, 1);
    EXPECT_EQ(passes.GetLeft(), std::vector<std::uint32_t>{0});
    EXPECT_EQ(passes.GetNoAccess(), 1);
}

} // namespace
