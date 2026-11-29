// M7-T12h: our own search for one connection's path (solvers::PathSearch, the M7 plan's "M7-T12h rule", point
// 2), on a small hand-made board: a straight path; a gap exactly wide enough, and the same gap 1 nm too
// narrow; a wall on F.Cu crossed on B.Cu with vias only where they fit; another net's track entered only when
// that costs less than the way round, and never when it is a wall or locked; the net's own copper free; the
// window's reach; keepouts that forbid tracks or vias; holes of other nets as walls and the net's own not;
// only 0°, 45° and 90° lines; and the same path twice. M7-T12i: a path starts and ends at the cells that hold
// the pads' centre points, or anywhere in a pad whose centre cell is a wall. The coarse search first, then
// the fine one in its corridor, finds a path wherever the fine search alone does. M7b-T12: the memory of
// crowded places (its own block of tests). M7b-T13: searches in a row on one PathSearch give what a fresh
// one gives; and where paths cost the same, the queue's order picks one (the last block: its numbers pin it).

#include "perfboard/solvers/PathSearch.hpp"

#include "HandBoards.hpp"
#include "perfboard/model/BoardBuilder.hpp"
#include "perfboard/solvers/PlaceMemory.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <gtest/gtest.h>
#include <numbers>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <vector>

namespace {

using perfboard::core::Nm;
using namespace perfboard::model;
using namespace perfboard::solvers;
using perfboard::solvers::test::Mm;
using perfboard::solvers::test::MmBox;

constexpr std::uint64_t k_front = 0b1;      // F.Cu (KiCad's layer 0)
constexpr std::uint64_t k_back = 0b100;     // B.Cu (KiCad's layer 2)
constexpr std::uint64_t k_frontOnly = 0b01; // layer indices: F.Cu
constexpr std::uint64_t k_both = 0b11;      // F.Cu and B.Cu
constexpr std::int64_t k_nmPerMm = 1'000'000;

// What the search keeps from a pad of another net, for a 0.2 mm track with 0.2 mm clearance: half the width,
// the clearance, and the margin for a straight step (the header's formula).
constexpr std::int64_t k_grownNm = 100'000 + 200'000;
constexpr std::int64_t k_keepNm =
    k_grownNm + ((std::int64_t{35'356} * 35'356 + (8 * k_grownNm) - 1) / (8 * k_grownNm)) + 1;

// A 20 x 10 mm board: net 0's pads A (x = 2 mm) and B (x = 18 mm) at y = 5 mm, 0.2 mm square on F.Cu, and
// blockers: pads of no net, F.Cu only, whose copper is a box given in board mm. If asked, pad A has a hole
// (a 0.6 mm box at its centre), and one more part of no net has a hole whose box is given in board mm. B may
// be put elsewhere (its centre in board mm).
struct TestBoard
{
    std::vector<Box> blockers;
    double bXMm = 18.0;
    double bYMm = 5.0;
    std::vector<RuleArea> keepouts;
    bool hasHoleInA = false;
    std::optional<Box> holeOnBlocker;

    [[nodiscard]] Board Build() const
    {
        BoardBuilder builder({"N0", "N1"});
        builder.SetOutlineBox(MmBox(0, 0, 20, 10));
        for (const RuleArea& area : keepouts) {
            builder.AddRuleArea(area);
        }
        for (const auto& [name, x, y] : {std::tuple{"A", 2.0, 5.0}, std::tuple{"B", bXMm, bYMm}}) {
            const PartIndex part = builder.AddPart(perfboard::solvers::test::Part(name, x, y, 1.0, 1.0));
            PadInput pad{part, Mm(0, 0), NetIndex{0}, std::nullopt};
            if (hasHoleInA && name == std::string("A")) {
                pad.libHole = MmBox(-0.3, -0.3, 0.3, 0.3);
            }
            builder.AddPad(pad);
        }
        for (std::size_t i = 0; i < blockers.size(); ++i) {
            const PartIndex part =
                builder.AddPart(perfboard::solvers::test::Part("P" + std::to_string(i), 0, 0, 0.2, 0.2));
            builder.AddPad({part, Mm(0, 0), std::nullopt, std::nullopt});
        }
        if (holeOnBlocker) {
            const PartIndex part = builder.AddPart(perfboard::solvers::test::Part("H", 0, 0, 0.2, 0.2));
            PadInput pad{part, Mm(0, 0), std::nullopt, std::nullopt};
            pad.libHole = holeOnBlocker;
            builder.AddPad(pad);
        }
        return builder.Build();
    }

    // Two layers; every net 0.2 mm tracks with 0.2 mm clearance and a 0.6 mm via with a 0.3 mm drill. A
    // blocker part sits at (0, 0), so its copper box is its board box.
    [[nodiscard]] RoutingFacts Facts(const Board& board) const
    {
        RoutingFacts facts;
        facts.padLibCopper.assign(board.PadCount(), MmBox(-0.1, -0.1, 0.1, 0.1));
        for (std::size_t i = 0; i < blockers.size(); ++i) {
            facts.padLibCopper[2 + i] = blockers[i];
        }
        facts.padCopperLayers.assign(board.PadCount(), k_front);
        facts.copperLayers = {{0, "F.Cu", false}, {2, "B.Cu", false}};
        facts.minimums.clearance = Nm(200'000);
        facts.minimums.trackWidth = Nm(200'000);
        facts.minimums.holeClearance = Nm(250'000);
        NetSizes sizes;
        sizes.trackWidth = Nm(200'000);
        sizes.clearance = Nm(200'000);
        sizes.viaDiameter = Nm(600'000);
        sizes.viaDrill = Nm(300'000);
        facts.netSizes.assign(board.NetCount() * 2, sizes);
        facts.netTrackLayers.assign(board.NetCount(), k_front | k_back);
        facts.netCanHaveVias.assign(board.NetCount(), 1);
        return facts;
    }
};

// A query from A to B on `layers`, with no plan, reaching `reachMm`, and one price per copper item.
PathQuery Query(const std::uint64_t layers, const std::span<const std::int64_t> prices,
                const double reachMm = 3.0)
{
    return {PadIndex{0}, PadIndex{1}, NetIndex{0},
            layers,      {},          Nm(static_cast<std::int64_t>(reachMm * k_nmPerMm)),
            prices};
}

// A wall of blockers across the board at x = 10 mm, from y = -1 to 11 mm, but for a gap whose edges are at
// `gapTopNm` and `gapBottomNm`.
std::vector<Box> WallWithGap(const std::int64_t gapTopNm, const std::int64_t gapBottomNm)
{
    return {{Mm(9.9, -1.0), {Mm(10.1, 0).x, Nm(gapTopNm)}},
            {{Mm(9.9, 0).x, Nm(gapBottomNm)}, Mm(10.1, 11.0)}};
}

// Every line of the path runs at 0°, 45° or 90°.
bool IsOctilinear(const FoundPath& path)
{
    for (std::size_t i = 1; i < path.corners.size(); ++i) {
        const std::int64_t dx = std::abs((path.corners[i].at.x - path.corners[i - 1].at.x).GetValue());
        const std::int64_t dy = std::abs((path.corners[i].at.y - path.corners[i - 1].at.y).GetValue());
        if (dx != 0 && dy != 0 && dx != dy) {
            return false;
        }
    }
    return true;
}

double DistanceToBox(const Point p, const Box& box)
{
    const double dx = std::max({static_cast<double>((box.min.x - p.x).GetValue()), 0.0,
                                static_cast<double>((p.x - box.max.x).GetValue())});
    const double dy = std::max({static_cast<double>((box.min.y - p.y).GetValue()), 0.0,
                                static_cast<double>((p.y - box.max.y).GetValue())});
    return std::hypot(dx, dy);
}

// A track of `net` (KiCad's net index; none for no net) on F.Cu from `a` to `b`, 0.2 mm wide.
SearchCopper Track(const std::optional<NetIndex> net, const Point a, const Point b,
                   const bool isLocked = false)
{
    return {CopperKind::k_Track, net, 0, a, b, Nm(200'000), Nm(0), isLocked, false};
}

TEST(PathSearch, AStraightPathOnAnEmptyBoard)
{
    const TestBoard test;
    const Board board = test.Build();
    const RoutingFacts facts = test.Facts(board);
    PathSearch search(board, facts);
    const std::optional<FoundPath> pathFound = search.Find(Query(k_frontOnly, {}), {});
    ASSERT_TRUE(pathFound.has_value());
    const FoundPath path = pathFound.value_or(FoundPath{});
    ASSERT_EQ(path.corners.size(), 2U); // a straight line: its start and its end
    EXPECT_EQ(path.corners.front().at.y, path.corners.back().at.y);
    EXPECT_EQ(path.vias, 0);
    EXPECT_TRUE(path.entered.empty());
    // From one pad's box to the other's: at least the 15.8 mm between them, at most their centres' 16 mm.
    EXPECT_GE(path.costNm, 15'800'000);
    EXPECT_LE(path.costNm, 16'000'000);
}

// M7-T12i (the M7 plan's rule, point 2): a path starts at the centre of the cell that holds the first pad's
// centre point and ends at the cell that holds the last pad's, so Loom can write it as it stands.
TEST(PathSearch, APathStartsAndEndsAtThePadsCentreCells)
{
    const TestBoard test;
    const Board board = test.Build();
    const RoutingFacts facts = test.Facts(board);
    PathSearch search(board, facts);
    const FoundPath path = search.Find(Query(k_frontOnly, {}), {}).value_or(FoundPath{});
    ASSERT_EQ(path.corners.size(), 2U);
    EXPECT_TRUE(path.isFromCentre);
    EXPECT_TRUE(path.isToCentre);
    // A's centre point is at (2, 5) mm, on a cell's corner: the cell that holds it has its centre half a
    // cell on. B's the same, 16 mm along.
    EXPECT_EQ(path.corners.front().at, (Point{Nm(2'012'500), Nm(5'012'500)}));
    EXPECT_EQ(path.corners.back().at, (Point{Nm(18'012'500), Nm(5'012'500)}));
    EXPECT_EQ(path.costNm, 16'000'000);
}

// A pad whose centre cell a track can't sit on keeps M7-T12h's rule: the path starts at a free cell in its
// copper, and says so.
TEST(PathSearch, APadWhoseCentreCellIsAWallStartsAnywhereInItsCopper)
{
    TestBoard test;
    // Another net's copper 0.25 mm above A's centre: nearer than a track may come (about 0.30 mm), but the
    // lower rows of A's 0.2 mm pad are far enough.
    test.blockers = {MmBox(1.5, 4.55, 2.5, 4.75)};
    const Board board = test.Build();
    const RoutingFacts facts = test.Facts(board);
    PathSearch search(board, facts);
    const std::optional<FoundPath> pathFound = search.Find(Query(k_frontOnly, {}), {});
    ASSERT_TRUE(pathFound.has_value());
    const FoundPath path = pathFound.value_or(FoundPath{});
    EXPECT_FALSE(path.isFromCentre);
    EXPECT_TRUE(path.isToCentre);
    const Point start = path.corners.front().at;
    EXPECT_GE(start.y.GetValue(), 4'750'000 + k_keepNm);
    EXPECT_LE(start.y.GetValue(), 5'100'000) << "still in A's copper";
    EXPECT_EQ(path.corners.back().at, (Point{Nm(18'012'500), Nm(5'012'500)}));
}

TEST(PathSearch, AGapExactlyWideEnoughPassesAndOneNanometreLessDoesNot)
{
    // Cell centres sit at 25,000 k + 12,500 nm: the row at y = 5.0125 mm runs through both pads.
    constexpr std::int64_t k_rowNm = 5'012'500;
    TestBoard test;
    test.blockers = WallWithGap(k_rowNm - k_keepNm - 1, k_rowNm + k_keepNm + 1);
    const Board board = test.Build();
    const RoutingFacts facts = test.Facts(board);
    PathSearch search(board, facts);
    const std::optional<FoundPath> pathFound = search.Find(Query(k_frontOnly, {}), {});
    ASSERT_TRUE(pathFound.has_value());
    const FoundPath path = pathFound.value_or(FoundPath{});
    EXPECT_TRUE(std::ranges::all_of(path.corners, [](const PathCorner& c) { return c.at.y == Nm(k_rowNm); }));

    TestBoard narrower;
    narrower.blockers = WallWithGap(k_rowNm - k_keepNm - 1, k_rowNm + k_keepNm);
    const Board narrowBoard = narrower.Build();
    const RoutingFacts narrowFacts = narrower.Facts(narrowBoard);
    PathSearch narrowSearch(narrowBoard, narrowFacts);
    EXPECT_FALSE(narrowSearch.Find(Query(k_frontOnly, {}), {}).has_value());
}

TEST(PathSearch, AWallOnFrontIsCrossedOnBackWithViasWhereTheyFit)
{
    TestBoard test;
    test.blockers = {MmBox(9.9, -1.0, 10.1, 11.0)}; // no gap at all on F.Cu
    const Board board = test.Build();
    const RoutingFacts facts = test.Facts(board);
    PathSearch search(board, facts);
    EXPECT_FALSE(search.Find(Query(k_frontOnly, {}), {}).has_value());
    const std::optional<FoundPath> pathFound = search.Find(Query(k_both, {}), {});
    ASSERT_TRUE(pathFound.has_value());
    const FoundPath path = pathFound.value_or(FoundPath{});
    EXPECT_EQ(path.vias, 2); // down before the wall, up after it: both pads are on F.Cu
    EXPECT_EQ(path.corners.front().layer, 0U);
    EXPECT_EQ(path.corners.back().layer, 0U);
    // A via keeps its radius and the clearance from every pad's copper, its own net's too.
    for (std::size_t i = 1; i < path.corners.size(); ++i) {
        if (path.corners[i].layer != path.corners[i - 1].layer) {
            const Point at = path.corners[i].at;
            EXPECT_GE(DistanceToBox(at, MmBox(9.9, -1.0, 10.1, 11.0)), 500'000.0);
            EXPECT_GE(DistanceToBox(at, MmBox(1.9, 4.9, 2.1, 5.1)), 500'000.0);
            EXPECT_GE(DistanceToBox(at, MmBox(17.9, 4.9, 18.1, 5.1)), 500'000.0);
        }
    }
    EXPECT_TRUE(IsOctilinear(path));
}

TEST(PathSearch, AnotherNetsTrackIsEnteredOnlyWhenCheaperThanTheWayRound)
{
    const TestBoard test;
    const Board board = test.Build();
    const RoutingFacts facts = test.Facts(board);
    PathSearch search(board, facts);
    // Net 1's track from y = 3 mm down past the board's edge: the way round goes above it, about 2 mm longer.
    const std::vector<SearchCopper> copper{Track(NetIndex{1}, Mm(10, 3), Mm(10, 11))};

    const std::vector<std::int64_t> cheap{1 * k_nmPerMm};
    const std::optional<FoundPath> throughFound = search.Find(Query(k_frontOnly, cheap), copper);
    ASSERT_TRUE(throughFound.has_value());
    const FoundPath through = throughFound.value_or(FoundPath{});
    EXPECT_EQ(through.entered, std::vector<std::uint32_t>{0});
    EXPECT_EQ(through.corners.size(), 2U);

    const std::vector<std::int64_t> dear{20 * k_nmPerMm};
    const std::optional<FoundPath> roundFound = search.Find(Query(k_frontOnly, dear), copper);
    ASSERT_TRUE(roundFound.has_value());
    const FoundPath round = roundFound.value_or(FoundPath{});
    EXPECT_TRUE(round.entered.empty());
    EXPECT_GT(round.corners.size(), 2U);
    EXPECT_TRUE(IsOctilinear(round));
    EXPECT_LT(round.costNm, 16'000'000 + (20 * k_nmPerMm));

    // A wall price, or a locked track: never entered.
    const std::vector<std::int64_t> wall{k_wallPrice};
    const std::optional<FoundPath> walledFound = search.Find(Query(k_frontOnly, wall), copper);
    ASSERT_TRUE(walledFound.has_value());
    const FoundPath walled = walledFound.value_or(FoundPath{});
    EXPECT_TRUE(walled.entered.empty());
    const std::vector<SearchCopper> locked{Track(NetIndex{1}, Mm(10, -1), Mm(10, 11), true)};
    EXPECT_FALSE(search.Find(Query(k_frontOnly, cheap), locked).has_value());
}

TEST(PathSearch, TheNetsOwnCopperIsFree)
{
    const TestBoard test;
    const Board board = test.Build();
    const RoutingFacts facts = test.Facts(board);
    PathSearch search(board, facts);
    const std::vector<SearchCopper> copper{Track(NetIndex{0}, Mm(10, -1), Mm(10, 11))};
    const std::vector<std::int64_t> wall{k_wallPrice};
    const std::optional<FoundPath> pathFound = search.Find(Query(k_frontOnly, wall), copper);
    ASSERT_TRUE(pathFound.has_value());
    const FoundPath path = pathFound.value_or(FoundPath{});
    EXPECT_TRUE(path.entered.empty());
    EXPECT_EQ(path.corners.size(), 2U);
}

TEST(PathSearch, TheWindowReachesOnlyAsFarAsAsked)
{
    // The only gap is 4 mm below the pads' row (on the cell row at y = 9.0125 mm): outside a 3 mm window (the
    // pads' box grown by 3 mm), inside a 10 mm one.
    constexpr std::int64_t k_rowNm = 9'012'500;
    TestBoard test;
    test.blockers = WallWithGap(k_rowNm - k_keepNm - 1, k_rowNm + k_keepNm + 1);
    const Board board = test.Build();
    const RoutingFacts facts = test.Facts(board);
    PathSearch search(board, facts);
    EXPECT_FALSE(search.Find(Query(k_frontOnly, {}, 3.0), {}).has_value());
    const std::size_t smallWindow = search.GetLastWindowCells();
    const std::optional<FoundPath> pathFound = search.Find(Query(k_frontOnly, {}, 10.0), {});
    ASSERT_TRUE(pathFound.has_value());
    const FoundPath path = pathFound.value_or(FoundPath{});
    EXPECT_GT(search.GetLastWindowCells(), smallWindow);
    EXPECT_TRUE(IsOctilinear(path));
}

// A keepout that forbids tracks walls F.Cu but not B.Cu; one that forbids vias keeps vias out of it.
TEST(PathSearch, KeepoutsKeepTracksAndViasOut)
{
    TestBoard test;
    RuleArea noTracks;
    noTracks.id = noTracks.name = "no-tracks";
    noTracks.layers = {"F.Cu"};
    const Box wall = MmBox(9.0, -1.0, 11.0, 11.0);
    noTracks.outlines = {{wall.min, {wall.max.x, wall.min.y}, wall.max, {wall.min.x, wall.max.y}}};
    noTracks.box = wall;
    noTracks.noTracks = true;
    test.keepouts = {noTracks};
    const Board board = test.Build();
    const RoutingFacts facts = test.Facts(board);
    PathSearch search(board, facts);
    EXPECT_FALSE(search.Find(Query(k_frontOnly, {}), {}).has_value());
    const std::optional<FoundPath> foundBoth = search.Find(Query(k_both, {}), {});
    ASSERT_TRUE(foundBoth.has_value());
    const FoundPath both = foundBoth.value_or(FoundPath{});
    EXPECT_EQ(both.vias, 2); // under the keepout on B.Cu
    for (std::size_t i = 1; i < both.corners.size(); ++i) {
        if (both.corners[i - 1].layer == 0) { // the line from corner i - 1 runs on its layer
            EXPECT_TRUE(both.corners[i].at.x < wall.min.x || both.corners[i - 1].at.x > wall.max.x) << i;
        }
    }

    // F.Cu walled at x = 10 mm, and a keepout over x 6 to 14 mm that forbids vias (tracks may pass): the two
    // vias go down before it and up after it, each at least the via's radius (0.3 mm) clear of it.
    TestBoard vialess;
    vialess.blockers = {MmBox(9.9, -1.0, 10.1, 11.0)};
    RuleArea noVias;
    noVias.id = noVias.name = "no-vias";
    noVias.layers = {"F.Cu", "B.Cu"};
    const Box viaFree = MmBox(6.0, -1.0, 14.0, 11.0);
    noVias.outlines = {
        {viaFree.min, {viaFree.max.x, viaFree.min.y}, viaFree.max, {viaFree.min.x, viaFree.max.y}}};
    noVias.box = viaFree;
    noVias.noVias = true;
    vialess.keepouts = {noVias};
    const Board viaBoard = vialess.Build();
    const RoutingFacts viaFacts = vialess.Facts(viaBoard);
    PathSearch viaSearch(viaBoard, viaFacts);
    const std::optional<FoundPath> foundUnder = viaSearch.Find(Query(k_both, {}), {});
    ASSERT_TRUE(foundUnder.has_value());
    const FoundPath under = foundUnder.value_or(FoundPath{});
    EXPECT_EQ(under.vias, 2);
    for (std::size_t i = 1; i < under.corners.size(); ++i) {
        if (under.corners[i].layer != under.corners[i - 1].layer) {
            const Point at = under.corners[i].at;
            EXPECT_TRUE(at.x <= Mm(5.7, 0).x || at.x >= Mm(14.3, 0).x) << "a via at x = " << at.x.GetValue();
        }
    }
}

// A hole keeps the hole clearance from another net's track; the net's own pad's hole doesn't stop it (a hole
// belongs to the pads whose centres it holds).
TEST(PathSearch, HolesOfOtherNetsAreWallsAndTheNetsOwnAreNot)
{
    TestBoard test;
    test.blockers = {MmBox(9.9, -1.0, 10.1, 11.0)};
    test.hasHoleInA = true; // pad A (net 0) gets a 0.6 mm hole box at its centre
    const Board board = test.Build();
    const RoutingFacts facts = test.Facts(board);
    PathSearch search(board, facts);
    const std::optional<FoundPath> found = search.Find(Query(k_both, {}), {});
    ASSERT_TRUE(found.has_value()) << "the net's own hole must not stop the start";

    TestBoard other;
    other.holeOnBlocker = Box{Mm(5.7, 4.7), Mm(6.3, 5.3)}; // a no-net hole on the pads' row
    const Board otherBoard = other.Build();
    const RoutingFacts otherFacts = other.Facts(otherBoard);
    PathSearch otherSearch(otherBoard, otherFacts);
    const std::optional<FoundPath> round = otherSearch.Find(Query(k_frontOnly, {}), {});
    ASSERT_TRUE(round.has_value());
    EXPECT_GT(round.value_or(FoundPath{}).corners.size(), 2U) << "the path goes round the hole";
}

// M7-T12i (the M7 plan's rule, point 5): the coarse search first, then the fine one in its corridor (Find),
// finds a path wherever the fine search alone does (FindFineOnly). On: a gap one fine cell wide, and the same
// gap closed; a way only by vias; a way only through a priced item; a long way round a wall that leaves the
// straight corridor. (On these boards it also finds none where the fine search finds none, and a path with
// the same vias, items and ends; that isn't a law: the corridor can hide a cheaper path.)
TEST(PathSearch, CoarseThenFineFindsAPathWhereverTheFineSearchAloneDoes)
{
    constexpr std::int64_t k_rowNm = 5'012'500;
    struct Case
    {
        const char* name;
        std::vector<Box> blockers;
        std::uint64_t layers;
        std::vector<SearchCopper> copper;
        std::vector<std::int64_t> prices;
        bool hasPath;
        double reachMm = 3.0;
    };
    const std::vector<Case> cases{
        {"a gap one cell wide",
         WallWithGap(k_rowNm - k_keepNm - 1, k_rowNm + k_keepNm + 1),
         k_frontOnly,
         {},
         {},
         true},
        {"the gap 1 nm narrower",
         WallWithGap(k_rowNm - k_keepNm - 1, k_rowNm + k_keepNm),
         k_frontOnly,
         {},
         {},
         false},
        {"only by vias", {MmBox(9.9, -1.0, 10.1, 11.0)}, k_both, {}, {}, true},
        {"no way on one layer", {MmBox(9.9, -1.0, 10.1, 11.0)}, k_frontOnly, {}, {}, false},
        {"only through a priced item",
         {},
         k_frontOnly,
         {Track(NetIndex{1}, Mm(10, -1), Mm(10, 11))},
         {3 * k_nmPerMm},
         true},
        {"a long way round", {MmBox(9.9, 2.0, 10.1, 11.0)}, k_frontOnly, {}, {}, true, 6.0},
    };
    for (const Case& one : cases) {
        TestBoard test;
        test.blockers = one.blockers;
        const Board board = test.Build();
        const RoutingFacts facts = test.Facts(board);
        PathSearch search(board, facts);
        const PathQuery query = Query(one.layers, one.prices, one.reachMm);
        const std::optional<FoundPath> fineOnly = search.FindFineOnly(query, one.copper);
        const std::size_t fineClosed = search.GetLastClosedStates();
        const std::optional<FoundPath> found = search.Find(query, one.copper);
        EXPECT_EQ(fineOnly.has_value(), one.hasPath) << one.name;
        EXPECT_TRUE(!fineOnly.has_value() || found.has_value()) << one.name << ": the law";
        ASSERT_EQ(found.has_value(), one.hasPath) << one.name;
        if (found && fineOnly) {
            EXPECT_EQ(found->vias, fineOnly->vias) << one.name;
            EXPECT_EQ(found->entered, fineOnly->entered) << one.name;
            EXPECT_TRUE(IsOctilinear(*found)) << one.name;
            EXPECT_EQ(found->corners.front(), fineOnly->corners.front()) << one.name;
            EXPECT_EQ(found->corners.back(), fineOnly->corners.back()) << one.name;
        }
        // Where even the coarse grid has no way, the search ends after the coarse search alone: far fewer
        // states than the fine search closes to find the same.
        if (std::string(one.name) == "no way on one layer") {
            EXPECT_LT(search.GetLastClosedStates() * 4, fineClosed) << one.name;
        }
    }
}

// M7-T12i: when the coarse search finds a way that the fine grid doesn't have, the corridor holds no path,
// and the fine search then runs in the whole window. Two bars of another net meet corner to corner at
// (10, 5) mm, on a coarse cell's corner: their grown corners overlap by a few µm, which closes the fine grid
// there, while the coarse cells on both sides still have free fine cells. The real way is under the lower
// bar, 4 mm from the straight line and so outside the corridor.
TEST(PathSearch, WhenTheCorridorHoldsNoPathTheWholeWindowIsSearched)
{
    // The corners' distance from (10, 5) mm along each axis: together 5 µm less than a track may come.
    const double a =
        (static_cast<double>(k_keepNm) - 5'000.0) / std::numbers::sqrt2 / static_cast<double>(k_nmPerMm);
    TestBoard test;
    test.blockers = {MmBox(9.0, 5.0 + a, 10.0 - a, 11.0), MmBox(10.0 + a, 1.0, 11.0, 5.0 - a)};
    const Board board = test.Build();
    const RoutingFacts facts = test.Facts(board);
    PathSearch search(board, facts);
    const PathQuery query = Query(k_frontOnly, {}, 6.0);
    const std::optional<FoundPath> fineOnly = search.FindFineOnly(query, {});
    const std::size_t fineClosed = search.GetLastClosedStates();
    const std::optional<FoundPath> found = search.Find(query, {});
    ASSERT_TRUE(fineOnly.has_value());
    ASSERT_TRUE(found.has_value());
    const FoundPath path = found.value_or(FoundPath{});
    // Under the lower bar, whose copper ends at y = 1 mm.
    std::int64_t lowestYNm = path.corners.front().at.y.GetValue();
    for (const PathCorner& corner : path.corners) {
        lowestYNm = std::min(lowestYNm, corner.at.y.GetValue());
    }
    EXPECT_LT(lowestYNm, 1'000'000 - k_keepNm);
    EXPECT_EQ(path.costNm, fineOnly.value_or(FoundPath{}).costNm)
        << "the same whole-window search found both";
    // The coarse search and the corridor's came first: more states closed than by the fine search alone.
    EXPECT_GT(search.GetLastClosedStates(), fineClosed);
}

TEST(PathSearch, TheSameQueryGivesTheSamePath)
{
    TestBoard test;
    test.blockers = {MmBox(6.0, 3.0, 6.4, 7.5), MmBox(12.0, 2.5, 12.4, 6.0)};
    const Board board = test.Build();
    const RoutingFacts facts = test.Facts(board);
    PathSearch first(board, facts);
    PathSearch second(board, facts);
    const std::vector<SearchCopper> copper{Track(NetIndex{1}, Mm(8, 2), Mm(9, 9))};
    const std::vector<std::int64_t> prices{3 * k_nmPerMm};
    const std::optional<FoundPath> aFound = first.Find(Query(k_both, prices), copper);
    static_cast<void>(second.Find(Query(k_frontOnly, {}), {})); // its memory used once already
    const std::optional<FoundPath> bFound = second.Find(Query(k_both, prices), copper);
    ASSERT_TRUE(aFound.has_value());
    ASSERT_TRUE(bFound.has_value());
    const FoundPath a = aFound.value_or(FoundPath{});
    const FoundPath b = bFound.value_or(FoundPath{});
    EXPECT_EQ(a.corners, b.corners);
    EXPECT_EQ(a.costNm, b.costNm);
    EXPECT_EQ(a.entered, b.entered);
    EXPECT_TRUE(IsOctilinear(a));
}

// M7b-T13: a PathSearch keeps its memory between searches, and a search resets only what the one before it
// touched. So one object, used for searches in a row whose windows grow, shrink and stay the same, on one
// layer and on two, must give each time what a fresh object gives: the same path, cost, items, closed states
// and window.
TEST(PathSearch, SearchesInARowGiveWhatAFreshSearchGives)
{
    TestBoard test;
    test.blockers = {MmBox(6.0, 3.0, 6.4, 7.5), MmBox(9.9, 2.0, 10.1, 11.0), MmBox(12.0, 2.5, 12.4, 6.0)};
    const Board board = test.Build();
    const RoutingFacts facts = test.Facts(board);
    const std::vector<SearchCopper> copper{Track(NetIndex{1}, Mm(8, 2), Mm(9, 9))};
    const std::vector<std::int64_t> prices{3 * k_nmPerMm};
    struct Step
    {
        std::uint64_t layers;
        double reachMm;
        bool isCoarseFirst;
        bool isFound; // so the paths themselves are compared, not only "none" (step 1: the blockers stop it)
    };
    const std::vector<Step> steps{
        {k_both, 6.0, true, true},  {k_frontOnly, 2.0, true, false}, {k_both, 6.0, true, true},
        {k_both, 6.0, true, true},  {k_frontOnly, 6.0, false, true}, {k_both, 1.0, false, true},
        {k_both, 4.0, false, true}, {k_frontOnly, 4.0, true, true},
    };
    PathSearch reused(board, facts);
    std::vector<std::size_t> windowCells;
    for (std::size_t i = 0; i < steps.size(); ++i) {
        const Step& step = steps[i];
        const PathQuery query = Query(step.layers, prices, step.reachMm);
        PathSearch fresh(board, facts);
        const std::optional<FoundPath> want =
            step.isCoarseFirst ? fresh.Find(query, copper) : fresh.FindFineOnly(query, copper);
        const std::optional<FoundPath> got =
            step.isCoarseFirst ? reused.Find(query, copper) : reused.FindFineOnly(query, copper);
        windowCells.push_back(fresh.GetLastWindowCells());
        EXPECT_EQ(want.has_value(), step.isFound) << "search " << i;
        ASSERT_EQ(got.has_value(), want.has_value()) << "search " << i;
        EXPECT_EQ(reused.GetLastClosedStates(), fresh.GetLastClosedStates()) << "search " << i;
        EXPECT_EQ(reused.GetLastWindowCells(), fresh.GetLastWindowCells()) << "search " << i;
        if (got && want) {
            EXPECT_EQ(got->corners, want->corners) << "search " << i;
            EXPECT_EQ(got->costNm, want->costNm) << "search " << i;
            EXPECT_EQ(got->entered, want->entered) << "search " << i;
            EXPECT_EQ(got->vias, want->vias) << "search " << i;
        }
    }
    // A smaller window after a larger one: the records it leaves unused must not show through.
    EXPECT_LT(windowCells[1], windowCells[0]); // reach 2 mm after 6 mm
    EXPECT_LT(windowCells[5], windowCells[4]); // 1 mm after 6 mm
    EXPECT_LT(windowCells[6], windowCells[4]); // 4 mm after 1 mm, still under 6 mm
}

// M7b-T12 (the M7b plan's "T12 rule, part 1", points 3 and 5): the memory of crowded places. Entering
// another net's passable item costs its price plus the memory's price for each count of the memory's cell
// the path enters it in, on its layer; a via that enters an item pays the cell's highest count over the
// layers; free cells never pay; and the coarse search pays the same.

// The path found; the caller has checked that there is one (an empty path if not, so a check fails).
FoundPath Got(const std::optional<FoundPath>& found)
{
    return found.value_or(FoundPath{});
}

// `count` take-outs in each cell of the memory's column that holds x = `xMm`, from y = -1 to 11 mm, on
// `layer`: wherever in that column a path enters an item, it finds the count.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): a layer, then how many times
void RaiseColumn(PlaceMemory& memory, const double xMm, const std::size_t layer, const int count)
{
    for (int row = -1; row <= 11; ++row) {
        for (int k = 0; k < count; ++k) {
            memory.Raise(Mm(xMm, row + 0.5), layer);
        }
    }
}

// Net 1's track from y = 3 mm down past the board's edge, as in AnotherNetsTrackIsEnteredOnlyWhenCheaper...:
// a path from A to B enters it on its left side, near x = 9.7 mm, so in the memory's column from 9 to 10 mm.
struct TrackAcross
{
    TestBoard test;
    Board board = test.Build();
    RoutingFacts facts = test.Facts(board);
    std::vector<SearchCopper> copper{Track(NetIndex{1}, Mm(10, 3), Mm(10, 11))};
    std::vector<std::int64_t> cheap{1 * k_nmPerMm};
};

TEST(PathSearchMemory, EnteringAnItemCostsItsPricePlusTheMemorysPriceForEachCount)
{
    const TrackAcross across;
    PathSearch search(across.board, across.facts);
    const PathQuery plain = Query(k_frontOnly, across.cheap);
    const std::optional<FoundPath> before = search.FindFineOnly(plain, across.copper);
    ASSERT_TRUE(before.has_value());
    ASSERT_EQ(Got(before).entered, std::vector<std::uint32_t>{0});

    PlaceMemory memory(2);
    RaiseColumn(memory, 9.5, 0, 2);
    PathQuery withMemory = plain;
    withMemory.memory = &memory;
    withMemory.memoryPriceNm = 300'000; // 2 x 0.3 mm: still cheaper than the way round (about 2 mm)
    const std::optional<FoundPath> after = search.FindFineOnly(withMemory, across.copper);
    ASSERT_TRUE(after.has_value());
    EXPECT_EQ(Got(after).corners, Got(before).corners);
    EXPECT_EQ(Got(after).entered, Got(before).entered);
    EXPECT_EQ(Got(after).costNm, Got(before).costNm + (std::int64_t{2} * 300'000));
}

TEST(PathSearchMemory, WithAHighEnoughCountTheSearchGoesRound)
{
    const TrackAcross across;
    PathSearch search(across.board, across.facts);
    PlaceMemory memory(2);
    RaiseColumn(memory, 9.5, 0, 4);
    PathQuery query = Query(k_frontOnly, across.cheap);
    query.memory = &memory;
    query.memoryPriceNm = 1 * k_nmPerMm; // 1 mm + 4 x 1 mm: dearer than the way round
    const std::optional<FoundPath> round = search.FindFineOnly(query, across.copper);
    ASSERT_TRUE(round.has_value());
    EXPECT_TRUE(Got(round).entered.empty());
    EXPECT_GT(Got(round).corners.size(), 2U);
    EXPECT_TRUE(IsOctilinear(Got(round)));
}

TEST(PathSearchMemory, NoPriceOrNoMemoryGivesTheVeryPathOfBefore)
{
    const TrackAcross across;
    PathSearch search(across.board, across.facts);
    const PathQuery plain = Query(k_frontOnly, across.cheap);
    const std::optional<FoundPath> before = search.Find(plain, across.copper);
    ASSERT_TRUE(before.has_value());

    PlaceMemory memory(2);
    RaiseColumn(memory, 9.5, 0, 50);
    PathQuery priceless = plain;
    priceless.memory = &memory;
    priceless.memoryPriceNm = 0;
    PathQuery memoryless = plain;
    memoryless.memoryPriceNm = 5 * k_nmPerMm; // a price, but no memory to count with
    for (const PathQuery& query : {priceless, memoryless}) {
        const std::optional<FoundPath> after = search.Find(query, across.copper);
        ASSERT_TRUE(after.has_value());
        EXPECT_EQ(Got(after).corners, Got(before).corners);
        EXPECT_EQ(Got(after).entered, Got(before).entered);
        EXPECT_EQ(Got(after).costNm, Got(before).costNm);
    }
}

TEST(PathSearchMemory, ACountInAnotherCellOrOnAnotherLayerChangesNothing)
{
    const TrackAcross across;
    PathSearch search(across.board, across.facts);
    const PathQuery plain = Query(k_frontOnly, across.cheap);
    const std::optional<FoundPath> before = search.FindFineOnly(plain, across.copper);
    ASSERT_TRUE(before.has_value());

    PlaceMemory memory(2);
    RaiseColumn(memory, 8.5, 0, 9);  // left of where the path enters: free cells there
    RaiseColumn(memory, 10.5, 0, 9); // inside the track: the path is in it already, nothing is entered
    RaiseColumn(memory, 9.5, 1, 9);  // the very cells, but on B.Cu
    PathQuery query = plain;
    query.memory = &memory;
    query.memoryPriceNm = 1 * k_nmPerMm;
    const std::optional<FoundPath> after = search.FindFineOnly(query, across.copper);
    ASSERT_TRUE(after.has_value());
    EXPECT_EQ(Got(after).corners, Got(before).corners);
    EXPECT_EQ(Got(after).costNm, Got(before).costNm);
}

// A board where every path needs one via, and every place a via may stand is inside net 1's track on B.Cu:
// pad B on B.Cu only, vias kept out of the board but for a narrow band (x 9.2 to 9.4 mm for a via's centre),
// and net 1's track on B.Cu along x = 9.3 mm.
struct ViaIntoATrack
{
    static RuleArea NoVias(const std::string& name, const Box& box)
    {
        RuleArea area;
        area.id = area.name = name;
        area.layers = {"F.Cu", "B.Cu"};
        area.outlines = {{box.min, {box.max.x, box.min.y}, box.max, {box.min.x, box.max.y}}};
        area.box = box;
        area.noVias = true;
        return area;
    }

    static TestBoard Keepouts()
    {
        TestBoard keepouts;
        keepouts.keepouts = {NoVias("left", MmBox(-1.0, -1.0, 8.9, 11.0)),
                             NoVias("right", MmBox(9.7, -1.0, 21.0, 11.0))};
        return keepouts;
    }

    static RoutingFacts BOnBack(const TestBoard& test, const Board& board)
    {
        RoutingFacts made = test.Facts(board);
        made.padCopperLayers[1] = k_back; // pad B
        return made;
    }

    TestBoard test = Keepouts();
    Board board = test.Build();
    RoutingFacts facts = BOnBack(test, board);
    std::vector<SearchCopper> copper{
        {CopperKind::k_Track, NetIndex{1}, 1, Mm(9.3, -1), Mm(9.3, 11), Nm(200'000), Nm(0), false, false}};
    std::vector<std::int64_t> cheap{1 * k_nmPerMm};
};

TEST(PathSearchMemory, AViaThatEntersAnItemPaysTheCellsHighestCountOverTheLayers)
{
    const ViaIntoATrack into;
    PathSearch search(into.board, into.facts);
    const PathQuery plain = Query(k_both, into.cheap);
    const std::optional<FoundPath> before = search.FindFineOnly(plain, into.copper);
    ASSERT_TRUE(before.has_value());
    ASSERT_EQ(Got(before).vias, 1);
    ASSERT_EQ(Got(before).entered, std::vector<std::uint32_t>{0});

    PlaceMemory memory(2);
    RaiseColumn(memory, 9.5, 0, 3); // F.Cu, where the via starts
    RaiseColumn(memory, 9.5, 1, 1); // B.Cu, where it lands in the track
    PathQuery query = plain;
    query.memory = &memory;
    query.memoryPriceNm = 100'000;
    const std::optional<FoundPath> after = search.FindFineOnly(query, into.copper);
    ASSERT_TRUE(after.has_value());
    EXPECT_EQ(Got(after).corners, Got(before).corners);
    // The highest count (3), once: not the sum (4), and not again for landing in the item the via entered.
    EXPECT_EQ(Got(after).costNm, Got(before).costNm + (std::int64_t{3} * 100'000));
}

TEST(PathSearchMemory, FreeCellsNeverPay)
{
    const TestBoard test;
    const Board board = test.Build();
    const RoutingFacts facts = test.Facts(board);
    PathSearch search(board, facts);
    const std::optional<FoundPath> before = search.Find(Query(k_both, {}), {});
    ASSERT_TRUE(before.has_value());

    PlaceMemory memory(2);
    for (int column = -1; column <= 21; ++column) {
        RaiseColumn(memory, column + 0.5, 0, 3);
        RaiseColumn(memory, column + 0.5, 1, 3);
    }
    PathQuery query = Query(k_both, {});
    query.memory = &memory;
    query.memoryPriceNm = 5 * k_nmPerMm;
    const std::optional<FoundPath> after = search.Find(query, {});
    ASSERT_TRUE(after.has_value());
    EXPECT_EQ(Got(after).corners, Got(before).corners);
    EXPECT_EQ(Got(after).costNm, Got(before).costNm);
}

// The rule's point 5: with a memory, the coarse search first, then the fine one in its corridor, still finds
// a path wherever the fine search alone does, through the same items.
TEST(PathSearchMemory, CoarseThenFineStillFindsAPathWhereverTheFineSearchAloneDoes)
{
    PlaceMemory memory(2);
    for (const double column : {8.5, 9.5, 10.5}) {
        RaiseColumn(memory, column, 0, 2);
        RaiseColumn(memory, column, 1, 2);
    }
    const auto check = [&memory](const char* name, const Board& board, const RoutingFacts& facts,
                                 const std::vector<SearchCopper>& copper, PathQuery query) {
        query.memory = &memory;
        query.memoryPriceNm = 300'000;
        PathSearch search(board, facts);
        const std::optional<FoundPath> fineOnly = search.FindFineOnly(query, copper);
        const std::optional<FoundPath> found = search.Find(query, copper);
        ASSERT_TRUE(fineOnly.has_value()) << name;
        ASSERT_TRUE(found.has_value()) << name << ": the law";
        EXPECT_EQ(Got(found).entered, Got(fineOnly).entered) << name;
        EXPECT_EQ(Got(found).vias, Got(fineOnly).vias) << name;
    };

    const TrackAcross across;
    check("through a track, the memory's price paid", across.board, across.facts, across.copper,
          Query(k_frontOnly, across.cheap));
    const std::vector<SearchCopper> wholeHeight{Track(NetIndex{1}, Mm(10, -1), Mm(10, 11))};
    check("only through a track", across.board, across.facts, wholeHeight, Query(k_frontOnly, across.cheap));
    const ViaIntoATrack into;
    check("a via into a track", into.board, into.facts, into.copper, Query(k_both, into.cheap));
}

// M7b-T13: the queue's order on equal f (cost so far plus estimate): the lower estimate first, then the lower
// state. Where several paths cost the same, that order alone picks one, so the two tests below hold the path
// and the count of closed states as plain numbers. They were taken from the code as it stands (the code is
// the reference: on these boards no other check could give them). They pin the order: a change to it, made on
// purpose, must change these numbers too, knowingly.

// A path from A to B (put 4 mm to its right), round one 0.2 x 1 mm blocker of no net standing across the
// pads' row half way, its two ends equally far above and below the row: the way above and the way below cost
// the same, and meet at B with the same estimate. Only the state number breaks the tie: the lower state (the
// upper row) wins, so the path goes above.
TEST(PathSearchOrder, OfTwoEqualWaysTheLowerStateWins)
{
    TestBoard test;
    test.bXMm = 6.0;
    test.blockers = {MmBox(3.9, 4.5125, 4.1, 5.5125)};
    const Board board = test.Build();
    const RoutingFacts facts = test.Facts(board);
    PathSearch search(board, facts);
    const FoundPath path = Got(search.FindFineOnly(Query(k_frontOnly, {}), {}));
    const std::vector<PathCorner> above{{Point{Nm(2'012'500), Nm(5'012'500)}, 0},
                                        {Point{Nm(2'962'500), Nm(5'012'500)}, 0},
                                        {Point{Nm(3'787'500), Nm(4'187'500)}, 0},
                                        {Point{Nm(5'187'500), Nm(4'187'500)}, 0},
                                        {Point{Nm(6'012'500), Nm(5'012'500)}, 0}};
    EXPECT_EQ(path.corners, above);
    EXPECT_EQ(path.costNm, 4'758'430);
    EXPECT_EQ(search.GetLastClosedStates(), 9'995U);
}

// A path from A to B put 4 mm right and 2 mm down, with a 0.2 mm blocker of no net at (4, 6) mm, between the
// two ways of one cost: the diagonal first, or the row first. Here states of the same f but different
// estimates meet on the way, and the lower estimate taken first gives the diagonal first. The blocker stands
// at the centre of the band of paths of that cost, so such a path passes it on the diagonal's side or on
// the row's.
TEST(PathSearchOrder, OnEqualCostTheLowerEstimateGoesFirst)
{
    TestBoard test;
    test.bXMm = 6.0;
    test.bYMm = 7.0;
    test.blockers = {MmBox(3.9, 5.9, 4.1, 6.1)};
    const Board board = test.Build();
    const RoutingFacts facts = test.Facts(board);
    PathSearch search(board, facts);
    const FoundPath path = Got(search.FindFineOnly(Query(k_frontOnly, {}), {}));
    const std::vector<PathCorner> diagonalFirst{{Point{Nm(2'012'500), Nm(5'012'500)}, 0},
                                                {Point{Nm(4'012'500), Nm(7'012'500)}, 0},
                                                {Point{Nm(6'012'500), Nm(7'012'500)}, 0}};
    EXPECT_EQ(path.corners, diagonalFirst);
    EXPECT_EQ(path.costNm, 4'853'400);
    EXPECT_EQ(search.GetLastClosedStates(), 8'223U);
}

} // namespace
