// M7b-T8: a found path as the copper Loom writes for it, and what that copper would run into in the store
// (solvers::PathCopper, solvers::FindCopperInWay; the M7b plan's "The rule for T6 to T10", points 1 and 3),
// on a small hand-made board.

#include "perfboard/solvers/RoutePieces.hpp"

#include "HandBoards.hpp"
#include "perfboard/model/BoardBuilder.hpp"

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

constexpr std::size_t k_front = 0;
constexpr std::size_t k_back = 1;
constexpr Connection k_aToB{NetIndex{0}, PadIndex{0}, PadIndex{1}};

// A 20 x 10 mm board: net 0's pads A (2, 5) and B (18, 5), net 1's pads D (2, 2) and E (18, 2), each a
// 0.4 mm square on F.Cu. Two layers; 0.2 mm tracks with 0.2 mm clearance; 0.6 mm vias with a 0.3 mm hole;
// 0.25 mm from copper to a hole and between two holes.
struct Fixture
{
    Board board = Build();
    RoutingFacts facts = Facts(board);

    static Board Build()
    {
        BoardBuilder builder({"N0", "N1"});
        builder.SetOutlineBox(MmBox(0, 0, 20, 10));
        const std::vector<std::tuple<std::string, double, double, std::uint32_t>> pads = {
            {"A", 2.0, 5.0, 0}, {"B", 18.0, 5.0, 0}, {"D", 2.0, 2.0, 1}, {"E", 18.0, 2.0, 1}};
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

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): a net, a layer, then the two ends
SearchCopper Track(const std::uint32_t net, const std::size_t layer, const Point a, const Point b)
{
    SearchCopper track;
    track.kind = CopperKind::k_Track;
    track.net = NetIndex{net};
    track.layer = layer;
    track.a = a;
    track.b = b;
    track.widthNm = Nm(200'000);
    return track;
}

SearchCopper Via(const std::uint32_t net, const Point at)
{
    SearchCopper via;
    via.kind = CopperKind::k_Via;
    via.net = NetIndex{net};
    via.a = at;
    via.b = at;
    via.widthNm = Nm(600'000);
    via.drillNm = Nm(300'000);
    return via;
}

TEST(RoutePiecesTest, APathIsWrittenAsSearchedWithAShortLegToEachPadsCentrePoint)
{
    const Fixture fixture;
    FoundPath path;
    // The cells' centres are 12.5 µm off the pads' centre points; the path turns once at (10, 7).
    path.corners = {{Mm(2.0125, 5.0125), k_front}, {Mm(10, 7), k_front}, {Mm(17.9875, 5.0125), k_front}};
    path.isFromCentre = true;
    path.isToCentre = true;

    const std::vector<SearchCopper> pieces = PathCopper(path, k_aToB, fixture.board, fixture.facts);

    ASSERT_EQ(pieces.size(), 4U);
    EXPECT_EQ(pieces[0].a, Mm(2, 5)); // the leg: the pad's centre point to the path's first corner
    EXPECT_EQ(pieces[0].b, Mm(2.0125, 5.0125));
    EXPECT_EQ(pieces[1].a, Mm(2.0125, 5.0125)); // the path itself, corner for corner
    EXPECT_EQ(pieces[1].b, Mm(10, 7));
    EXPECT_EQ(pieces[2].b, Mm(17.9875, 5.0125));
    EXPECT_EQ(pieces[3].a, Mm(17.9875, 5.0125)); // the leg to the last pad's centre point
    EXPECT_EQ(pieces[3].b, Mm(18, 5));
    EXPECT_EQ(pieces[0].widthNm, Nm(200'000));
    EXPECT_EQ(pieces[0].net, NetIndex{0});
}

TEST(RoutePiecesTest, ALayerChangeIsAViaAndAPathFromElsewhereInItsPadGetsALongerLeg)
{
    const Fixture fixture;
    FoundPath path;
    // It starts at a corner of pad A's copper, goes to (10, 5.1), changes to B.Cu there, and ends in the
    // cell of B's centre point.
    path.corners = {{Mm(2.1, 5.1), k_front}, {Mm(10, 5.1), k_back}, {Mm(17.9875, 5.0125), k_back}};
    path.isFromCentre = false;
    path.isToCentre = true;
    path.vias = 1;

    const std::vector<SearchCopper> pieces = PathCopper(path, k_aToB, fixture.board, fixture.facts);

    // The long leg from A's centre point is two pieces: straight along the axis it mostly runs on (here both
    // offsets are 0.1 mm: across), level with the centre point, then the sideways step to the first corner.
    ASSERT_EQ(pieces.size(), 6U);
    EXPECT_EQ(pieces[0].a, Mm(2, 5));
    EXPECT_EQ(pieces[0].b, Mm(2.1, 5));
    EXPECT_EQ(pieces[1].a, Mm(2.1, 5));
    EXPECT_EQ(pieces[1].b, Mm(2.1, 5.1));
    EXPECT_EQ(pieces[2].layer, k_front);
    EXPECT_EQ(pieces[3].kind, CopperKind::k_Via);
    EXPECT_EQ(pieces[3].a, Mm(10, 5.1));
    EXPECT_EQ(pieces[3].widthNm, Nm(600'000));
    EXPECT_EQ(pieces[3].drillNm, Nm(300'000));
    EXPECT_EQ(pieces[4].kind, CopperKind::k_Track);
    EXPECT_EQ(pieces[4].layer, k_back);
    EXPECT_EQ(pieces[4].b, Mm(17.9875, 5.0125));
    EXPECT_EQ(pieces[5].layer, k_back); // the last leg is on the layer the path ends on: one short piece
    EXPECT_EQ(pieces[5].a, Mm(17.9875, 5.0125));
    EXPECT_EQ(pieces[5].b, Mm(18, 5));
}

// A long leg that runs mostly up or down bends level with the pad's centre point on the other axis, and one
// that ends level with the centre point already is a single straight piece.
TEST(RoutePiecesTest, ALongLegRunsExactlyAlongItsAxisThroughThePadsCentrePoint)
{
    const Fixture fixture;
    FoundPath path;
    path.corners = {{Mm(2.0125, 5.15), k_front}, {Mm(17.85, 5.15), k_front}, {Mm(17.85, 5.0125), k_front}};
    path.isFromCentre = false;
    path.isToCentre = false;

    const std::vector<SearchCopper> pieces = PathCopper(path, k_aToB, fixture.board, fixture.facts);

    ASSERT_EQ(pieces.size(), 6U);
    EXPECT_EQ(pieces[0].a, Mm(2, 5)); // up along x = 2 exactly, then the 12.5 µm step across
    EXPECT_EQ(pieces[0].b, Mm(2, 5.15));
    EXPECT_EQ(pieces[1].b, Mm(2.0125, 5.15));
    // At the last pad the order is the path's corner, the bend, the centre point: the 12.5 µm step down to
    // B's level first, then along y = 5 exactly.
    EXPECT_EQ(pieces[4].a, Mm(17.85, 5.0125));
    EXPECT_EQ(pieces[4].b, Mm(17.85, 5));
    EXPECT_EQ(pieces[5].a, Mm(17.85, 5));
    EXPECT_EQ(pieces[5].b, Mm(18, 5));
}

// A corner level with the pad's centre point already gives one straight leg, long or not.
TEST(RoutePiecesTest, ALegLevelWithThePadsCentrePointIsOnePiece)
{
    const Fixture fixture;
    FoundPath path;
    path.corners = {{Mm(2.15, 5), k_front}, {Mm(17.85, 5), k_front}};
    path.isFromCentre = false;
    path.isToCentre = false;

    const std::vector<SearchCopper> pieces = PathCopper(path, k_aToB, fixture.board, fixture.facts);

    ASSERT_EQ(pieces.size(), 3U);
    EXPECT_EQ(pieces[0].b, Mm(2.15, 5));
    EXPECT_EQ(pieces[2].a, Mm(17.85, 5));
    EXPECT_EQ(pieces[2].b, Mm(18, 5));
}

TEST(RoutePiecesTest, AnotherNetsTrackIsInTheWayExactlyWhenItIsCloserThanTheClearance)
{
    const Fixture fixture;
    RouteCopper store(fixture.board, fixture.facts);
    // Net 1's track along y = 5.4: its centre line is 0.4 mm from a net 0 track along y = 5, so the copper
    // is 0.2 mm apart: exactly the clearance, which is allowed.
    const PieceId far = store.Add(Track(1, k_front, Mm(4, 5.4), Mm(16, 5.4)));
    const std::vector<SearchCopper> fresh = {Track(0, k_front, Mm(2, 5), Mm(18, 5))};
    EXPECT_TRUE(FindCopperInWay(fresh, store, fixture.facts).others.empty());

    const PieceId near = store.Add(Track(1, k_front, Mm(4, 4.600001), Mm(16, 4.600001))); // 1 nm too near
    const PieceId otherLayer = store.Add(Track(1, k_back, Mm(4, 5), Mm(16, 5)));          // right under it

    const CopperInWay inWay = FindCopperInWay(fresh, store, fixture.facts);

    EXPECT_EQ(inWay.others, std::vector{near});
    EXPECT_FALSE(inWay.hasOwnViaClash);
    EXPECT_TRUE(store.IsIn(far) && store.IsIn(otherLayer));
}

TEST(RoutePiecesTest, ATrackThatCrossesAnotherNetsIsInItsWayAndTheNetsOwnNeverIs)
{
    const Fixture fixture;
    RouteCopper store(fixture.board, fixture.facts);
    const PieceId crossing = store.Add(Track(1, k_front, Mm(10, 2), Mm(10, 8)));
    store.Add(Track(0, k_front, Mm(12, 2), Mm(12, 8))); // net 0's own: free

    const CopperInWay inWay =
        FindCopperInWay(std::vector{Track(0, k_front, Mm(2, 5), Mm(18, 5))}, store, fixture.facts);

    EXPECT_EQ(inWay.others, std::vector{crossing});
}

TEST(RoutePiecesTest, AViasHoleKeepsTheHoleClearanceAndTwoHolesTheirDistance)
{
    const Fixture fixture;
    RouteCopper store(fixture.board, fixture.facts);
    // A net 1 track on B.Cu along y = 5.6. A new net 0 via at (10, 5): its ring ends at y = 5.3, the track's
    // copper starts at 5.5: 0.2 mm, the clearance: allowed. Its hole ends at 5.15: 0.35 mm from the copper,
    // more than the 0.25 mm hole clearance: allowed.
    store.Add(Track(1, k_back, Mm(4, 5.6), Mm(16, 5.6)));
    EXPECT_TRUE(FindCopperInWay(std::vector{Via(0, Mm(10, 5))}, store, fixture.facts).others.empty());

    // Another net's via 0.75 mm away: the rings are 0.15 mm apart, under the clearance.
    const PieceId otherVia = store.Add(Via(1, Mm(10.75, 5)));
    EXPECT_EQ(FindCopperInWay(std::vector{Via(0, Mm(10, 5))}, store, fixture.facts).others,
              std::vector{otherVia});

    // The net's own via 0.5 mm away: its copper is free, but the holes are 0.2 mm apart, under 0.25 mm.
    store.Add(Via(0, Mm(10, 5.5)));
    const CopperInWay inWay = FindCopperInWay(std::vector{Via(0, Mm(10, 5))}, store, fixture.facts);
    EXPECT_TRUE(inWay.hasOwnViaClash);
    EXPECT_EQ(inWay.others, std::vector{otherVia});
}

} // namespace
