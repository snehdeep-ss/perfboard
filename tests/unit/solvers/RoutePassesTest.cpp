// M7b-T8: Loom's first pass, passes and via clean-up on its own copper (solvers::RoutePasses; the M7b plan's
// "The rule for T6 to T10", points 3 to 6), on a small hand-made board with two connections that must cross:
// both are drawn when vias are allowed, and no copper of two nets ends up too near; on one layer the first
// pass's wide window finds the way round the other's end; sealed in, only one can be drawn and the best
// drawing is kept; a path the exact check refuses is counted and tried again up to three times; the via
// clean-up takes out vias a route doesn't need; a stop ends the work at once; and the same job gives the same
// copper twice. BACKLOG B399: a pad at whose centre point no track can end gets no search (a wall: no access,
// for good; another net's copper: left to the passes). The rule's point 3: a line refused against a wall
// stays closed for the route (no piece is refused twice). The repair after a new wall has its own file
// (RoutePassesRepairTest.cpp); the hand-made board is RoutePassesFixture.hpp's. Not pinned by a test here:
// that a line refused for copper is open again in the next try (seen on a real board: One-Air-Max's seed 3
// came back to its earlier route when the rule was changed; the plan's "Gate G1's sheet"). M7c (BACKLOG
// B438): a watcher is told the pieces each try that set copper wrote, and every via that stands is the one
// last told under its number. M7b-T12: the memory of crowded places in the passes (its own block of tests at
// the end).

#include "perfboard/solvers/RoutePasses.hpp"

#include "HandBoards.hpp"
#include "RoutePassesFixture.hpp"
#include "perfboard/model/BoardBuilder.hpp"
#include "perfboard/model/RoutingWalls.hpp"
#include "perfboard/solvers/CopperTouch.hpp"
#include "perfboard/solvers/PlaceMemory.hpp"
#include "perfboard/solvers/RoutePieces.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {

using perfboard::core::Nm;
using namespace perfboard::model;
using namespace perfboard::solvers;
using perfboard::solvers::test::Mm;
using perfboard::solvers::test::MmBox;
using namespace perfboard::solvers::test::passes;

// No piece in the store is closer to another net's piece than allowed.
bool IsClean(const RouteCopper& store, const RoutingFacts& facts)
{
    return std::ranges::all_of(store.GetLive(), [&](const SearchCopper& piece) {
        return FindCopperInWay(std::vector{piece}, store, facts).others.empty();
    });
}

TEST(RoutePassesTest, TwoConnectionsThatCrossAreBothDrawnWithViasAndNothingIsTooNear)
{
    const Fixture fixture;
    RouteCopper store(fixture.board, fixture.facts);
    const PassJob job = fixture.Job(k_bothLayers);
    RoutePasses passes(fixture.board, fixture.facts, store, job);

    passes.Run(NeverStop);

    EXPECT_TRUE(passes.GetLeft().empty());
    EXPECT_TRUE(store.AreJoined(PadIndex{0}, PadIndex{1}));
    EXPECT_TRUE(store.AreJoined(PadIndex{2}, PadIndex{3}));
    EXPECT_EQ(store.GetViaCount(), 2); // the second one hops over the first
    EXPECT_TRUE(IsClean(store, fixture.facts));
    EXPECT_EQ(passes.GetCounts().drawnFirst, 2);
    EXPECT_EQ(passes.GetCounts().passes, 0);
    EXPECT_EQ(passes.GetCounts().ownCheckRefused, 0);
    for (const PieceId piece : store.GetLiveIds()) {
        EXPECT_FALSE(store.IsLoose(piece));
    }
}

TEST(RoutePassesTest, OnOneLayerTheFirstPassesWideWindowFindsTheWayRound)
{
    const Fixture fixture;
    RouteCopper store(fixture.board, fixture.facts);
    const PassJob job = fixture.Job(k_frontOnly);
    RoutePasses passes(fixture.board, fixture.facts, store, job);

    passes.Run(NeverStop);

    // The first pass draws net 0's straight track. Net 1's way across it is walled now, and its 2 mm window
    // holds no other; the 10 mm window holds the way round pad A. No pass is needed.
    EXPECT_TRUE(passes.GetLeft().empty());
    EXPECT_EQ(passes.GetCounts().drawnFirst, 2);
    EXPECT_EQ(passes.GetCounts().passes, 0);
    EXPECT_EQ(passes.GetCounts().searches, 3); // one for net 0; the narrow window and the wide one for net 1
    EXPECT_EQ(store.GetViaCount(), 0);
    EXPECT_TRUE(IsClean(store, fixture.facts));
}

TEST(RoutePassesTest, WhenOnlyOneCanBeDrawnTheBestDrawingIsKept)
{
    const Fixture fixture(true); // sealed: no way round
    RouteCopper store(fixture.board, fixture.facts);
    const PassJob job = fixture.Job(k_frontOnly);
    RoutePasses passes(fixture.board, fixture.facts, store, job);

    passes.Run(NeverStop);

    // Each pass ends with one of the two in and the other out: no pass joins more than the first pass did,
    // so three passes without a gain end them, and the drawing put back is the first pass's.
    EXPECT_EQ(passes.GetLeft(), std::vector<std::uint32_t>{1});
    EXPECT_TRUE(store.AreJoined(PadIndex{0}, PadIndex{1}));
    EXPECT_FALSE(store.AreJoined(PadIndex{2}, PadIndex{3}));
    EXPECT_EQ(passes.GetCounts().drawnFirst, 1);
    EXPECT_EQ(passes.GetCounts().drawnInPasses, 0);
    EXPECT_EQ(passes.GetCounts().passes, 3);
    EXPECT_EQ(store.GetViaCount(), 0);
    EXPECT_TRUE(IsClean(store, fixture.facts));
}

// Walls the search can't see: no track on F.Cu may come within a box round the board's middle.
class HiddenWall : public PassWalls
{
public:
    [[nodiscard]] bool IsClear(const SearchCopper& piece) const override
    {
        return piece.kind == CopperKind::k_Via || piece.layer != k_front ||
               !CopperOverlapsBox(piece, MmBox(9, 0, 11, 10));
    }
};

// Counts what a watcher is told: the tries that ended refused, and the pieces refused, by reason.
class RefusalCounter : public PassObserver
{
public:
    void OnTry(const PassTry& ended) override
    {
        refusedTries += ended.outcome == TryOutcome::k_Refused ? 1 : 0;
    }
    void OnRefusal(const PassRefusal& refused) override
    {
        byWalls += refused.reason == RefusalReason::k_Walls ? 1 : 0;
        byCopper += refused.reason == RefusalReason::k_Copper ? 1 : 0;
        byCopperNamingNone += refused.reason == RefusalReason::k_Copper && refused.tooNear.empty() ? 1 : 0;
        isEveryPieceOnTheWall =
            isEveryPieceOnTheWall && CopperOverlapsBox(refused.piece, MmBox(9, 0, 11, 10));
        const std::array<std::int64_t, 5> told = {static_cast<std::int64_t>(refused.piece.layer),
                                                  refused.piece.a.x.GetValue(), refused.piece.a.y.GetValue(),
                                                  refused.piece.b.x.GetValue(), refused.piece.b.y.GetValue()};
        isAnyPieceToldTwice = isAnyPieceToldTwice || std::ranges::find(pieces, told) != pieces.end();
        pieces.push_back(told);
    }

    int refusedTries = 0;
    int byWalls = 0;
    int byCopper = 0;
    int byCopperNamingNone = 0;
    bool isEveryPieceOnTheWall = true;
    bool isAnyPieceToldTwice = false;
    std::vector<std::array<std::int64_t, 5>> pieces;
};

TEST(RoutePassesTest, APathTheExactCheckRefusesIsCountedAndTriedAgainUpToThreeTimes)
{
    const Fixture fixture;
    RouteCopper store(fixture.board, fixture.facts);
    PassJob job = fixture.Job(k_frontOnly);
    const std::vector<std::uint8_t> onlyFirst = {1, 0}; // net 0's connection alone
    job.isTried = onlyFirst;
    const HiddenWall wall;
    RoutePasses passes(fixture.board, fixture.facts, store, job, &wall);
    RefusalCounter watcher;
    passes.SetObserver(&watcher);

    passes.Run(NeverStop);

    // The watcher is told of each refused try, and of each piece that failed, with why: only the pieces in
    // the hidden wall, never the legs or the rest of the path.
    EXPECT_EQ(watcher.refusedTries, 4);
    EXPECT_GE(watcher.byWalls, 12); // at least the one piece that crosses it, each time
    EXPECT_EQ(watcher.byCopper, 0);
    EXPECT_TRUE(watcher.isEveryPieceOnTheWall);
    // A line refused against a wall stays closed for the route (the rule's point 3): in four tries no piece
    // is refused twice, each search has to find another way into the wall.
    EXPECT_FALSE(watcher.isAnyPieceToldTwice);

    // Every way from A to B on F.Cu crosses the hidden wall: each try is refused three times and not kept,
    // in the first pass and in each of the three passes that follow.
    EXPECT_EQ(passes.GetLeft(), std::vector<std::uint32_t>{0});
    EXPECT_EQ(passes.GetCounts().ownCheckRefused, 12);
    EXPECT_EQ(passes.GetCounts().tries, 0);
    EXPECT_TRUE(store.GetLive().empty());
}

// A refusal for copper away from a pad (BACKLOG B397: the search marks no hole clearance for a new via
// against another net's track, the exact check asks for it). With a hole clearance wider than the board, any
// via of net 0 is too near net 1's track for its hole: the first pass has to cross that track with vias,
// finds such paths and has each refused, told with the track it is too near; the passes then take the track
// out and draw the connection.
TEST(RoutePassesTest, APathRefusedForCopperIsToldWithWhatItIsTooNearAndDrawnInThePasses)
{
    Fixture fixture;
    fixture.facts.minimums.holeClearance = Nm(30'000'000);
    RouteCopper store(fixture.board, fixture.facts);
    static_cast<void>(store.Add(Track(1, k_front, Mm(10, 0.5), Mm(10, 9.5)))); // net 1's D to E
    PassJob job = fixture.Job(k_bothLayers);
    const std::vector<std::uint8_t> onlyFirst = {1, 0};
    job.isTried = onlyFirst;
    RoutePasses passes(fixture.board, fixture.facts, store, job);
    RefusalCounter watcher;
    passes.SetObserver(&watcher);

    passes.Run(NeverStop);

    EXPECT_EQ(passes.GetCounts().drawnFirst, 0);
    EXPECT_EQ(passes.GetCounts().refusedByCopper, k_refusalsPerTry); // the first pass's one try
    EXPECT_EQ(passes.GetCounts().refusedByWalls, 0);
    EXPECT_GE(watcher.byCopper, k_refusalsPerTry); // at least one via each time
    EXPECT_EQ(watcher.byCopperNamingNone, 0);
    EXPECT_EQ(watcher.byWalls, 0);
    EXPECT_TRUE(passes.GetLeft().empty());
    EXPECT_TRUE(store.AreJoined(PadIndex{0}, PadIndex{1}));
}

// A wall the search can't see, right at pad A's centre point (2, 5): no track on `layer` may touch a small
// box round it.
class WallAtPadA : public PassWalls
{
public:
    explicit WallAtPadA(const std::size_t layer) : m_layer(layer) {}

    [[nodiscard]] bool IsClear(const SearchCopper& piece) const override
    {
        return piece.kind == CopperKind::k_Via || piece.layer != m_layer ||
               !CopperOverlapsBox(piece, MmBox(1.95, 4.95, 2.05, 5.05));
    }

private:
    std::size_t m_layer;
};

// Counts the tries a watcher is told of, by how they ended.
class OutcomeCounter : public PassObserver
{
public:
    void OnTry(const PassTry& ended) override { ++count.at(static_cast<std::size_t>(ended.outcome)); }
    void OnRefusal(const PassRefusal& /*refused*/) override { ++refusals; }

    [[nodiscard]] int Of(const TryOutcome outcome) const
    {
        return count.at(static_cast<std::size_t>(outcome));
    }

    std::array<int, 9> count{}; // one for each TryOutcome
    int refusals = 0;
};

// BACKLOG B399: every path to a pad ends at its centre point. Where a wall keeps every track of the net from
// that point, the connection has no access: no search is run for it in any pass, nothing is refused, and it
// is counted.
TEST(RoutePassesTest, APadNoTrackCanEndAtGetsNoSearchAndIsCounted)
{
    const Fixture fixture;
    RouteCopper store(fixture.board, fixture.facts);
    PassJob job = fixture.Job(k_bothLayers);
    const std::vector<std::uint8_t> onlyFirst = {1, 0};
    job.isTried = onlyFirst;
    const WallAtPadA wall(k_front); // pad A has copper on F.Cu only
    RoutePasses passes(fixture.board, fixture.facts, store, job, &wall);
    OutcomeCounter watcher;
    passes.SetObserver(&watcher);

    passes.Run(NeverStop);

    EXPECT_EQ(passes.GetLeft(), std::vector<std::uint32_t>{0});
    EXPECT_EQ(passes.GetNoAccess(), 1);
    EXPECT_EQ(passes.GetCounts().searches, 0);
    EXPECT_EQ(passes.GetCounts().ownCheckRefused, 0);
    EXPECT_EQ(watcher.refusals, 0);
    EXPECT_EQ(watcher.Of(TryOutcome::k_NoAccess), 4); // the first pass and three passes without a gain
    EXPECT_TRUE(store.GetLive().empty());
}

// A pad on two layers is walled off only if every layer is: here pad A is a through pad, the wall stands on
// F.Cu alone, and the connection is drawn from A on B.Cu, with a via on its way to B.
TEST(RoutePassesTest, APadWalledOnOneLayerIsReachedOnTheOther)
{
    Fixture fixture;
    fixture.facts.padCopperLayers[0] = 0b101; // A: F.Cu and B.Cu (KiCad's layer bits)
    RouteCopper store(fixture.board, fixture.facts);
    PassJob job = fixture.Job(k_bothLayers);
    const std::vector<std::uint8_t> onlyFirst = {1, 0};
    job.isTried = onlyFirst;
    const WallAtPadA wall(k_front);
    RoutePasses passes(fixture.board, fixture.facts, store, job, &wall);
    OutcomeCounter watcher;
    passes.SetObserver(&watcher);

    passes.Run(NeverStop);

    EXPECT_TRUE(passes.GetLeft().empty());
    EXPECT_EQ(passes.GetNoAccess(), 0);
    EXPECT_EQ(watcher.Of(TryOutcome::k_NoAccess), 0);
    EXPECT_TRUE(store.AreJoined(PadIndex{0}, PadIndex{1}));
    EXPECT_GE(store.GetViaCount(), 1);
    for (const SearchCopper& piece : store.GetLive()) {
        EXPECT_TRUE(wall.IsClear(piece));
    }
}

// Where only another net's copper stands too near a pad's centre point, the first pass runs no search and
// refuses nothing (TryOutcome::k_PadCrowded); the passes then draw the connection and take that copper out.
TEST(RoutePassesTest, APadCrowdedByAnotherNetsCopperIsLeftToThePasses)
{
    const Fixture fixture;
    RouteCopper store(fixture.board, fixture.facts);
    // Net 1's track 0.3 mm right of A's centre: a 0.2 mm track at A needs 0.4 mm between the centre lines.
    static_cast<void>(store.Add(Track(1, k_front, Mm(2.3, 3.0), Mm(2.3, 7.0))));
    PassJob job = fixture.Job(k_frontOnly);
    const std::vector<std::uint8_t> onlyFirst = {1, 0};
    job.isTried = onlyFirst;
    RoutePasses passes(fixture.board, fixture.facts, store, job);
    OutcomeCounter watcher;
    passes.SetObserver(&watcher);

    passes.Run(NeverStop);

    EXPECT_EQ(watcher.Of(TryOutcome::k_PadCrowded), 1); // the first pass
    EXPECT_EQ(passes.GetCounts().drawnFirst, 0);
    EXPECT_EQ(passes.GetCounts().ownCheckRefused, 0);
    EXPECT_EQ(watcher.refusals, 0);
    EXPECT_EQ(passes.GetNoAccess(), 0);
    EXPECT_TRUE(passes.GetLeft().empty());
    EXPECT_TRUE(store.AreJoined(PadIndex{0}, PadIndex{1}));
    EXPECT_TRUE(std::ranges::none_of(store.GetLive(), [](const SearchCopper& piece) {
        return piece.net == std::optional<NetIndex>(NetIndex{1});
    }));
}

TEST(RoutePassesTest, WithTheOtherLayerOpenARefusedPathIsDrawnRoundTheHiddenWall)
{
    const Fixture fixture;
    RouteCopper store(fixture.board, fixture.facts);
    PassJob job = fixture.Job(k_bothLayers);
    const std::vector<std::uint8_t> onlyFirst = {1, 0};
    job.isTried = onlyFirst;
    const HiddenWall wall;
    RoutePasses passes(fixture.board, fixture.facts, store, job, &wall);

    passes.Run(NeverStop);

    // The straight path is refused; the search can't see the wall, so it only learns the refused lines. It
    // may find the way on B.Cu within three refusals or not: either way nothing refused is in the store.
    EXPECT_GE(passes.GetCounts().ownCheckRefused, 1);
    for (const SearchCopper& piece : store.GetLive()) {
        EXPECT_TRUE(wall.IsClear(piece));
    }
}

TEST(RoutePassesTest, TheViaCleanUpTakesOutViasARouteDoesNotNeed)
{
    const Fixture fixture;
    RouteCopper store(fixture.board, fixture.facts);
    // Net 0's connection as an earlier stage might have left it: over to B.Cu and back for no reason.
    store.Add(Track(0, k_front, Mm(2, 5), Mm(8, 5)), 0);
    store.Add(Via(0, Mm(8, 5)), 0);
    store.Add(Track(0, k_back, Mm(8, 5), Mm(12, 5)), 0);
    store.Add(Via(0, Mm(12, 5)), 0);
    store.Add(Track(0, k_front, Mm(12, 5), Mm(18, 5)), 0);
    PassJob job = fixture.Job(k_bothLayers);
    const std::vector<std::uint8_t> onlyFirst = {1, 0};
    job.isTried = onlyFirst;
    RoutePasses passes(fixture.board, fixture.facts, store, job);

    passes.Run(NeverStop);

    EXPECT_TRUE(passes.GetLeft().empty());
    EXPECT_EQ(passes.GetCounts().drawnFirst, 0); // it was joined already
    EXPECT_EQ(passes.GetCounts().viasCleaned, 2);
    EXPECT_EQ(store.GetViaCount(), 0);
    EXPECT_TRUE(store.AreJoined(PadIndex{0}, PadIndex{1}));
    for (const SearchCopper& piece : store.GetLive()) {
        EXPECT_EQ(piece.layer, k_front);
    }
}

TEST(RoutePassesTest, NoPieceIsWrittenTwiceWhenTwoPathsOfANetShareAStretch)
{
    // Net 0 with three pads in a row and a little off the line: A (2, 5), C (10, 5.4), B (18, 5). Two
    // connections end at B; the search takes its own net's copper as free, so the second's path may run
    // along the first's.
    BoardBuilder builder({"N0"});
    builder.SetOutlineBox(MmBox(0, 0, 20, 10));
    const std::vector<std::tuple<std::string, double, double>> spots = {
        {"A", 2.0, 5.0}, {"B", 18.0, 5.0}, {"C", 10.0, 5.4}};
    for (const auto& [name, x, y] : spots) {
        const PartIndex part = builder.AddPart(perfboard::solvers::test::Part(name, x, y, 1.0, 1.0));
        builder.AddPad({part, Mm(0, 0), NetIndex{0}, std::nullopt});
    }
    const Board board = builder.Build();
    RoutingFacts facts = Fixture::Facts(Fixture::Build(), false);
    facts.padLibCopper.assign(board.PadCount(), MmBox(-0.2, -0.2, 0.2, 0.2));
    facts.padCopperLayers.assign(board.PadCount(), 0b1);
    facts.netSizes.resize(2); // one net, two layers
    facts.netTrackLayers.resize(1);
    facts.netCanHaveVias.resize(1);
    const std::vector<Connection> connections = {{NetIndex{0}, PadIndex{0}, PadIndex{1}},
                                                 {NetIndex{0}, PadIndex{2}, PadIndex{1}}};
    const std::vector<std::uint8_t> isTried = {1, 1};
    const std::vector<std::uint32_t> order = {0, 1};
    const std::vector<std::vector<Point>> ways = {{}, {}};
    RouteCopper store(board, facts);
    RoutePasses passes(board, facts, store, {connections, isTried, order, ways, k_frontOnly, 2'000'000});

    passes.Run(NeverStop);

    EXPECT_TRUE(passes.GetLeft().empty());
    const std::span<const SearchCopper> live = store.GetLive();
    for (std::size_t i = 0; i < live.size(); ++i) {
        for (std::size_t k = i + 1; k < live.size(); ++k) {
            const bool isSameLine =
                live[i].layer == live[k].layer && ((live[i].a == live[k].a && live[i].b == live[k].b) ||
                                                   (live[i].a == live[k].b && live[i].b == live[k].a));
            EXPECT_FALSE(isSameLine) << "pieces " << i << " and " << k << " are the same track";
        }
    }
    for (const PieceId piece : store.GetLiveIds()) {
        EXPECT_FALSE(store.IsLoose(piece));
    }
}

TEST(RoutePassesTest, AStopEndsTheWorkAtOnce)
{
    const Fixture fixture;
    RouteCopper store(fixture.board, fixture.facts);
    const PassJob job = fixture.Job(k_bothLayers);
    RoutePasses passes(fixture.board, fixture.facts, store, job);

    passes.Run([] { return true; });

    EXPECT_TRUE(passes.GetCounts().isCutShort);
    EXPECT_EQ(passes.GetLeft().size(), 2U);
    EXPECT_TRUE(store.GetLive().empty());
}

TEST(RoutePassesTest, TheSameJobGivesTheSameCopperTwice)
{
    const Fixture fixture;
    const auto run = [&fixture] {
        RouteCopper store(fixture.board, fixture.facts);
        const PassJob job = fixture.Job(k_bothLayers);
        RoutePasses passes(fixture.board, fixture.facts, store, job);
        passes.Run(NeverStop);
        std::vector<std::tuple<int, std::size_t, std::int64_t, std::int64_t, std::int64_t, std::int64_t>>
            copper;
        for (const SearchCopper& piece : store.GetLive()) {
            copper.emplace_back(static_cast<int>(piece.kind), piece.layer, piece.a.x.GetValue(),
                                piece.a.y.GetValue(), piece.b.x.GetValue(), piece.b.y.GetValue());
        }
        return copper;
    };
    const auto first = run();
    EXPECT_FALSE(first.empty());
    EXPECT_EQ(first, run());
}

// M7c (BACKLOG B438): what a watcher is told each try wrote, as the store held it when told. Loom's trace
// names a via's maker by this: the last try that was told its number.
class WrittenWatcher : public PassObserver
{
public:
    explicit WrittenWatcher(const RouteCopper& theStore) : store(&theStore) {}

    void OnTry(const PassTry& ended) override
    {
        const bool isSet = ended.outcome == TryOutcome::k_Kept || ended.outcome == TryOutcome::k_LaidAgain;
        isWrittenOnlyWhenSet = isWrittenOnlyWhenSet && (isSet || ended.written.empty());
        keptWithPieces += isSet && !ended.written.empty() ? 1 : 0;
        notLaidAgain += ended.outcome == TryOutcome::k_NotLaidAgain ? 1 : 0;
        for (const PieceId piece : ended.written) {
            isEveryPieceIn = isEveryPieceIn && store->IsIn(piece);
            lastTold.insert_or_assign(piece.value, store->GetPiece(piece));
            lastMove.insert_or_assign(piece.value, ended.move);
        }
    }
    void OnRefusal(const PassRefusal& /*refused*/) override {}

    const RouteCopper* store; // never null
    bool isWrittenOnlyWhenSet = true;
    bool isEveryPieceIn = true;
    int keptWithPieces = 0;
    int notLaidAgain = 0;
    std::map<std::uint32_t, SearchCopper> lastTold; // by piece number: the last piece told under it
    std::map<std::uint32_t, TryMove> lastMove;      // by piece number: the move of the try that told it
};

// Every via that stands at the end is the piece last told under its number: on the crossing board (two vias
// of the first pass) and on the sealed one (passes that take out, and the best drawing put back).
TEST(RoutePassesTest, EveryViaThatStandsWasToldByTheLastTryThatWroteItsNumber)
{
    for (const auto& [isSealed, layers] : {std::pair{false, k_bothLayers}, std::pair{true, k_frontOnly}}) {
        const Fixture fixture(isSealed);
        RouteCopper store(fixture.board, fixture.facts);
        const PassJob job = fixture.Job(layers);
        RoutePasses passes(fixture.board, fixture.facts, store, job);
        WrittenWatcher watcher(store);
        passes.SetObserver(&watcher);

        passes.Run(NeverStop);

        EXPECT_TRUE(watcher.isWrittenOnlyWhenSet) << "sealed " << isSealed;
        EXPECT_TRUE(watcher.isEveryPieceIn) << "sealed " << isSealed;
        EXPECT_GE(watcher.keptWithPieces, 1) << "sealed " << isSealed;
        const std::span<const SearchCopper> live = store.GetLive();
        const std::span<const PieceId> ids = store.GetLiveIds();
        int vias = 0;
        for (std::size_t i = 0; i < live.size(); ++i) {
            if (live[i].kind != CopperKind::k_Via) {
                continue;
            }
            ++vias;
            const auto told = watcher.lastTold.find(ids[i].value);
            ASSERT_NE(told, watcher.lastTold.end()) << "via " << ids[i].value << " was never told";
            EXPECT_EQ(told->second.a, live[i].a);
            EXPECT_EQ(told->second.kind, CopperKind::k_Via);
        }
        EXPECT_EQ(vias, isSealed ? 0 : 2);
    }
}

// A pass draws the vias that stand, after numbers were given and taken back. The sealed board on both
// layers, where net 1 may have no via: the first pass draws net 0 straight on F.Cu and leaves net 1 (its only
// way crosses net 0). Pass 1 draws net 1 through net 0's track and takes it out; net 0 is drawn again at once
// round under net 1 on B.Cu (two vias), which writes its copper and then puts it back, since it has more vias
// than before; its numbers come free. Its own try in pass 1 then draws the same way (a via is cheap here)
// under those numbers again. The vias that stand are the pass try's, the last one told their numbers.
TEST(RoutePassesTest, ViasAPassDrewUnderNumbersGivenBackAreToldByThatPass)
{
    Fixture fixture(true);
    fixture.facts.netCanHaveVias[1] = 0;
    RouteCopper store(fixture.board, fixture.facts);
    PassJob job = fixture.Job(k_bothLayers);
    job.viaCostNm = 500'000;
    RoutePasses passes(fixture.board, fixture.facts, store, job);
    WrittenWatcher watcher(store);
    passes.SetObserver(&watcher);

    passes.Run(NeverStop);

    EXPECT_TRUE(passes.GetLeft().empty());
    EXPECT_GE(watcher.notLaidAgain, 1); // net 0's copper written and put back: its numbers came free
    const std::span<const SearchCopper> live = store.GetLive();
    const std::span<const PieceId> ids = store.GetLiveIds();
    int vias = 0;
    for (std::size_t i = 0; i < live.size(); ++i) {
        if (live[i].kind != CopperKind::k_Via) {
            continue;
        }
        ++vias;
        const auto told = watcher.lastTold.find(ids[i].value);
        ASSERT_NE(told, watcher.lastTold.end()) << "via " << ids[i].value << " was never told";
        EXPECT_EQ(told->second.a, live[i].a);
        EXPECT_EQ(watcher.lastMove.at(ids[i].value), TryMove::k_Pass);
    }
    EXPECT_EQ(vias, 2);
}

// The rule's ground (RouteCopper.hpp): a number comes back only after a put back took its piece away, and
// then the next piece made gets it, whatever it is.
TEST(RoutePassesTest, APieceNumberIsGivenAgainOnlyAfterAPutBack)
{
    const Fixture fixture;
    RouteCopper store(fixture.board, fixture.facts);
    const PieceId kept = store.Add(Track(0, k_front, Mm(2, 5), Mm(8, 5)), 0);
    const CopperMark best = store.Save();
    const PieceId undone = store.Add(Via(0, Mm(8, 5)), 0);
    store.Remove(kept); // taken out, not put back: its number stays used
    store.PutBack(best);
    const PieceId again = store.Add(Track(0, k_back, Mm(8, 5), Mm(12, 5)), 0);
    const PieceId via = store.Add(Via(0, Mm(12, 5)), 0);

    EXPECT_EQ(again.value, undone.value); // the put back gave it back
    EXPECT_NE(via.value, kept.value);
    EXPECT_TRUE(store.IsIn(kept));
    EXPECT_EQ(store.GetPiece(again).kind, CopperKind::k_Track);
}

// The via clean-up's kept try is told what it wrote (here a track with no via); the vias it took out were
// never told (an earlier stage's), and none stands after it.
TEST(RoutePassesTest, TheCleanUpsKeptTryIsToldItsNewCopper)
{
    const Fixture fixture;
    RouteCopper store(fixture.board, fixture.facts);
    store.Add(Track(0, k_front, Mm(2, 5), Mm(8, 5)), 0);
    store.Add(Via(0, Mm(8, 5)), 0);
    store.Add(Track(0, k_back, Mm(8, 5), Mm(12, 5)), 0);
    store.Add(Via(0, Mm(12, 5)), 0);
    store.Add(Track(0, k_front, Mm(12, 5), Mm(18, 5)), 0);
    PassJob job = fixture.Job(k_bothLayers);
    const std::vector<std::uint8_t> onlyFirst = {1, 0};
    job.isTried = onlyFirst;
    RoutePasses passes(fixture.board, fixture.facts, store, job);
    WrittenWatcher watcher(store);
    passes.SetObserver(&watcher);

    passes.Run(NeverStop);

    EXPECT_EQ(store.GetViaCount(), 0);
    EXPECT_EQ(watcher.keptWithPieces, 1);
    EXPECT_TRUE(watcher.isWrittenOnlyWhenSet);
    for (const PieceId piece : store.GetLiveIds()) {
        EXPECT_TRUE(watcher.lastTold.contains(piece.value)) << "piece " << piece.value;
    }
}

// M7b-T12 (the M7b plan's "T12 rule, part 1", points 1, 2 and 6): the memory of crowded places in the
// passes. A kept try of a pass that takes copper out raises the cells round the spot between the new copper
// and each piece taken out, on that piece's layer, each cell once a try; the first pass and a try not kept
// raise nothing; the memory is never put back; and it can change where a later take-out happens.

// What a MemoryWatcher saw.
struct MemorySeen
{
    bool isOnlyKeptTakeOutsRaise = true;
    int notKept = 0;
    std::vector<std::uint32_t> probeCounts; // at the probe on F.Cu, after each kept try that took copper out
    std::vector<std::int64_t> totals;       // the memory's total, the same
    std::vector<std::uint32_t> first;       // Snapshot after the first of them
    std::int64_t firstLiveOfNet0 = -1;      // net 0's pieces in the store then
};

// What the memory held after each try, as a watcher sees it (it is told after the memory is raised).
class MemoryWatcher : public PassObserver
{
public:
    MemoryWatcher(const RoutePasses& passes, const RouteCopper& store, const Point probe)
        : m_passes(&passes), m_store(&store), m_probe(probe)
    {
    }

    void OnTry(const PassTry& ended) override
    {
        const PlaceMemory& memory = m_passes->GetMemoryConst();
        const bool isTakeOut = ended.outcome == TryOutcome::k_Kept && !ended.takenOutNets.empty();
        m_seen.isOnlyKeptTakeOutsRaise =
            m_seen.isOnlyKeptTakeOutsRaise && (isTakeOut || memory.GetTotal() == m_lastTotal);
        m_seen.notKept += ended.outcome == TryOutcome::k_NotKept ? 1 : 0;
        m_lastTotal = memory.GetTotal();
        if (!isTakeOut) {
            return;
        }
        m_seen.probeCounts.push_back(memory.CountAt(m_probe, k_front));
        m_seen.totals.push_back(memory.GetTotal());
        if (m_seen.probeCounts.size() == 1) {
            m_seen.first = Snapshot(memory);
            m_seen.firstLiveOfNet0 = std::ranges::count_if(m_store->GetLive(), [](const SearchCopper& piece) {
                return piece.net == std::optional<NetIndex>(NetIndex{0});
            });
        }
    }
    void OnRefusal(const PassRefusal& /*refused*/) override {}

    // Every count of the cells from (-1, -1) to (21, 11) mm on both layers, by layer, row and column.
    [[nodiscard]] static std::vector<std::uint32_t> Snapshot(const PlaceMemory& memory)
    {
        std::vector<std::uint32_t> counts;
        for (std::size_t layer = 0; layer < 2; ++layer) {
            for (int row = -1; row <= 11; ++row) {
                for (int column = -1; column <= 21; ++column) {
                    counts.push_back(memory.CountAt(Mm(column + 0.5, row + 0.5), layer));
                }
            }
        }
        return counts;
    }

    [[nodiscard]] const MemorySeen& GetSeenConst() const noexcept { return m_seen; }

private:
    MemorySeen m_seen;
    const RoutePasses* m_passes;
    const RouteCopper* m_store;
    Point m_probe;
    std::int64_t m_lastTotal = 0;
};

// The count of the cell that holds (x, y) mm on `layer`, from a Snapshot.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): x and y, then the layer, as everywhere
std::uint32_t CountIn(const std::vector<std::uint32_t>& snapshot, const double xMm, const double yMm,
                      const std::size_t layer)
{
    const auto column = static_cast<std::size_t>(std::floor(xMm) + 1);
    const auto row = static_cast<std::size_t>(std::floor(yMm) + 1);
    return snapshot.at((layer * 13 * 23) + (row * 23) + column);
}

TEST(RoutePassesMemoryTest, TheFirstPassNeverRaisesTheMemory)
{
    for (const bool isSealed : {false, true}) {
        const Fixture fixture(isSealed);
        RouteCopper store(fixture.board, fixture.facts);
        const PassJob job = fixture.Job(k_frontOnly);
        RoutePasses passes(fixture.board, fixture.facts, store, job);
        ASSERT_TRUE(passes.RunFirstPass(NeverStop));
        EXPECT_EQ(passes.GetMemoryConst().GetTotal(), 0) << isSealed;
        EXPECT_EQ(passes.GetMemoryConst().GetLayerCount(), 2U);
    }
}

// Sealed in on F.Cu: net 0 is drawn straight in the first pass, along y = 5 mm; in pass 1 net 1 runs straight
// down x = 10 mm and takes it out. The spot is where the two cross, about (10, 5) mm, near the corner of four
// cells: each cell within 0.5 mm of it along both axes rises, so all four (x 9 to 11 mm, y 4 to 6 mm), on
// F.Cu only. (A spot at a cell's very middle, say (10.5, 5.5), is exactly 0.5 mm from its edges, and the
// rule's "within" takes the edge in: the four cells from (10, 5) to (12, 7) mm. So with cells of 1 mm and a
// reach of 0.5 mm it is always four cells, never one or two.)
TEST(RoutePassesMemoryTest, AKeptTakeOutRaisesTheCellsRoundItsSpotOnItsLayer)
{
    const Fixture fixture(true);
    RouteCopper store(fixture.board, fixture.facts);
    const PassJob job = fixture.Job(k_frontOnly);
    RoutePasses passes(fixture.board, fixture.facts, store, job);
    MemoryWatcher watcher(passes, store, Mm(10.5, 5.5));
    passes.SetObserver(&watcher);

    passes.Run(NeverStop);

    ASSERT_FALSE(watcher.GetSeenConst().totals.empty());
    EXPECT_EQ(watcher.GetSeenConst().totals.front(), 4);
    const std::vector<std::uint32_t>& first = watcher.GetSeenConst().first;
    for (const Point& cell : {Mm(9.5, 4.5), Mm(10.5, 4.5), Mm(9.5, 5.5), Mm(10.5, 5.5)}) {
        const double x = static_cast<double>(cell.x.GetValue()) / 1e6;
        const double y = static_cast<double>(cell.y.GetValue()) / 1e6;
        EXPECT_EQ(CountIn(first, x, y, k_front), 1U) << x << ", " << y;
        EXPECT_EQ(CountIn(first, x, y, k_back), 0U) << x << ", " << y;
    }
    for (const auto& [x, y] :
         {std::pair{8.5, 5.5}, std::pair{11.5, 5.5}, std::pair{10.5, 3.5}, std::pair{10.5, 6.5}}) {
        EXPECT_EQ(CountIn(first, x, y, k_front), 0U) << x << ", " << y;
    }
}

// Two pieces of net 0 in net 1's way, both near (10, 5) mm: net 0's line split at x = 10.2 mm. One try takes
// both out; their two spots ((10, 5) and about (10.1, 5) mm) raise the same four cells, each once.
TEST(RoutePassesMemoryTest, OneTryRaisesACellOnALayerAtMostOnce)
{
    const Fixture fixture(true);
    RouteCopper store(fixture.board, fixture.facts);
    store.Add(Track(0, k_front, Mm(2, 5), Mm(10.2, 5)), 0);
    store.Add(Track(0, k_front, Mm(10.2, 5), Mm(18, 5)), 0);
    const PassJob job = fixture.Job(k_frontOnly);
    RoutePasses passes(fixture.board, fixture.facts, store, job);
    MemoryWatcher watcher(passes, store, Mm(10.5, 5.5));
    passes.SetObserver(&watcher);

    passes.Run(NeverStop);

    ASSERT_FALSE(watcher.GetSeenConst().totals.empty());
    EXPECT_EQ(watcher.GetSeenConst().firstLiveOfNet0, 0)
        << "both pieces were taken out by the first take-out";
    EXPECT_EQ(watcher.GetSeenConst().totals.front(), 4);
    EXPECT_EQ(watcher.GetSeenConst().probeCounts.front(), 1U);
}

// Only a kept try of a pass that took copper out raises the memory: on this board every other try (the
// first pass, a try that found no path, one that was refused) leaves it as it was. A try that is written and
// not kept didn't happen here (`notKept` is 0): no small board found makes one, so that case is pinned only
// by the code's order (Remember is called for a kept try alone).
TEST(RoutePassesMemoryTest, OnlyAKeptTakeOutRaisesTheMemory)
{
    const Fixture fixture(true);
    RouteCopper store(fixture.board, fixture.facts);
    const PassJob job = fixture.Job(k_frontOnly);
    RoutePasses passes(fixture.board, fixture.facts, store, job);
    MemoryWatcher watcher(passes, store, Mm(10.5, 5.5));
    passes.SetObserver(&watcher);

    passes.Run(NeverStop);

    EXPECT_TRUE(watcher.GetSeenConst().isOnlyKeptTakeOutsRaise);
    EXPECT_EQ(watcher.GetSeenConst().notKept, 0);
    EXPECT_GE(watcher.GetSeenConst().totals.size(), 2U);
}

// The best drawing put back is the first pass's (WhenOnlyOneCanBeDrawnTheBestDrawingIsKept); the memory of
// the take-outs since stays.
TEST(RoutePassesMemoryTest, TheMemoryIsNotPutBackWithTheBestDrawing)
{
    const Fixture fixture(true);
    RouteCopper store(fixture.board, fixture.facts);
    const PassJob job = fixture.Job(k_frontOnly);
    RoutePasses passes(fixture.board, fixture.facts, store, job);
    MemoryWatcher watcher(passes, store, Mm(10.5, 5.5));
    passes.SetObserver(&watcher);

    passes.Run(NeverStop);

    EXPECT_EQ(passes.GetLeft(), std::vector<std::uint32_t>{1});
    EXPECT_TRUE(store.AreJoined(PadIndex{0}, PadIndex{1}));
    ASSERT_FALSE(watcher.GetSeenConst().totals.empty());
    EXPECT_GT(passes.GetMemoryConst().GetTotal(), 0);
    EXPECT_EQ(passes.GetMemoryConst().GetTotal(), watcher.GetSeenConst().totals.back());
}

TEST(RoutePassesMemoryTest, TheSameJobGivesTheSameMemoryAndTheSameCopperTwice)
{
    const Fixture fixture(true);
    const auto run = [&fixture] {
        RouteCopper store(fixture.board, fixture.facts);
        const PassJob job = fixture.Job(k_frontOnly);
        RoutePasses passes(fixture.board, fixture.facts, store, job);
        passes.Run(NeverStop);
        std::vector<std::tuple<int, std::size_t, std::int64_t, std::int64_t, std::int64_t, std::int64_t>>
            copper;
        for (const SearchCopper& piece : store.GetLive()) {
            copper.emplace_back(static_cast<int>(piece.kind), piece.layer, piece.a.x.GetValue(),
                                piece.a.y.GetValue(), piece.b.x.GetValue(), piece.b.y.GetValue());
        }
        return std::tuple(passes.GetMemoryConst().GetTotal(),
                          MemoryWatcher::Snapshot(passes.GetMemoryConst()), copper);
    };
    const auto first = run();
    EXPECT_GT(std::get<0>(first), 0);
    EXPECT_EQ(first, run());
}

// Where the memory changes what the passes do. Sealed in on F.Cu, net 1 takes net 0 out at about (10, 5) mm
// in pass 1; net 0, opened, is tried again in the same pass and must cross net 1's line somewhere. With no
// price for the memory it crosses straight, at the same place: the cell from (10, 5) to (11, 6) mm rises to
// 2. With a price far above the way round, it crosses net 1's line a little higher or lower, out of the four
// cells already raised: the cell stays at 1 (the second take-out's spot is elsewhere).
TEST(RoutePassesMemoryTest, WithAPriceALaterTakeOutGoesElsewhere)
{
    const auto counts = [](const std::int64_t memoryPriceNm) {
        const Fixture fixture(true);
        RouteCopper store(fixture.board, fixture.facts);
        PassJob job = fixture.Job(k_frontOnly);
        job.memoryPriceNm = memoryPriceNm;
        RoutePasses passes(fixture.board, fixture.facts, store, job);
        MemoryWatcher watcher(passes, store, Mm(10.5, 5.5));
        passes.SetObserver(&watcher);
        passes.Run(NeverStop);
        return watcher.GetSeenConst().probeCounts;
    };
    const std::vector<std::uint32_t> free = counts(0);
    const std::vector<std::uint32_t> dear = counts(50'000'000);
    ASSERT_GE(free.size(), 2U);
    ASSERT_GE(dear.size(), 2U);
    EXPECT_EQ(free[0], 1U);
    EXPECT_EQ(free[1], 2U);
    EXPECT_EQ(dear[0], 1U);
    EXPECT_EQ(dear[1], 1U);
}

// The prices are PB_PRECONDITION: on only in a Debug build (core/Contracts.hpp); the tests' build is Release,
// so there this test is skipped.
TEST(RoutePassesMemoryDeathTest, APriceBelowNothingStopsTheProgram)
{
#ifdef NDEBUG
    GTEST_SKIP() << "Release build: PB_PRECONDITION is off";
#endif
    const Fixture fixture;
    RouteCopper store(fixture.board, fixture.facts);
    PassJob pass = fixture.Job(k_frontOnly);
    pass.passPriceNm = -1;
    EXPECT_DEATH(RoutePasses(fixture.board, fixture.facts, store, pass), "a price below nothing");
    PassJob takeOut = fixture.Job(k_frontOnly);
    takeOut.takeOutPriceNm = -1;
    EXPECT_DEATH(RoutePasses(fixture.board, fixture.facts, store, takeOut), "a price below nothing");
    PassJob memory = fixture.Job(k_frontOnly);
    memory.memoryPriceNm = -1;
    EXPECT_DEATH(RoutePasses(fixture.board, fixture.facts, store, memory), "a price below nothing");
}

} // namespace
