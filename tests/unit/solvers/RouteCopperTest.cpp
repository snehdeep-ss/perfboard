// M7b-T6: Loom's own copper store (solvers::RouteCopper; the M7b plan's "The rule for T6 to T10", point 1),
// on a small hand-made board: joined or not after each kind of add and take-out, as KiCad means joined
// (shapes that overlap on a shared layer); a track that ends on another track's middle; what a take-out
// leaves loose goes too; fixed pieces never go; put back gives the same pieces under the same numbers; the
// chain between two pads; pieces found by place; the same answers twice; and the search reads the store's
// list as it reads a plain one.

// (Longer than 400 lines: one small board and many short cases, which read best together.)

#include "perfboard/solvers/RouteCopper.hpp"

#include "AllocationCounter.hpp"
#include "HandBoards.hpp"
#include "perfboard/model/BoardBuilder.hpp"
#include "perfboard/solvers/PathSearch.hpp"

#include <cstdint>
#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using perfboard::core::Nm;
using namespace perfboard::model;
using namespace perfboard::solvers;
using perfboard::solvers::test::Mm;
using perfboard::solvers::test::MmBox;

constexpr std::size_t k_front = 0; // layer indices
constexpr std::size_t k_back = 1;
constexpr PadIndex k_a{0}; // net 0, (2, 5)
constexpr PadIndex k_b{1}; // net 0, (18, 5)
constexpr PadIndex k_c{2}; // net 0, (10, 8)
constexpr PadIndex k_d{3}; // net 1, (2, 2)
constexpr PadIndex k_e{4}; // net 1, (18, 2)

// A 20 x 10 mm board with five pads, each a 0.4 mm square on F.Cu only: A, B and C on net 0, D and E on
// net 1. Two copper layers; 0.2 mm tracks, 0.6 mm vias.
struct Fixture
{
    Board board = Build();
    RoutingFacts facts = Facts(board);

    static Board Build()
    {
        BoardBuilder builder({"N0", "N1"});
        builder.SetOutlineBox(MmBox(0, 0, 20, 10));
        const std::vector<std::tuple<std::string, double, double, std::uint32_t>> pads = {
            {"A", 2.0, 5.0, 0},
            {"B", 18.0, 5.0, 0},
            {"C", 10.0, 8.0, 0},
            {"D", 2.0, 2.0, 1},
            {"E", 18.0, 2.0, 1}};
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
};

// A 0.2 mm track of `net` on `layer` between two places in mm.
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

// A 0.6 mm through via of `net` at a place in mm.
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

TEST(RouteCopperTest, ATrackFromPadToPadJoinsThemAndTakingItOutUnjoinsThem)
{
    const Fixture fixture;
    RouteCopper copper(fixture.board, fixture.facts);
    EXPECT_FALSE(copper.AreJoined(k_a, k_b));

    const PieceId track = copper.Add(Track(0, k_front, Mm(2, 5), Mm(18, 5)), 7);

    EXPECT_TRUE(copper.AreJoined(k_a, k_b));
    EXPECT_TRUE(copper.AreJoined(k_b, k_a));
    EXPECT_FALSE(copper.AreJoined(k_a, k_c));
    EXPECT_EQ(copper.GetConnection(track), 7U);
    copper.Remove(track);
    EXPECT_FALSE(copper.AreJoined(k_a, k_b));
    EXPECT_FALSE(copper.IsIn(track));
}

TEST(RouteCopperTest, TracksThatMeetEndToEndJoinAndAGapDoesNot)
{
    const Fixture fixture;
    RouteCopper copper(fixture.board, fixture.facts);
    copper.Add(Track(0, k_front, Mm(2, 5), Mm(10, 5)));
    copper.Add(Track(0, k_front, Mm(10.3, 5), Mm(18, 5))); // 0.3 mm from the first one's end: 0.1 mm of air
    EXPECT_FALSE(copper.AreJoined(k_a, k_b));

    copper.Add(Track(0, k_front, Mm(10, 5), Mm(10.3, 5)));

    EXPECT_TRUE(copper.AreJoined(k_a, k_b));
}

TEST(RouteCopperTest, CopperThatOnlyTouchesAtItsEdgeIsNotJoined)
{
    const Fixture fixture;
    RouteCopper copper(fixture.board, fixture.facts);
    copper.Add(Track(0, k_front, Mm(2, 5), Mm(10, 5)));
    copper.Add(Track(0, k_front, Mm(10.2, 5), Mm(18, 5))); // the two round ends touch at one point
    EXPECT_FALSE(copper.AreJoined(k_a, k_b));
}

TEST(RouteCopperTest, ATrackOnTheOtherLayerJoinsOnlyThroughVias)
{
    const Fixture fixture;
    RouteCopper copper(fixture.board, fixture.facts);
    copper.Add(Track(0, k_back, Mm(2, 5), Mm(18, 5)));
    EXPECT_FALSE(copper.AreJoined(k_a, k_b)); // the pads have copper on F.Cu only

    copper.Add(Via(0, Mm(2, 5)));
    EXPECT_FALSE(copper.AreJoined(k_a, k_b));
    copper.Add(Via(0, Mm(18, 5)));

    EXPECT_TRUE(copper.AreJoined(k_a, k_b));
    EXPECT_EQ(copper.GetViaCount(), 2);
}

TEST(RouteCopperTest, ATrackThatEndsOnAnothersMiddleIsJoinedToIt)
{
    const Fixture fixture;
    RouteCopper copper(fixture.board, fixture.facts);
    copper.Add(Track(0, k_front, Mm(2, 5), Mm(18, 5)));

    copper.Add(Track(0, k_front, Mm(10, 8), Mm(10, 5))); // from C up to the trunk's middle

    EXPECT_TRUE(copper.AreJoined(k_c, k_a));
    EXPECT_TRUE(copper.AreJoined(k_c, k_b));
}

TEST(RouteCopperTest, TwoTracksOfANetThatCrossAreJoinedAndAnotherNetsNever)
{
    const Fixture fixture;
    RouteCopper copper(fixture.board, fixture.facts);
    copper.Add(Track(0, k_front, Mm(2, 5), Mm(12, 5)));
    copper.Add(Track(0, k_front, Mm(10, 8), Mm(10, 3))); // crosses the first at (10, 5), past both ends
    EXPECT_TRUE(copper.AreJoined(k_a, k_c));

    copper.Add(Track(1, k_front, Mm(2, 2), Mm(2, 5))); // net 1, from D onto pad A's place
    copper.Add(Track(1, k_front, Mm(18, 2), Mm(12, 5)));

    EXPECT_FALSE(copper.AreJoined(k_d, k_e)); // only through net 0's copper, which doesn't count
}

TEST(RouteCopperTest, APadOnTheWayCarriesTheJoinOn)
{
    const Fixture fixture;
    RouteCopper copper(fixture.board, fixture.facts);
    copper.Add(Track(0, k_front, Mm(2, 5), Mm(10, 8.15)));  // into C's copper, off its centre
    copper.Add(Track(0, k_front, Mm(10, 7.85), Mm(18, 5))); // out of C's copper, not touching the first
    EXPECT_TRUE(copper.AreJoined(k_a, k_b));
}

TEST(RouteCopperTest, ATakeOutAlsoTakesWhatItLeavesLoose)
{
    const Fixture fixture;
    RouteCopper copper(fixture.board, fixture.facts);
    const PieceId first = copper.Add(Track(0, k_front, Mm(2, 5), Mm(6, 5)));
    const PieceId middle = copper.Add(Track(0, k_front, Mm(6, 5), Mm(14, 5)));
    const PieceId last = copper.Add(Track(0, k_front, Mm(14, 5), Mm(18, 5)));
    const PieceId other = copper.Add(Track(1, k_front, Mm(2, 2), Mm(18, 2)));

    const TakenOutCopper out = copper.TakeOut(std::vector{middle});

    EXPECT_EQ(out.pieces, (std::vector{first, middle, last})); // each end piece was left with a loose end
    EXPECT_EQ(out.nets, std::vector<std::uint32_t>{0});
    EXPECT_TRUE(copper.IsIn(other));
    EXPECT_TRUE(copper.AreJoined(k_d, k_e));
    EXPECT_TRUE(copper.GetLive().size() == 1);
}

TEST(RouteCopperTest, TakingTheTrunkOutTakesItsBranchAndABranchAloneLeavesTheTrunk)
{
    const Fixture fixture;
    RouteCopper copper(fixture.board, fixture.facts);
    const PieceId trunk = copper.Add(Track(0, k_front, Mm(2, 5), Mm(18, 5)));
    const PieceId branch = copper.Add(Track(0, k_front, Mm(10, 8), Mm(10, 5)));

    const CopperMark mark = copper.Save();
    EXPECT_EQ(copper.TakeOut(std::vector{branch}).pieces, std::vector{branch});
    EXPECT_TRUE(copper.AreJoined(k_a, k_b));
    copper.PutBack(mark);

    EXPECT_EQ(copper.TakeOut(std::vector{trunk}).pieces, (std::vector{trunk, branch}));
    EXPECT_FALSE(copper.AreJoined(k_c, k_a));
}

TEST(RouteCopperTest, AViaThatJoinsOneLayerOnlyIsLoose)
{
    const Fixture fixture;
    RouteCopper copper(fixture.board, fixture.facts);
    const PieceId front = copper.Add(Track(0, k_front, Mm(2, 5), Mm(10, 5)));
    const PieceId via = copper.Add(Via(0, Mm(10, 5)));
    const PieceId back = copper.Add(Track(0, k_back, Mm(10, 5), Mm(18, 5)));
    const PieceId viaAtB = copper.Add(Via(0, Mm(18, 5)));
    ASSERT_TRUE(copper.AreJoined(k_a, k_b));

    const TakenOutCopper out = copper.TakeOut(std::vector{back});

    // The via at (10, 5) is left with the front track only, the via at B with the pad only (one layer each);
    // then the front track's end at (10, 5) is in nothing.
    EXPECT_EQ(out.pieces, (std::vector{front, via, back, viaAtB}));
    EXPECT_TRUE(copper.GetLive().empty());
}

TEST(RouteCopperTest, FixedPiecesNeverGo)
{
    const Fixture fixture;
    RouteCopper copper(fixture.board, fixture.facts);
    SearchCopper own = Track(0, k_front, Mm(2, 5), Mm(10, 5));
    own.isLocked = true; // the board's own: its far end is loose, and it stays
    const PieceId fixed = copper.Add(own);
    const PieceId drawn = copper.Add(Track(0, k_front, Mm(10, 5), Mm(18, 5)));

    const TakenOutCopper out = copper.TakeOut(std::vector{fixed, drawn});

    EXPECT_EQ(out.pieces, std::vector{drawn});
    EXPECT_TRUE(copper.IsIn(fixed));
}

TEST(RouteCopperTest, PutBackGivesTheSamePiecesUnderTheSameNumbers)
{
    const Fixture fixture;
    RouteCopper copper(fixture.board, fixture.facts);
    const PieceId first = copper.Add(Track(0, k_front, Mm(2, 5), Mm(10, 5)), 1);
    const PieceId second = copper.Add(Track(0, k_front, Mm(10, 5), Mm(18, 5)), 1);
    const std::vector<SearchCopper> liveBefore(copper.GetLive().begin(), copper.GetLive().end());
    const std::vector<PieceId> idsBefore(copper.GetLiveIds().begin(), copper.GetLiveIds().end());
    const CopperMark mark = copper.Save();

    (void)copper.TakeOut(std::vector{first}); // takes both
    const PieceId tried = copper.Add(Track(0, k_back, Mm(2, 5), Mm(18, 5)), 2);
    copper.Add(Via(0, Mm(2, 5)), 2);
    EXPECT_EQ(tried.value, 2U);
    EXPECT_FALSE(copper.AreJoined(k_a, k_b));
    copper.PutBack(mark);

    EXPECT_TRUE(std::ranges::equal(
        copper.GetLive(), liveBefore, [](const SearchCopper& one, const SearchCopper& two) {
            return one.kind == two.kind && one.net == two.net && one.layer == two.layer && one.a == two.a &&
                   one.b == two.b && one.widthNm == two.widthNm;
        }));
    EXPECT_TRUE(std::ranges::equal(copper.GetLiveIds(), idsBefore));
    EXPECT_TRUE(copper.AreJoined(k_a, k_b));
    EXPECT_FALSE(copper.IsIn(tried));
    EXPECT_EQ(copper.GetViaCount(), 0);
    EXPECT_EQ(copper.Add(Via(0, Mm(10, 5))).value, 2U); // the next piece gets the number the undone one had
    EXPECT_TRUE(copper.IsIn(second));
}

TEST(RouteCopperTest, TheChainBetweenTwoPadsIsTheShortestWithItsViasAndLength)
{
    const Fixture fixture;
    RouteCopper copper(fixture.board, fixture.facts);
    // The long way: three tracks round by y = 9. The short way, made later: one straight track.
    const PieceId up = copper.Add(Track(0, k_front, Mm(2, 5), Mm(2, 9)));
    const PieceId along = copper.Add(Track(0, k_front, Mm(2, 9), Mm(18, 9)));
    const PieceId down = copper.Add(Track(0, k_front, Mm(18, 9), Mm(18, 5)));
    const std::optional<CopperChain> roundFound = copper.FindChain(k_a, k_b);
    ASSERT_TRUE(roundFound.has_value());
    const CopperChain round = roundFound.value_or(CopperChain{});
    EXPECT_EQ(round.pieces, (std::vector{up, along, down}));
    EXPECT_EQ(round.vias, 0);
    EXPECT_EQ(round.lengthNm, 24'000'000);

    const PieceId direct = copper.Add(Track(0, k_front, Mm(2, 5), Mm(18, 5)));
    const std::optional<CopperChain> directFound = copper.FindChain(k_a, k_b);

    ASSERT_TRUE(directFound.has_value());
    const CopperChain chain = directFound.value_or(CopperChain{});
    EXPECT_EQ(chain.pieces, std::vector{direct});
    EXPECT_EQ(chain.lengthNm, 16'000'000);
    EXPECT_FALSE(copper.FindChain(k_a, k_c).has_value());
}

TEST(RouteCopperTest, PiecesAreFoundByPlace)
{
    const Fixture fixture;
    RouteCopper copper(fixture.board, fixture.facts);
    const PieceId low = copper.Add(Track(1, k_front, Mm(2, 2), Mm(18, 2)));
    const PieceId high = copper.Add(Track(0, k_back, Mm(2, 5), Mm(18, 5)));
    const PieceId via = copper.Add(Via(0, Mm(10, 8)));

    EXPECT_EQ(copper.FindNear(MmBox(9, 4.5, 11, 5.5)), std::vector{high});
    EXPECT_EQ(copper.FindNear(MmBox(9, 1, 11, 9)), (std::vector{low, high, via}));
    EXPECT_TRUE(copper.FindNear(MmBox(9, 3, 11, 4)).empty());
    copper.Remove(high);
    EXPECT_EQ(copper.FindNear(MmBox(0, 0, 20, 10)), (std::vector{low, via}));
}

TEST(RouteCopperTest, TheSearchReadsTheStoreAsItReadsAPlainList)
{
    const Fixture fixture;
    RouteCopper copper(fixture.board, fixture.facts);
    // Net 1's track from D to E, and a wall of it down from y = 0 to 6 mm at x = 10: net 0's way from A to B
    // must go under it or through it.
    copper.Add(Track(1, k_front, Mm(2, 2), Mm(18, 2)));
    copper.Add(Track(1, k_front, Mm(10, 0.2), Mm(10, 6)));
    const std::vector<SearchCopper> plain(copper.GetLive().begin(), copper.GetLive().end());
    const std::vector<std::int64_t> prices(plain.size(), k_wallPrice);
    const PathQuery query{k_a, k_b, NetIndex{0}, 0b11, {}, Nm(4'000'000), prices};
    PathSearch onStore(fixture.board, fixture.facts);
    PathSearch onPlain(fixture.board, fixture.facts);

    const std::optional<FoundPath> fromStore = onStore.Find(query, copper.GetLive());
    const std::optional<FoundPath> fromPlain = onPlain.Find(query, plain);

    ASSERT_TRUE(fromStore.has_value());
    ASSERT_TRUE(fromPlain.has_value());
    const FoundPath store = fromStore.value_or(FoundPath{});
    const FoundPath list = fromPlain.value_or(FoundPath{});
    EXPECT_EQ(store.corners, list.corners);
    EXPECT_EQ(store.costNm, list.costNm);
}

TEST(RouteCopperTest, ALegInsideItsPadGoesWithThePathItBelongedTo)
{
    const Fixture fixture;
    RouteCopper copper(fixture.board, fixture.facts);
    // A path as Loom writes one: a short leg from each pad's centre point to the search's first and last
    // corner, a cell away, and the track between them.
    const PieceId legAtA = copper.Add(Track(0, k_front, Mm(2, 5), Mm(2.0125, 5.0125)));
    const PieceId between = copper.Add(Track(0, k_front, Mm(2.0125, 5.0125), Mm(17.9875, 5.0125)));
    const PieceId legAtB = copper.Add(Track(0, k_front, Mm(17.9875, 5.0125), Mm(18, 5)));
    ASSERT_TRUE(copper.AreJoined(k_a, k_b));

    const TakenOutCopper out = copper.TakeOut(std::vector{between});

    // Each leg lies wholly in its pad: the pad holds one of its ends only, so it is loose (KiCad's rule).
    EXPECT_EQ(out.pieces, (std::vector{legAtA, between, legAtB}));
    EXPECT_TRUE(copper.GetLive().empty());
}

TEST(RouteCopperTest, TwoTracksOnTheSameLineAreJudgedAsKiCadJudgesThem)
{
    const Fixture fixture;
    RouteCopper copper(fixture.board, fixture.facts);
    // Two connections of a net wrote the same stub, from a free end at (6, 5) to pad A. Each reaches both of
    // the other's ends, and is just as near to both: KiCad then counts it for the track's end, never for its
    // start. So the free start is held by nothing and both are loose (M7b-T8 found such stubs left behind,
    // and KiCad's DRC calling them dangling).
    const PieceId first = copper.Add(Track(0, k_front, Mm(6, 5), Mm(2, 5)));
    const PieceId twin = copper.Add(Track(0, k_front, Mm(6, 5), Mm(2, 5)));
    const PieceId stub = copper.Add(Track(0, k_front, Mm(10, 8), Mm(10, 7)));
    EXPECT_TRUE(copper.IsLoose(first));
    EXPECT_TRUE(copper.IsLoose(twin));

    const TakenOutCopper out = copper.TakeOut(std::vector{stub});

    EXPECT_EQ(out.pieces, (std::vector{first, twin, stub}));

    // The same two the other way round, their free end at their end: KiCad counts each as holding the
    // other's end, and so do we. (Loom's writer never writes a piece that is there already, so it makes no
    // such pair.)
    const PieceId back = copper.Add(Track(0, k_front, Mm(2, 5), Mm(6, 5)));
    const PieceId backTwin = copper.Add(Track(0, k_front, Mm(2, 5), Mm(6, 5)));
    EXPECT_FALSE(copper.IsLoose(back));
    EXPECT_FALSE(copper.IsLoose(backTwin));
}

TEST(RouteCopperTest, AnEndWhoseRoundCapOverlapsOtherCopperIsHeld)
{
    const Fixture fixture;
    RouteCopper copper(fixture.board, fixture.facts);
    // Two tracks whose ends are 0.15 mm apart: their round caps overlap, so they are joined, and neither
    // end is loose though neither end point lies in the other's copper.
    const PieceId left = copper.Add(Track(0, k_front, Mm(2, 5), Mm(10, 5)));
    const PieceId right = copper.Add(Track(0, k_front, Mm(10.15, 5), Mm(18, 5)));
    const PieceId stub = copper.Add(Track(0, k_front, Mm(10, 8), Mm(10, 7))); // from C, ending in nothing
    ASSERT_TRUE(copper.AreJoined(k_a, k_b));

    const TakenOutCopper out = copper.TakeOut(std::vector{stub});

    EXPECT_EQ(out.pieces, std::vector{stub});
    EXPECT_TRUE(copper.IsIn(left));
    EXPECT_TRUE(copper.IsIn(right));
    EXPECT_TRUE(copper.AreJoined(k_a, k_b));
}

TEST(RouteCopperTest, ATakeOutPassesOverWhatIsOutAndTakesCopperThatWasLooseBefore)
{
    const Fixture fixture;
    RouteCopper copper(fixture.board, fixture.facts);
    const PieceId path = copper.Add(Track(0, k_front, Mm(2, 5), Mm(18, 5)));
    const PieceId looseBefore = copper.Add(Track(0, k_front, Mm(10, 8), Mm(10, 7))); // ends in nothing
    const PieceId otherNet = copper.Add(Track(1, k_front, Mm(2, 2), Mm(10, 2)));     // loose too, net 1

    const TakenOutCopper out = copper.TakeOut(std::vector{path, path}); // named twice

    EXPECT_EQ(out.pieces, (std::vector{path, looseBefore}));
    EXPECT_TRUE(copper.IsIn(otherNet)); // only the nets a take-out touches are looked at
    EXPECT_TRUE(copper.TakeOut(std::vector{path}).pieces.empty()); // already out
}

TEST(RouteCopperTest, AFixedViaStaysAndFixedCopperHoldsANeighboursEnd)
{
    const Fixture fixture;
    RouteCopper copper(fixture.board, fixture.facts);
    SearchCopper ownVia = Via(0, Mm(10, 5));
    ownVia.isLocked = true; // the board's own, with nothing on it: loose, and it stays
    const PieceId fixedVia = copper.Add(ownVia);
    const PieceId toVia = copper.Add(Track(0, k_front, Mm(2, 5), Mm(10, 5)));
    const PieceId stub = copper.Add(Track(0, k_front, Mm(10, 8), Mm(10, 7)));

    const TakenOutCopper out = copper.TakeOut(std::vector{stub});

    EXPECT_EQ(out.pieces, std::vector{stub}); // the track's far end is held by the fixed via
    EXPECT_TRUE(copper.IsIn(toVia));
    EXPECT_TRUE(copper.TakeOut(std::vector{fixedVia}).pieces.empty());
    EXPECT_TRUE(copper.IsIn(fixedVia));
}

TEST(RouteCopperTest, MarksNestAndAPieceCanGoComeBackAndGoAgain)
{
    const Fixture fixture;
    RouteCopper copper(fixture.board, fixture.facts);
    const PieceId trunk = copper.Add(Track(0, k_front, Mm(2, 5), Mm(18, 5)));
    const CopperMark outer = copper.Save();
    const PieceId branch = copper.Add(Track(0, k_front, Mm(10, 8), Mm(10, 5)));
    const CopperMark inner = copper.Save();

    copper.Remove(branch);
    EXPECT_FALSE(copper.AreJoined(k_c, k_a));
    copper.PutBack(inner); // the branch is back
    EXPECT_TRUE(copper.AreJoined(k_c, k_a));
    EXPECT_EQ(copper.FindNear(MmBox(9.5, 6, 10.5, 7)), std::vector{branch});
    copper.Remove(branch); // and goes again
    EXPECT_TRUE(copper.FindNear(MmBox(9.5, 6, 10.5, 7)).empty());
    copper.PutBack(inner);
    EXPECT_TRUE(copper.IsIn(branch));

    copper.PutBack(outer); // the branch was made after this mark: it is gone for good
    EXPECT_EQ(copper.GetLiveIds().size(), 1U);
    EXPECT_TRUE(copper.IsIn(trunk));
    EXPECT_FALSE(copper.AreJoined(k_c, k_a));
    EXPECT_TRUE(copper.FindNear(MmBox(9.5, 6, 10.5, 7)).empty());
    EXPECT_EQ(copper.Add(Via(0, Mm(10, 5))).value, branch.value); // its number is free again
}

TEST(RouteCopperTest, ALongDiagonalIsFoundOnlyWhereItRuns)
{
    const Fixture fixture;
    RouteCopper copper(fixture.board, fixture.facts);
    const PieceId diagonal = copper.Add(Track(0, k_back, Mm(1, 1), Mm(9, 9)));

    EXPECT_EQ(copper.FindNear(MmBox(4.8, 4.8, 5.2, 5.2)), std::vector{diagonal});
    EXPECT_EQ(copper.FindNear(MmBox(0.5, 0.5, 1.5, 1.5)), std::vector{diagonal});
    EXPECT_TRUE(copper.FindNear(MmBox(7, 1, 9, 3)).empty()); // inside its box, far from its copper
}

TEST(RouteCopperTest, ASearchOnTheStoresListAllocatesNoMoreThanOnAPlainList)
{
    const Fixture fixture;
    RouteCopper copper(fixture.board, fixture.facts);
    copper.Add(Track(1, k_front, Mm(2, 2), Mm(18, 2)));
    copper.Add(Track(1, k_front, Mm(10, 0.2), Mm(10, 6)));
    const std::vector<SearchCopper> plain(copper.GetLive().begin(), copper.GetLive().end());
    const std::vector<std::int64_t> prices(plain.size(), k_wallPrice);
    const PathQuery query{k_a, k_b, NetIndex{0}, 0b11, {}, Nm(4'000'000), prices};
    PathSearch search(fixture.board, fixture.facts);
    ASSERT_TRUE(search.Find(query, plain).has_value()); // warm: the search's own memory is sized now

    perfboard::solvers::test::StartCountingAllocations();
    const bool isFoundOnPlain = search.Find(query, plain).has_value();
    const std::int64_t onPlain = perfboard::solvers::test::StopCountingAllocations();
    perfboard::solvers::test::StartCountingAllocations();
    const bool isFoundOnStore = search.Find(query, copper.GetLive()).has_value();
    const std::int64_t onStore = perfboard::solvers::test::StopCountingAllocations();

    EXPECT_TRUE(isFoundOnPlain && isFoundOnStore);
    EXPECT_LE(onStore, onPlain); // the store hands the search a plain list: nothing more is allocated
}

TEST(RouteCopperTest, WithWallsAPadIsItsRealShapeNotItsBox)
{
    const Fixture fixture;
    // Pad A as KiCad's router holds it: a round pad of 0.4 mm on F.Cu. Its box in the facts is the 0.4 mm
    // square round it. Pad B keeps a box.
    RoutingWalls walls;
    Wall round;
    round.kind = WallKind::k_PadCopper;
    round.shape.kind = WallShapeKind::k_Circle;
    round.shape.a = Mm(2, 5);
    round.shape.b = Mm(2, 5);
    round.shape.widthNm = Nm(400'000);
    round.layers = 0b01;
    round.net = NetIndex{0};
    round.pad = k_a;
    walls.walls.push_back(round);
    Wall box;
    box.kind = WallKind::k_PadCopper;
    box.shape.kind = WallShapeKind::k_Box;
    box.shape.box = MmBox(17.8, 4.8, 18.2, 5.2);
    box.layers = 0b01;
    box.net = NetIndex{0};
    box.pad = k_b;
    walls.walls.push_back(box);
    // A thin track from B that ends at the corner of pad A's box: inside the box, 83 µm past the round pad.
    SearchCopper thin = Track(0, k_front, Mm(18, 5), Mm(2.19, 5.19));
    thin.widthNm = Nm(20'000);

    RouteCopper byBox(fixture.board, fixture.facts);
    RouteCopper byShape(fixture.board, fixture.facts, &walls);
    byBox.Add(thin);
    const PieceId piece = byShape.Add(thin);

    EXPECT_TRUE(byBox.AreJoined(k_a, k_b));    // the box holds the end
    EXPECT_FALSE(byShape.AreJoined(k_a, k_b)); // the round copper doesn't reach it
    EXPECT_TRUE(byShape.IsLoose(piece));
    // Pad C has no wall here: with walls given it has no copper to join to.
    byShape.Add(Track(0, k_front, Mm(18, 5), Mm(10, 8)));
    EXPECT_FALSE(byShape.AreJoined(k_c, k_b));
}

TEST(RouteCopperTest, TheSameStepsGiveTheSameStoreTwice)
{
    const Fixture fixture;
    const auto run = [&fixture] {
        RouteCopper copper(fixture.board, fixture.facts);
        const PieceId trunk = copper.Add(Track(0, k_front, Mm(2, 5), Mm(18, 5)));
        copper.Add(Track(0, k_front, Mm(10, 8), Mm(10, 5)));
        const CopperMark mark = copper.Save();
        (void)copper.TakeOut(std::vector{trunk});
        copper.PutBack(mark);
        copper.Add(Track(0, k_front, Mm(2, 5), Mm(10, 8)));
        const std::optional<CopperChain> chain = copper.FindChain(k_a, k_c);
        return std::pair(std::vector<PieceId>(copper.GetLiveIds().begin(), copper.GetLiveIds().end()),
                         chain ? chain->pieces : std::vector<PieceId>{});
    };
    const auto first = run();
    EXPECT_EQ(first, run());
    EXPECT_EQ(first.second, std::vector{PieceId{2}}); // the direct track, not the two-piece way round
}

} // namespace
