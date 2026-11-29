// L1-V2 (the M7c plan's "T6a's rule and design", design points 2 and 3; its unit tests 1 to 7): which pads
// are walled in, and where each walled-in power pad's stub and via would go, on hand-made boards with no
// KiCad. Nothing here places copper: the tests read the plan.
//
// The chips: rows of pads 0.3 mm wide and 1.5 mm long, 2 mm above the part's centre, on F.Cu. GND, VBUS and
// WIDE are in a power class (0.4 mm track, 0.15 mm clearance, via 0.8 / 0.4 mm); S1 to S3 are signals
// (0.2 mm). At 0.5 mm pitch a 0.4 mm track keeps exactly 0.15 mm from the neighbours on the pad's axis, so
// the search's corner margin walls such a pin in.

#include "perfboard/solvers/PourJoins.hpp"

#include "HandBoards.hpp"
#include "perfboard/model/BoardBuilder.hpp"
#include "perfboard/model/Pose.hpp"
#include "perfboard/model/Pours.hpp"
#include "perfboard/model/RoutingWalls.hpp"
#include "perfboard/model/Wirelength.hpp"
#include "perfboard/solvers/PathSearch.hpp"
#include "perfboard/solvers/RoutePasses.hpp"
#include "perfboard/solvers/RoutePieces.hpp"
#include "perfboard/solvers/WallShapes.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <vector>

namespace {

using perfboard::core::Nm;
using namespace perfboard::model;
using namespace perfboard::solvers;
using perfboard::solvers::test::Mm;
using perfboard::solvers::test::MmBox;

constexpr std::uint32_t k_gnd = 0;
constexpr std::uint32_t k_s1 = 1;
constexpr std::uint32_t k_s2 = 2;
constexpr std::uint32_t k_s3 = 3;
constexpr std::uint32_t k_vbus = 4;
constexpr std::uint32_t k_wide = 5;
constexpr std::uint64_t k_bothLayers = 0b11;
constexpr std::size_t k_back = 1;

struct Chip
{
    std::string name;
    double x = 0.0;
    double y = 0.0;
    double pitch = 0.5;
    std::vector<std::uint32_t> nets;
    double rowY = -2.0;   // the pads' y in the part's frame
    double degrees = 0.0; // the part's turn
};

// A 40 x 40 mm board of chips, on two layers, with its walls (each pad's copper on F.Cu) and its pours.
struct Fixture
{
    explicit Fixture(const std::vector<Chip>& chips) : board(Build(chips)), facts(Facts(board, chips))
    {
        for (std::uint32_t pad = 0; pad < board.PadCount(); ++pad) {
            Wall wall;
            wall.kind = WallKind::k_PadCopper;
            const ExactPose& pose = board.GetExactPoseConst(board.GetPart({pad}));
            const Box& lib = facts.padLibCopper[pad];
            wall.shape.kind = WallShapeKind::k_Polygon; // the pad's copper as turned, exactly as the model
            wall.shape.points = {ApplyExact(lib.min, pose), ApplyExact({lib.max.x, lib.min.y}, pose),
                                 ApplyExact(lib.max, pose), ApplyExact({lib.min.x, lib.max.y}, pose)};
            wall.layers = 0b01;
            wall.net = board.GetNet({pad});
            wall.pad = PadIndex{pad};
            walls.walls.push_back(wall);
        }
        pours.netMinTrackWidthNm.assign(board.NetCount(), Nm(100'000));
        AddPour(k_gnd, k_back, MmBox(0, 0, 40, 40)); // a GND plane on B.Cu
    }

    static Board Build(const std::vector<Chip>& chips)
    {
        BoardBuilder builder({"GND", "S1", "S2", "S3", "VBUS", "WIDE"});
        builder.SetOutlineBox(MmBox(0, 0, 40, 40));
        for (const Chip& chip : chips) {
            PartInput input = perfboard::solvers::test::Part(chip.name, chip.x, chip.y, 8, 8);
            input.pose.angleDegrees = chip.degrees;
            const PartIndex part = builder.AddPart(input);
            for (std::size_t i = 0; i < chip.nets.size(); ++i) {
                builder.AddPad({part, Mm(LibX(chip, i), chip.rowY), NetIndex{chip.nets[i]}, std::nullopt});
            }
        }
        return builder.Build();
    }

    static double LibX(const Chip& chip, const std::size_t i)
    {
        return (static_cast<double>(i) - (static_cast<double>(chip.nets.size() - 1) / 2.0)) * chip.pitch;
    }

    static RoutingFacts Facts(const Board& board, const std::vector<Chip>& chips)
    {
        RoutingFacts facts;
        for (const Chip& chip : chips) {
            for (std::size_t i = 0; i < chip.nets.size(); ++i) {
                const double x = LibX(chip, i);
                facts.padLibCopper.push_back(MmBox(x - 0.15, chip.rowY - 0.75, x + 0.15, chip.rowY + 0.75));
            }
        }
        facts.padCopperLayers.assign(board.PadCount(), 0b1);
        facts.copperLayers = {{0, "F.Cu", false}, {2, "B.Cu", false}};
        facts.minimums.clearance = Nm(150'000);
        facts.minimums.trackWidth = Nm(100'000);
        facts.minimums.holeClearance = Nm(200'000);
        facts.minimums.holeToHole = Nm(250'000);
        facts.minimums.copperEdgeClearance = Nm(300'000);
        const NetSizes power{Nm(400'000), Nm(150'000), Nm(800'000), Nm(400'000)};
        const NetSizes signal{Nm(200'000), Nm(150'000), Nm(600'000), Nm(300'000)};
        for (std::uint32_t net = 0; net < board.NetCount(); ++net) {
            const bool isPower = net == k_gnd || net == k_vbus || net == k_wide;
            facts.netSizes.push_back(isPower ? power : signal);
            facts.netSizes.push_back(isPower ? power : signal);
        }
        facts.netTrackLayers.assign(board.NetCount(), 0b101);
        facts.netCanHaveVias.assign(board.NetCount(), 1);
        return facts;
    }

    // A pour of `net` on `layer`: the box, less the hole if one is given.
    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the net, then the layer, as model::Pour
    void AddPour(const std::uint32_t net, const std::size_t layer, const Box& box,
                 const std::optional<Box>& hole = std::nullopt)
    {
        const auto ring = [](const Box& b) {
            return std::vector<Point>{b.min, {b.max.x, b.min.y}, b.max, {b.min.x, b.max.y}};
        };
        Pour pour;
        pour.net = NetIndex{net};
        pour.layer = layer;
        pour.rings = {ring(box)};
        if (hole) {
            pour.rings.push_back(ring(*hole));
        }
        pour.clearanceNm = Nm(200'000);
        pour.minWidthNm = Nm(250'000);
        pours.pours.push_back(pour);
    }

    // A keepout box on both layers.
    void AddKeepout(const Box& box, const bool isNoTracks, const bool isNoVias)
    {
        Wall wall;
        wall.kind = WallKind::k_Keepout;
        wall.shape.kind = WallShapeKind::k_Box;
        wall.shape.box = box;
        wall.layers = k_bothLayers;
        wall.noTracks = isNoTracks;
        wall.noVias = isNoVias;
        walls.walls.push_back(wall);
    }

    [[nodiscard]] std::vector<WalledInPad> Walled() const
    {
        const RouteCopper store(board, facts, &walls);
        return FindWalledInPads(board, facts, walls, pours, k_bothLayers, store);
    }

    [[nodiscard]] std::vector<PourJoin> Plan() const
    {
        const RouteCopper store(board, facts, &walls);
        const std::vector<WalledInPad> walled =
            FindWalledInPads(board, facts, walls, pours, k_bothLayers, store);
        return PlanPourJoins(board, facts, walls, pours, walled, store);
    }

    Board board;
    RoutingFacts facts;
    RoutingWalls walls;
    PourFacts pours;
};

// U1's middle pin (pad 2, GND, at 10, 8) is the one walled in.
Chip U1()
{
    return {"U1", 10.0, 10.0, 0.5, {k_gnd, k_s1, k_gnd, k_s2, k_s3}};
}

// A pad's copper on B.Cu only, of `net`.
Wall BackPad(const std::uint32_t net, const Box& box)
{
    Wall wall;
    wall.kind = WallKind::k_PadCopper;
    wall.shape.kind = WallShapeKind::k_Box;
    wall.shape.box = box;
    wall.layers = 0b10;
    wall.net = NetIndex{net};
    return wall;
}

const SearchCopper* ViaOf(const PourJoin& join)
{
    return !join.pieces.empty() && join.pieces.back().kind == CopperKind::k_Via ? &join.pieces.back()
                                                                                : nullptr;
}

// Test 1: walled in at 0.5 mm pitch with a 0.4 mm track; not at the row's end, not at 0.65 mm pitch, not
// with a 0.2 mm track. A walled-in pad of a net with no pour is a signal pad.
TEST(PourJoinsTest, FindsThePadsNoTrackOfTheirWidthCanLeave)
{
    const Chip wide{"U2", 10.0, 30.0, 0.65, {k_s1, k_gnd, k_s2}};
    const Chip signal{"U3", 30.0, 10.0, 0.5, {k_s1, k_wide, k_s2}};
    const Fixture f({U1(), wide, signal});
    const std::vector<WalledInPad> walled = f.Walled();
    ASSERT_EQ(walled.size(), 2U);
    EXPECT_EQ(walled[0].pad, PadIndex{2}); // U1's middle GND pin; not pad 0 at the row's end, not the S pins
    EXPECT_TRUE(walled[0].hasPour);
    EXPECT_EQ(walled[0].first.why, WalledWhy::k_Closed);
    EXPECT_EQ(walled[1].pad, PadIndex{9}); // U3's WIDE pin: no pour, so a signal pad
    EXPECT_FALSE(walled[1].hasPour);
    // The search's own rule at that pin: the cell of its centre point is closed for 0.4 mm, free for 0.3 mm.
    const Point cell = SearchCellCentre(Mm(10, 8));
    EXPECT_TRUE(ClosingWall(f.walls, f.facts, NetIndex{k_gnd}, 0, Nm(400'000), cell).has_value());
    EXPECT_FALSE(ClosingWall(f.walls, f.facts, NetIndex{k_gnd}, 0, Nm(300'000), cell).has_value());
    // Only the walled-in pads of a net with a pour get a plan.
    const std::vector<PourJoin> joins = f.Plan();
    ASSERT_EQ(joins.size(), 1U);
    EXPECT_EQ(joins[0].pad, PadIndex{2});
}

// Test 3, the main case, and test 7: the neck is the pad's narrow side; the stub runs toward the part's
// centre (south), as short as the via's clearance from the pads allows, and every piece passes the exact
// check; the same input gives the same plan.
TEST(PourJoinsTest, PlansAThinStubTowardThePartsCentreAndAViaIntoThePlane)
{
    const Fixture f({U1()});
    const std::vector<PourJoin> joins = f.Plan();
    ASSERT_EQ(joins.size(), 1U);
    const PourJoin& join = joins[0];
    EXPECT_EQ(join.end, PourJoinEnd::k_Via);
    EXPECT_EQ(join.neckNm, Nm(300'000));
    EXPECT_EQ(join.layer, 0U);
    ASSERT_EQ(join.pieces.size(), 2U); // one straight leg, then the via
    EXPECT_EQ(join.pieces[0].a, Mm(10, 8));
    // 0.4 mm of via radius and 0.15 mm of clearance below the pad's end at y = 8.75.
    EXPECT_EQ(join.pieces[1].a, Mm(10, 9.3));
    EXPECT_EQ(join.stubNm, Nm(1'300'000));
    EXPECT_EQ(join.pour, std::optional<std::uint32_t>(0));
    const ShapeWalls check(f.walls, f.facts);
    for (const SearchCopper& piece : join.pieces) {
        EXPECT_TRUE(check.IsClear(piece));
    }
    const std::vector<PourJoin> again = f.Plan();
    ASSERT_EQ(again.size(), 1U);
    ASSERT_EQ(again[0].pieces.size(), join.pieces.size());
    for (std::size_t i = 0; i < join.pieces.size(); ++i) {
        EXPECT_EQ(again[0].pieces[i].a, join.pieces[i].a);
        EXPECT_EQ(again[0].pieces[i].b, join.pieces[i].b);
        EXPECT_EQ(again[0].pieces[i].widthNm, join.pieces[i].widthNm);
    }
}

// A row below the part's centre: the stub goes north (direction 6), toward the centre, though south (2) is
// as short and has the lower number.
TEST(PourJoinsTest, TheStubPointsTowardThePartsCentreFirst)
{
    Chip below = U1();
    below.rowY = 2.0;
    const Fixture f({below});
    const std::vector<PourJoin> joins = f.Plan();
    ASSERT_EQ(joins.size(), 1U);
    const SearchCopper* via = ViaOf(joins[0]);
    ASSERT_NE(via, nullptr);
    EXPECT_EQ(via->a, Mm(10, 10.7));
}

// A track's end at the pad's centre point that the exact check refuses (a keepout for tracks over the pad):
// walled in as the passes' `no_access`.
TEST(PourJoinsTest, AnEndTheExactCheckRefusesIsWalledIn)
{
    Fixture f({{"U7", 10.0, 10.0, 1.0, {k_s1, k_s2}}});
    f.AddKeepout(MmBox(9.4, 7.9, 9.6, 8.1), true, false); // over S1's centre, at (9.5, 8)
    const std::vector<WalledInPad> walled = f.Walled();
    ASSERT_EQ(walled.size(), 1U);
    EXPECT_EQ(walled[0].pad, PadIndex{0});
    EXPECT_EQ(walled[0].first.why, WalledWhy::k_NoAccess);
    EXPECT_FALSE(walled[0].hasPour);
}

// Test 2: a minimum above the narrow side wins; a pad walled in even at the minimum has no site.
TEST(PourJoinsTest, TheNeckNeverGoesUnderTheNetsSmallestWidth)
{
    Fixture f({U1()});
    f.pours.netMinTrackWidthNm[k_gnd] = Nm(350'000);
    std::vector<PourJoin> joins = f.Plan();
    ASSERT_EQ(joins.size(), 1U);
    EXPECT_EQ(joins[0].end, PourJoinEnd::k_Via);
    EXPECT_EQ(joins[0].neckNm, Nm(350'000));
    f.pours.netMinTrackWidthNm[k_gnd] = Nm(400'000);
    joins = f.Plan();
    ASSERT_EQ(joins.size(), 1U);
    EXPECT_EQ(joins[0].end, PourJoinEnd::k_NoSite);
    EXPECT_EQ(joins[0].why, NoSiteWhy::k_WalledAtMinimum);
    EXPECT_TRUE(joins[0].pieces.empty());
}

// Test 3: a keepout for vias inside the part sends the stub the other way, as short.
TEST(PourJoinsTest, AViaKeepoutSendsTheStubTheOtherWay)
{
    Fixture f({U1()});
    f.AddKeepout(MmBox(9.5, 8.9, 10.5, 12.0), false, true);
    const std::vector<PourJoin> joins = f.Plan();
    ASSERT_EQ(joins.size(), 1U);
    ASSERT_EQ(joins[0].end, PourJoinEnd::k_Via);
    ASSERT_EQ(joins[0].pieces.size(), 2U);
    EXPECT_EQ(joins[0].pieces[1].a, Mm(10, 6.7));
    EXPECT_EQ(joins[0].stubNm, Nm(1'300'000));
}

// Test 3: with vias kept off the pad's axis both ways, the stub takes a second leg at 45°.
TEST(PourJoinsTest, ASecondLegWhenTheStraightWayIsBlockedBothWays)
{
    Fixture f({U1()});
    f.AddKeepout(MmBox(9.6, 0, 10.4, 40), false, true);
    const std::vector<PourJoin> joins = f.Plan();
    ASSERT_EQ(joins.size(), 1U);
    ASSERT_EQ(joins[0].end, PourJoinEnd::k_Via);
    ASSERT_EQ(joins[0].pieces.size(), 3U);
    const SearchCopper& second = joins[0].pieces[1];
    const std::int64_t dx = (second.b.x - second.a.x).GetValue();
    const std::int64_t dy = (second.b.y - second.a.y).GetValue();
    EXPECT_NE(dx, 0);
    EXPECT_EQ(dx < 0 ? -dx : dx, dy < 0 ? -dy : dy);
    const ShapeWalls check(f.walls, f.facts);
    for (const SearchCopper& piece : joins[0].pieces) {
        EXPECT_TRUE(check.IsClear(piece));
    }
}

// Test 3: inside a fence of keepout lines close round the pin, nothing fits within 3 mm.
TEST(PourJoinsTest, NoSiteWhenNothingFitsWithinReach)
{
    Fixture f({U1()});
    const std::vector<std::vector<double>> fence = {
        {9.3, 7.05, 10.8, 7.05}, {10.8, 7.05, 10.8, 8.95}, {10.8, 8.95, 9.3, 8.95}, {9.3, 8.95, 9.3, 7.05}};
    for (const std::vector<double>& line : fence) {
        Wall wall;
        wall.kind = WallKind::k_Keepout;
        wall.shape.kind = WallShapeKind::k_Line;
        wall.shape.a = Mm(line[0], line[1]);
        wall.shape.b = Mm(line[2], line[3]);
        wall.shape.widthNm = Nm(50'000);
        wall.layers = k_bothLayers;
        wall.noTracks = true;
        wall.noVias = true;
        f.walls.walls.push_back(wall);
    }
    const std::vector<PourJoin> joins = f.Plan();
    ASSERT_EQ(joins.size(), 1U);
    EXPECT_EQ(joins[0].end, PourJoinEnd::k_NoSite);
    EXPECT_EQ(joins[0].why, NoSiteWhy::k_NothingInReach);
    EXPECT_EQ(joins[0].neckNm, Nm(300'000));
}

// Test 4: a plane with a hole over the left side (its outline's box holds the whole board): the via lands
// inside the outline, outside the hole, by the via's radius plus the pour's smallest width; and it keeps the
// pour's clearance plus that width from another net's pad there.
TEST(PourJoinsTest, TheViaLandsInsideThePourAndLeavesTheFillRoom)
{
    Fixture f({U1()});
    f.pours.pours.clear();
    f.AddPour(k_gnd, k_back, MmBox(0, 0, 40, 40), MmBox(1, 1, 10.7, 39));
    std::vector<PourJoin> joins = f.Plan();
    ASSERT_EQ(joins.size(), 1U);
    const SearchCopper* via = ViaOf(joins[0]);
    ASSERT_NE(via, nullptr);
    EXPECT_GE(via->a.x, Mm(11.35, 0).x); // the hole's edge 10.7, plus 0.4 and 0.25
    const Point first = via->a;
    // A pad of S1 on B.Cu whose copper starts 0.7 mm right of that via's centre: the walls allow it there
    // (0.4 + 0.15 = 0.55), the fill does not (0.4 + 0.2 + 0.25 = 0.85).
    f.walls.walls.push_back(BackPad(k_s1, {{first.x + Nm(700'000), first.y - Nm(100'000)},
                                           {first.x + Nm(900'000), first.y + Nm(100'000)}}));
    const WallShape pad = f.walls.walls.back().shape;
    joins = f.Plan();
    ASSERT_EQ(joins.size(), 1U);
    via = ViaOf(joins[0]);
    ASSERT_NE(via, nullptr);
    EXPECT_NE(via->a, first);
    EXPECT_GE(GapNm(pad, via->a, via->a), 850'000);
}

// Test 5: two walled-in pads side by side: two vias, the second kept hole to hole from the first.
TEST(PourJoinsTest, TwoPinsSideBySideGetTwoViasClearOfEachOther)
{
    Fixture f({{"U5", 10.0, 10.0, 0.5, {k_s1, k_gnd, k_s2, k_gnd, k_s3}}});
    for (std::size_t layer = 0; layer < 2; ++layer) {
        NetSizes& gnd = f.facts.netSizes[(std::size_t{k_gnd} * 2) + layer];
        gnd.viaDiameter = Nm(1'200'000);
        gnd.viaDrill = Nm(900'000);
    }
    const std::vector<PourJoin> joins = f.Plan();
    ASSERT_EQ(joins.size(), 2U);
    const SearchCopper* a = ViaOf(joins[0]);
    const SearchCopper* b = ViaOf(joins[1]);
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    // Straight south both would stand 1 mm apart, their 0.9 mm holes 0.1 mm apart: less than 0.25 mm.
    EXPECT_FALSE(ViaHoleShort(a->a, a->drillNm, b->a, b->drillNm, f.facts.minimums.holeToHole).has_value());
}

// VBUS has a pour on the pin's own layer only, so no via site: nothing is placed (no stub without a via, the
// lead's decision of 2026-11-19, B713), and the plan says why.
TEST(PourJoinsTest, NoPourOnAnotherLayerGivesNoSite)
{
    Fixture f({{"U6", 10.0, 10.0, 0.5, {k_s1, k_vbus, k_s2}}});
    f.AddPour(k_vbus, 0, MmBox(30, 30, 40, 40));
    const std::vector<PourJoin> joins = f.Plan();
    ASSERT_EQ(joins.size(), 1U);
    EXPECT_EQ(joins[0].end, PourJoinEnd::k_NoSite);
    EXPECT_EQ(joins[0].why, NoSiteWhy::k_NoPourOnAnotherLayer);
    EXPECT_TRUE(joins[0].pieces.empty());
}

// Review item 5: a later join's via keeps out of an earlier join's ring (its pour's clearance plus smallest
// width round the via, on the pour's layer). GND's plane is on In1.Cu, VBUS's on B.Cu; their pins stand 1 mm
// apart, and a keepout keeps every via south of the row: straight south the two vias would stand 1 mm apart,
// which copper alone allows (0.8 mm of copper and 0.15 mm of clearance), but not GND's ring: at least 1.25 mm
// (0.8 + 0.45).
TEST(PourJoinsTest, ALaterJoinKeepsOutOfAnEarlierJoinsRing)
{
    Fixture f({{"U10", 10.0, 10.0, 0.5, {k_s1, k_gnd, k_s2, k_vbus, k_s3}}});
    f.facts.copperLayers = {{0, "F.Cu", false}, {4, "In1.Cu", false}, {2, "B.Cu", false}};
    f.facts.netSizes.clear();
    const NetSizes power{Nm(400'000), Nm(150'000), Nm(800'000), Nm(400'000)};
    const NetSizes signal{Nm(200'000), Nm(150'000), Nm(600'000), Nm(300'000)};
    for (std::uint32_t net = 0; net < f.board.NetCount(); ++net) {
        for (int layer = 0; layer < 3; ++layer) {
            f.facts.netSizes.push_back(net == k_gnd || net == k_vbus ? power : signal);
        }
    }
    f.facts.netTrackLayers.assign(f.board.NetCount(), 0b10101);
    f.pours.pours.clear();
    f.AddPour(k_gnd, 1, MmBox(0, 0, 40, 40));
    f.AddPour(k_vbus, 2, MmBox(0, 0, 40, 40));
    f.AddKeepout(MmBox(0, 0, 40, 7.4), false, true); // no via north of the row: both go south
    const std::vector<PourJoin> joins = f.Plan();
    ASSERT_EQ(joins.size(), 2U);
    const SearchCopper* gnd = ViaOf(joins[0]);
    const SearchCopper* vbus = ViaOf(joins[1]);
    ASSERT_NE(gnd, nullptr);
    ASSERT_NE(vbus, nullptr);
    EXPECT_GE(RoundedDistance(gnd->a, vbus->a), Nm(1'250'000));
}

// Review item 3: a kept track of another net (the board's own, locked) beside a GND pin at 0.65 mm pitch,
// where the pads alone leave room, walls the pin in, as the search sees that copper.
TEST(PourJoinsTest, KeptCopperOfAnotherNetWallsAPinIn)
{
    const Fixture f({{"U8", 10.0, 10.0, 0.65, {k_s1, k_gnd, k_s2}}});
    RouteCopper store(f.board, f.facts, &f.walls);
    EXPECT_TRUE(FindWalledInPads(f.board, f.facts, f.walls, f.pours, k_bothLayers, store).empty());
    const SearchCopper kept{CopperKind::k_Track, NetIndex{k_s1}, 0,    Mm(10.3, 6), Mm(10.3, 10),
                            Nm(100'000),         Nm(0),          true, false};
    static_cast<void>(store.Add(kept));
    const std::vector<WalledInPad> walled =
        FindWalledInPads(f.board, f.facts, f.walls, f.pours, k_bothLayers, store);
    ASSERT_EQ(walled.size(), 1U);
    EXPECT_EQ(walled[0].pad, PadIndex{1});
    EXPECT_EQ(walled[0].first.why, WalledWhy::k_Copper);
    // A cell 0.3 mm beside that track, below the pins, is closed for GND's 0.4 mm track by the copper alone
    // (0.05 + 0.2 + 0.15 and the margin), not by the walls.
    const Point beside = SearchCellCentre(Mm(10.6, 9.6));
    EXPECT_TRUE(IsPointClosed(f.walls, &store, f.facts, NetIndex{k_gnd}, 0, Nm(400'000), beside));
    EXPECT_FALSE(IsPointClosed(f.walls, nullptr, f.facts, NetIndex{k_gnd}, 0, Nm(400'000), beside));
}

// Review item 4: another net's pour of the same priority on the via's layer counts as over the net's own.
TEST(PourJoinsTest, AnotherNetsPourOfTheSamePriorityKeepsTheViaOut)
{
    Fixture f({U1()});
    f.pours.pours.clear();
    f.AddPour(k_gnd, k_back, MmBox(0, 0, 40, 40));
    f.AddPour(k_vbus, k_back, MmBox(0, 0, 40, 9.9)); // the same priority (0), over the row and below it
    const std::vector<PourJoin> joins = f.Plan();
    ASSERT_EQ(joins.size(), 1U);
    const SearchCopper* via = ViaOf(joins[0]);
    ASSERT_NE(via, nullptr);
    EXPECT_GE(via->a.y, Mm(0, 10.55).y); // 9.9 + 0.4 + 0.2 + 0.25 (and not north, inside VBUS)
}

// The stub's shape is kept with the plan: the main case is one straight leg south, toward the centre.
TEST(PourJoinsTest, TheStubsShapeIsKept)
{
    const Fixture f({U1()});
    const std::vector<PourJoin> joins = f.Plan();
    ASSERT_EQ(joins.size(), 1U);
    EXPECT_EQ(joins[0].dir, 2U);
    EXPECT_EQ(joins[0].firstSteps, 26);
    EXPECT_EQ(joins[0].turn, 0);
    EXPECT_EQ(joins[0].secondSteps, 0);
    EXPECT_TRUE(joins[0].isTowardCentre);
}

// Review item 9: the walled-in test agrees with the search. A GND pin between two signal pins, the pitch
// swept from 0.45 to 0.70 mm in 5 um steps, GND's track from 0.15 to 0.45 mm, three shifts of the part off
// the cell grid and the part turned 0 or 45 degrees; a free GND pad 5 mm away in open space. The pin is
// walled in exactly when the search finds no path from it, or the exact check refuses a track's end at its
// centre (the passes' `no_access`).
// One case of the sweep: whether FindWalledInPads lists the pin, and whether the search walls it in.
struct SweepAnswer
{
    bool isListed = false;
    bool isWalledBySearch = false;
};

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the pitch, then the track width, as the sweep
SweepAnswer SweepCase(const std::int64_t pitchUm, const std::int64_t widthUm, const double shift,
                      const double degrees)
{
    const double pitch = static_cast<double>(pitchUm) / 1000.0;
    Fixture f({{"U9", 10.0 + shift, 10.0 + shift, pitch, {k_s1, k_gnd, k_s2}, -2.0, degrees},
               {"F", 10.0, 5.0, 1.0, {k_gnd}, -2.0, 0.0}});
    for (std::size_t layer = 0; layer < 2; ++layer) {
        f.facts.netSizes[(std::size_t{k_gnd} * 2) + layer].trackWidth = Nm(widthUm * 1000);
    }
    const RouteCopper store(f.board, f.facts, &f.walls);
    const std::vector<WalledInPad> walled = FindWalledInPads(f.board, f.facts, f.walls, f.pours, 0b01, store);
    const Connection pads{NetIndex{k_gnd}, PadIndex{1}, PadIndex{3}};
    const SearchCopper end = LegProbe(pads, 0, f.board.GetBoardPosition(PadIndex{1}), f.facts);
    PathSearch search(f.board, f.facts);
    PathQuery query{pads.from, pads.to, pads.net, 0b01, {}, Nm(1'000'000), {}};
    query.walls = &f.walls;
    SweepAnswer answer;
    answer.isListed = std::ranges::any_of(walled, [](const WalledInPad& w) { return w.pad == PadIndex{1}; });
    answer.isWalledBySearch =
        !WallHitsOf(end, f.walls, f.facts).empty() || !search.Find(query, {}).has_value();
    return answer;
}

TEST(PourJoinsTest, TheWalledInTestAgreesWithTheSearch)
{
    std::int32_t disagreements = 0;
    std::int32_t walledCount = 0;
    std::int32_t cases = 0;
    for (std::int64_t pitchUm = 450; pitchUm <= 700; pitchUm += 5) {
        for (std::int64_t widthUm = 150; widthUm <= 450; widthUm += 50) {
            for (const double shift : {0.0, 0.007331, 0.013777}) {
                for (const double degrees : {0.0, 45.0}) {
                    const SweepAnswer answer = SweepCase(pitchUm, widthUm, shift, degrees);
                    const bool isOff = answer.isListed != answer.isWalledBySearch;
                    disagreements += isOff ? 1 : 0;
                    walledCount += answer.isListed ? 1 : 0;
                    ++cases;
                    EXPECT_FALSE(isOff && disagreements <= 5)
                        << "pitch " << pitchUm << " um, track " << widthUm << " um, shift " << shift
                        << " mm, " << degrees << " deg: listed " << answer.isListed << ", search "
                        << answer.isWalledBySearch;
                }
            }
        }
    }
    EXPECT_EQ(disagreements, 0) << "of " << cases << " cases";
    EXPECT_GT(walledCount, 0);     // the sweep has walled-in pins
    EXPECT_LT(walledCount, cases); // and free ones
}

} // namespace

namespace {

// The joins' pieces as the kernel places them (kernel/LoomPour.cpp): fixed, and marked as a join's.
void PlaceJoins(RouteCopper& store, const std::vector<PourJoin>& joins)
{
    for (const PourJoin& join : joins) {
        for (SearchCopper piece : join.pieces) {
            piece.isLocked = true;
            piece.isPourJoin = true;
            static_cast<void>(store.Add(piece));
        }
    }
}

// Design test 8: a walled-in pin's connection to a pad far away is drawn when its join is in the store (the
// path starts on the join), and left without it. `chip` holds the pin as its pad 1; `far` one pad of its net.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the chip, then the far pad's part
bool IsDrawn(const Chip& chip, const Chip& far, const bool isJoining, const std::uint64_t layers)
{
    Fixture f({chip, far});
    f.AddPour(k_vbus, 0, MmBox(30, 30, 40, 40));
    RouteCopper store(f.board, f.facts, &f.walls);
    if (isJoining) {
        const std::vector<WalledInPad> walled =
            FindWalledInPads(f.board, f.facts, f.walls, f.pours, layers, store);
        PlaceJoins(store, PlanPourJoins(f.board, f.facts, f.walls, f.pours, walled, store));
    }
    const std::vector<Connection> connections = {{NetIndex{chip.nets[1]}, PadIndex{1}, PadIndex{3}}};
    const std::vector<std::uint8_t> isTried = {1};
    const std::vector<std::uint32_t> order = {0};
    const std::vector<std::vector<Point>> ways = {{}};
    const PassJob job{connections, isTried, order, ways, layers, k_viaCostNm, &f.walls};
    const ShapeWalls check(f.walls, f.facts);
    RoutePasses passes(f.board, f.facts, store, job, &check);
    passes.Run([] { return false; });
    return store.AreJoined(PadIndex{1}, PadIndex{3});
}

TEST(PourJoinsTest, APathStartsOnTheJoinOfAWalledInPin)
{
    const Chip gnd{"U1", 10.0, 10.0, 0.5, {k_s1, k_gnd, k_s2}};
    const Chip farGnd{"F", 25.0, 25.0, 1.0, {k_gnd}};
    EXPECT_FALSE(IsDrawn(gnd, farGnd, false, k_bothLayers)); // walled in: no path starts at the pin
    EXPECT_TRUE(IsDrawn(gnd, farGnd, true, k_bothLayers));   // the stub and its via
}

} // namespace
