// L1-V2 (the reviews of the placing stage and of its fix round): what is left of power or ground joins
// whose vias KiCad's fill did not join (kernel::TakeOutUnjoined), on a small hand-made board with no KiCad:
// with nothing else touching it, the whole join goes; a track of its net that ends on the stub keeps the stub
// up to that point and no further (on the first leg, on the second, where it crosses, or at its end: then
// the stub stays whole); a track from another layer that ends on the via keeps the via, and so does a track
// of the stub's layer that ends in the via where the stub can't hold it (the via then loose); two unjoined
// joins, one's stub on the other's via, leave no free end whichever is handled first; a via on the stub of a
// join whose via is kept is kept too, in either order; and a cut that takes away a holder is followed by
// another round. So no stub is left with a free end.

#include "perfboard/kernel/LoomPourCopper.hpp"

#include "perfboard/model/BoardBuilder.hpp"
#include "perfboard/solvers/RouteCopper.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <gtest/gtest.h>
#include <optional>
#include <utility>
#include <vector>

namespace {

using perfboard::core::Nm;
using namespace perfboard::model;
using namespace perfboard::solvers;
using perfboard::kernel::JoinState;
using perfboard::kernel::TakeOutUnjoined;
using perfboard::kernel::UnjoinedJoin;
using perfboard::kernel::ViaKeptBy;

constexpr std::size_t k_front = 0; // layer indices
constexpr std::size_t k_back = 1;

Point Mm(const double x, const double y)
{
    return {Nm(std::llround(x * 1e6)), Nm(std::llround(y * 1e6))};
}

// A 20 x 10 mm board with three 0.4 mm square pads of net GND on F.Cu: P at (2, 5), R at (2, 5.85) and Q at
// (2, 7). Two copper layers; 0.2 mm tracks, 0.6 mm vias. Join A from P: a stub east to (4, 5), then
// south-east to (4.5, 5.5), and a via there. Join B from Q (made by AddB): a stub to (3.5, 5.35) and a via
// there, whose copper overlaps A's first leg (0.35 mm from its centre line, less than 0.1 + 0.3).
struct Fixture
{
    Board board = Build();
    RoutingFacts facts = Facts(board);
    RouteCopper store{board, facts};
    std::vector<PieceId> own; // A's pieces
    PieceId via;              // A's via

    Fixture()
    {
        own.push_back(store.Add(Join(Track(k_front, Mm(2, 5), Mm(4, 5)))));
        own.push_back(store.Add(Join(Track(k_front, Mm(4, 5), Mm(4.5, 5.5)))));
        via = store.Add(Join(Via(Mm(4.5, 5.5))));
        own.push_back(via);
    }

    static Board Build()
    {
        BoardBuilder builder({"GND"});
        builder.SetOutlineBox(Box{Mm(0, 0), Mm(20, 10)});
        for (const auto& [name, y] : {std::pair("P", 5.0), std::pair("R", 5.85), std::pair("Q", 7.0)}) {
            PartInput part;
            part.id = name;
            part.refdes = name;
            part.pose = {Mm(2, y), 0.0, 1.0, 1.0};
            part.courtyard = {Mm(-0.5, -0.5), Mm(0.5, 0.5)};
            const PartIndex index = builder.AddPart(part);
            builder.AddPad({index, Mm(0, 0), NetIndex{0}, std::nullopt});
        }
        return builder.Build();
    }

    static RoutingFacts Facts(const Board& board)
    {
        RoutingFacts facts;
        facts.padLibCopper.assign(board.PadCount(), {Mm(-0.2, -0.2), Mm(0.2, 0.2)});
        facts.padCopperLayers.assign(board.PadCount(), 0b1); // F.Cu, KiCad's layer 0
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
        facts.netTrackLayers.assign(board.NetCount(), 0b101);
        facts.netCanHaveVias.assign(board.NetCount(), 1);
        return facts;
    }

    static SearchCopper Join(SearchCopper piece)
    {
        piece.isLocked = true;
        piece.isPourJoin = true;
        return piece;
    }

    static SearchCopper Track(const std::size_t layer, const Point a, const Point b)
    {
        SearchCopper track;
        track.net = NetIndex{0};
        track.layer = layer;
        track.a = a;
        track.b = b;
        track.widthNm = Nm(200'000);
        return track;
    }

    static SearchCopper Via(const Point at)
    {
        SearchCopper copper;
        copper.kind = CopperKind::k_Via;
        copper.net = NetIndex{0};
        copper.a = at;
        copper.b = at;
        copper.widthNm = Nm(600'000);
        copper.drillNm = Nm(300'000);
        return copper;
    }

    // Join B's pieces.
    std::vector<PieceId> AddB()
    {
        return {store.Add(Join(Track(k_front, Mm(2, 7), Mm(3.5, 5.35)))),
                store.Add(Join(Via(Mm(3.5, 5.35))))};
    }

    // A alone, unjoined.
    JoinState TakeOut()
    {
        std::vector<UnjoinedJoin> joins = {{own, k_front, JoinState::k_Placed}};
        TakeOutUnjoined(store, joins);
        own = joins[0].pieces;
        return joins[0].state;
    }

    // Where A's last leg ends now.
    [[nodiscard]] Point StubEnd() const { return store.GetPiece(own.back()).b; }

    // Whether `track` is in the store from `a` to `b`, as it was put in.
    [[nodiscard]] bool IsWhole(const PieceId track, const Point a, const Point b) const
    {
        return store.IsIn(track) && store.GetPiece(track).a == a && store.GetPiece(track).b == b;
    }

    // Whether any piece of `pieces` still in the store is loose (a free end, or a via on one layer only).
    [[nodiscard]] bool HasLoose(const std::vector<PieceId>& pieces) const
    {
        return std::ranges::any_of(pieces, [this](const PieceId piece) { return store.IsLoose(piece); });
    }
};

TEST(LoomPourCopperTest, WithNothingTouchingItTheWholeJoinGoes)
{
    Fixture f;
    const std::vector<PieceId> before = f.own;
    EXPECT_EQ(f.TakeOut(), JoinState::k_TakenOut);
    EXPECT_TRUE(f.own.empty());
    for (const PieceId piece : before) {
        EXPECT_FALSE(f.store.IsIn(piece));
    }
    EXPECT_EQ(f.store.GetViaCount(), 0);
}

TEST(LoomPourCopperTest, ATrackThatEndsOnTheFirstLegKeepsItUpToThere)
{
    Fixture f;
    const PieceId track = f.store.Add(Fixture::Track(k_front, Mm(3, 7), Mm(3, 5)));
    EXPECT_EQ(f.TakeOut(), JoinState::k_Trimmed);
    ASSERT_EQ(f.own.size(), 1U);
    EXPECT_EQ(f.store.GetPiece(f.own[0]).a, Mm(2, 5));
    EXPECT_EQ(f.StubEnd(), Mm(3, 5));
    EXPECT_FALSE(f.store.IsIn(f.via));
    EXPECT_TRUE(f.store.GetPiece(f.own[0]).isPourJoin);
    EXPECT_FALSE(f.HasLoose(f.own));
    EXPECT_TRUE(f.IsWhole(track, Mm(3, 7), Mm(3, 5)));
}

TEST(LoomPourCopperTest, ATrackThatEndsOnTheSecondLegKeepsBothLegsUpToThere)
{
    Fixture f;
    const PieceId track = f.store.Add(Fixture::Track(k_front, Mm(4.25, 7), Mm(4.25, 5.25)));
    EXPECT_EQ(f.TakeOut(), JoinState::k_Trimmed);
    ASSERT_EQ(f.own.size(), 2U);
    EXPECT_EQ(f.store.GetPiece(f.own[0]).b, Mm(4, 5));
    EXPECT_EQ(f.StubEnd(), Mm(4.25, 5.25));
    EXPECT_FALSE(f.HasLoose(f.own));
    EXPECT_TRUE(f.IsWhole(track, Mm(4.25, 7), Mm(4.25, 5.25)));
}

TEST(LoomPourCopperTest, ATrackThatCrossesTheStubKeepsItUpToTheCrossing)
{
    Fixture f;
    const PieceId track = f.store.Add(Fixture::Track(k_front, Mm(3.5, 3), Mm(3.5, 7)));
    EXPECT_EQ(f.TakeOut(), JoinState::k_Trimmed);
    ASSERT_EQ(f.own.size(), 1U);
    EXPECT_EQ(f.StubEnd(), Mm(3.5, 5));
    EXPECT_FALSE(f.HasLoose(f.own));
    EXPECT_TRUE(f.IsWhole(track, Mm(3.5, 3), Mm(3.5, 7)));
}

TEST(LoomPourCopperTest, ATrackThatPassesTheStubsEndCapKeepsTheWholeStub)
{
    // The track runs past the stub's end (its own ends far off, its line crossing the leg's line beyond the
    // stub's end): the leg's own end is the point it touches (the review's item 3: t = 1 is always tried).
    Fixture f;
    f.store.Add(Fixture::Track(k_front, Mm(4.65, 4.5), Mm(4.65, 8)));
    EXPECT_EQ(f.TakeOut(), JoinState::k_ViaOutStubKept);
    ASSERT_EQ(f.own.size(), 2U);
    EXPECT_EQ(f.StubEnd(), Mm(4.5, 5.5));
    EXPECT_FALSE(f.HasLoose(f.own));
}

TEST(LoomPourCopperTest, ATrackFromAnotherLayerOnTheViaKeepsTheWholeJoin)
{
    Fixture f;
    f.store.Add(Fixture::Track(k_back, Mm(4.5, 5.5), Mm(8, 5.5)));
    const std::vector<PieceId> before = f.own;
    EXPECT_EQ(f.TakeOut(), JoinState::k_ViaKeptUnjoined);
    EXPECT_EQ(f.own, before);
    EXPECT_TRUE(f.store.IsIn(f.via));
}

TEST(LoomPourCopperTest, ATrackOnTheStubsLayerEndingOnTheViasCentreDoesNotKeepTheVia)
{
    // The stub's end holds that track: the via goes, the stub stays whole.
    Fixture f;
    f.store.Add(Fixture::Track(k_front, Mm(4.5, 5.5), Mm(8, 5.5)));
    EXPECT_EQ(f.TakeOut(), JoinState::k_ViaOutStubKept);
    EXPECT_FALSE(f.store.IsIn(f.via));
    EXPECT_EQ(f.StubEnd(), Mm(4.5, 5.5));
}

TEST(LoomPourCopperTest, ATrackOnTheStubsLayerThatOnlyTheViaHoldsKeepsTheVia)
{
    // The review's item 2: its end is inside the via's copper but 0.29 mm from the stub's end, more than the
    // two half widths: without the via it would be loose.
    Fixture f;
    // The via then joins one layer only: KiCad's `via_dangling`, and the store's own loose via (B747).
    const PieceId track = f.store.Add(Fixture::Track(k_front, Mm(8, 5.35), Mm(4.75, 5.35)));
    std::vector<UnjoinedJoin> joins = {{f.own, k_front, JoinState::k_Placed}};
    TakeOutUnjoined(f.store, joins);
    EXPECT_EQ(joins[0].state, JoinState::k_ViaKeptUnjoined);
    EXPECT_EQ(joins[0].keptBy, ViaKeptBy::k_SameLayerEnd);
    EXPECT_TRUE(f.store.IsIn(f.via));
    EXPECT_TRUE(f.store.IsIn(track));
    EXPECT_TRUE(f.store.IsLoose(f.via));
}

// The review's must-fix 1: A's first leg runs through B's via; both unjoined. Whichever is handled first, no
// piece left of either is loose, and the answer is the same.
TEST(LoomPourCopperTest, TwoUnjoinedJoinsLeaveNoFreeEndInEitherOrder)
{
    for (const bool isAFirst : {true, false}) {
        Fixture f;
        const std::vector<PieceId> b = f.AddB();
        std::vector<UnjoinedJoin> joins = {{f.own, k_front, JoinState::k_Placed},
                                           {b, k_front, JoinState::k_Placed}};
        if (!isAFirst) {
            std::ranges::reverse(joins);
        }
        TakeOutUnjoined(f.store, joins);
        for (const UnjoinedJoin& join : joins) {
            EXPECT_EQ(join.state, JoinState::k_TakenOut) << "A first: " << isAFirst;
            EXPECT_FALSE(f.HasLoose(join.pieces));
        }
        EXPECT_TRUE(f.store.GetLive().empty()) << "A first: " << isAFirst;
    }
}

// The same with B's via kept by a track from another layer: A is cut back to B's via, in either order.
TEST(LoomPourCopperTest, AStubIsCutBackToAViaThatStaysInEitherOrder)
{
    for (const bool isAFirst : {true, false}) {
        Fixture f;
        const std::vector<PieceId> b = f.AddB();
        f.store.Add(Fixture::Track(k_back, Mm(3.5, 5.35), Mm(3.5, 9)));
        std::vector<UnjoinedJoin> joins = {{f.own, k_front, JoinState::k_Placed},
                                           {b, k_front, JoinState::k_Placed}};
        if (!isAFirst) {
            std::ranges::reverse(joins);
        }
        TakeOutUnjoined(f.store, joins);
        const UnjoinedJoin& a = isAFirst ? joins[0] : joins[1];
        const UnjoinedJoin& kept = isAFirst ? joins[1] : joins[0];
        EXPECT_EQ(kept.state, JoinState::k_ViaKeptUnjoined) << "A first: " << isAFirst;
        EXPECT_EQ(a.state, JoinState::k_Trimmed) << "A first: " << isAFirst;
        ASSERT_EQ(a.pieces.size(), 1U);
        EXPECT_EQ(f.store.GetPiece(a.pieces[0]).b, Mm(3.5, 5));
        EXPECT_FALSE(f.HasLoose(a.pieces));
        EXPECT_FALSE(f.HasLoose(kept.pieces));
    }
}

// The second review's item 2: C's via is kept by a track on B.Cu, so C's stub (from R east along y 5.85)
// stays; A's via sits on C's stub, where A's last leg can't reach it. A's via must stay too (else the path
// A's pad, A's via, C's stub, C's pad is lost), whichever join is handled first.
TEST(LoomPourCopperTest, AViaOnTheStubOfAKeptJoinIsKeptInEitherOrder)
{
    for (const bool isAFirst : {true, false}) {
        Fixture f;
        const std::vector<PieceId> c = {
            f.store.Add(Fixture::Join(Fixture::Track(k_front, Mm(2, 5.85), Mm(6, 5.85)))),
            f.store.Add(Fixture::Join(Fixture::Via(Mm(6, 5.85))))};
        f.store.Add(Fixture::Track(k_back, Mm(6, 5.85), Mm(6, 9)));
        std::vector<UnjoinedJoin> joins = {{f.own, k_front, JoinState::k_Placed},
                                           {c, k_front, JoinState::k_Placed}};
        if (!isAFirst) {
            std::ranges::reverse(joins);
        }
        TakeOutUnjoined(f.store, joins);
        const UnjoinedJoin& a = isAFirst ? joins[0] : joins[1];
        const UnjoinedJoin& kept = isAFirst ? joins[1] : joins[0];
        EXPECT_EQ(kept.keptBy, ViaKeptBy::k_OtherLayer) << "A first: " << isAFirst;
        EXPECT_EQ(a.state, JoinState::k_ViaKeptUnjoined) << "A first: " << isAFirst;
        EXPECT_EQ(a.keptBy, ViaKeptBy::k_SameLayerEnd) << "A first: " << isAFirst;
        EXPECT_TRUE(f.store.IsIn(f.via)) << "A first: " << isAFirst;
    }
}

// The second review's item 4 (a): a case that needs a second round of cuts. D's stub (from R straight down
// past Q) crosses E's stub just where E starts, at Q's centre. Round 1: D is cut back to the crossing, and E,
// whose only touch is at its own start, goes whole. Round 2: nothing holds D any more, so it goes too. (Pads
// hold nothing in the take-out, BACKLOG B746: with Q counted, D would stay up to it.)
TEST(LoomPourCopperTest, ACutThatTakesAwayAHolderIsFollowedByAnotherRound)
{
    Fixture f;
    const std::vector<PieceId> d = {
        f.store.Add(Fixture::Join(Fixture::Track(k_front, Mm(2, 5.85), Mm(2, 7.8)))),
        f.store.Add(Fixture::Join(Fixture::Via(Mm(2, 7.8))))};
    const std::vector<PieceId> e = {f.store.Add(Fixture::Join(Fixture::Track(k_front, Mm(2, 7), Mm(4, 7)))),
                                    f.store.Add(Fixture::Join(Fixture::Via(Mm(4, 7))))};
    std::vector<UnjoinedJoin> joins = {{d, k_front, JoinState::k_Placed}, {e, k_front, JoinState::k_Placed}};
    TakeOutUnjoined(f.store, joins);
    EXPECT_EQ(joins[1].state, JoinState::k_TakenOut);
    EXPECT_EQ(joins[0].state, JoinState::k_TakenOut);
    EXPECT_TRUE(joins[0].pieces.empty());
}

} // namespace
