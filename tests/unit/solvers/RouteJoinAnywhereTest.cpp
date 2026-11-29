// M7b-T10, join anywhere (the M7b plan's "The rule for T6 to T10", point 9): a search may start on copper
// already joined to its first pad and end on copper joined to its last, so a three-pad net is drawn as a T:
// the third pad's track ends on the middle of the first two pads' track, exactly on its centre line, and is
// far shorter than a track to a pad would be. With no marks the search goes from pad to pad as before;
// copper of the net that isn't marked is no end; a path that starts or ends on copper has no leg to that
// pad; the store says which copper is joined to a pad; and taking the trunk out opens both connections.

#include "HandBoards.hpp"
#include "perfboard/model/BoardBuilder.hpp"
#include "perfboard/solvers/PathSearch.hpp"
#include "perfboard/solvers/RouteCopper.hpp"
#include "perfboard/solvers/RoutePasses.hpp"
#include "perfboard/solvers/RoutePieces.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <gtest/gtest.h>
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

constexpr std::uint64_t k_frontOnly = 0b01;
// A cell's centre line: the grid's cells are 25 µm, so centres sit 12.5 µm off the round positions.
constexpr std::int64_t k_trunkYNm = 5'012'500;

// A 20 x 10 mm board with one net of three pads on F.Cu: A (2, 5), B (18, 5) and C (10, 9), each a 0.4 mm
// square. The work list is a tree from A: A to B, then A to C.
struct TeeBoard
{
    Board board = Build();
    RoutingFacts facts = Facts(board);
    std::vector<Connection> connections = {{NetIndex{0}, PadIndex{0}, PadIndex{1}},
                                           {NetIndex{0}, PadIndex{0}, PadIndex{2}}};
    std::vector<std::uint8_t> isTried = {1, 1};
    std::vector<std::uint32_t> order = {0, 1};
    std::vector<std::vector<Point>> ways = {{}, {}};

    [[nodiscard]] PassJob Job() const { return {connections, isTried, order, ways, k_frontOnly, 2'000'000}; }

    static Board Build()
    {
        BoardBuilder builder({"N0"});
        builder.SetOutlineBox(MmBox(0, 0, 20, 10));
        const std::vector<std::tuple<std::string, double, double>> pads = {
            {"A", 2.0, 5.0}, {"B", 18.0, 5.0}, {"C", 10.0, 9.0}};
        for (const auto& [name, x, y] : pads) {
            const PartIndex part = builder.AddPart(perfboard::solvers::test::Part(name, x, y, 1.0, 1.0));
            builder.AddPad({part, Mm(0, 0), NetIndex{0}, std::nullopt});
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

bool NeverStop()
{
    return false;
}

// A track of net 0 on F.Cu.
SearchCopper Track(const Point a, const Point b)
{
    SearchCopper track;
    track.net = NetIndex{0};
    track.a = a;
    track.b = b;
    track.widthNm = Nm(200'000);
    return track;
}

// The trunk as our writer makes it: along a row of cell centres, from over A to over B.
SearchCopper Trunk()
{
    return Track({Nm(2'012'500), Nm(k_trunkYNm)}, {Nm(18'012'500), Nm(k_trunkYNm)});
}

std::int64_t LengthNm(const SearchCopper& track)
{
    return std::abs((track.b.x - track.a.x).GetValue()) + std::abs((track.b.y - track.a.y).GetValue());
}

// From C (pad 2) to B (pad 1), with the given marks for `copper`.
std::optional<FoundPath> FindFromC(const TeeBoard& tee, const std::vector<SearchCopper>& copper,
                                   const std::vector<std::uint8_t>& marks)
{
    const std::vector<std::int64_t> prices(copper.size(), 0);
    PathQuery query{PadIndex{2}, PadIndex{1}, NetIndex{0}, k_frontOnly, {}, Nm(10'000'000), prices};
    query.joined = marks;
    PathSearch search(tee.board, tee.facts);
    return search.Find(query, copper);
}

// M7b-T11 (the T11 rule, point 6): the board's own copper is not on our grid. A fixed (locked) trunk at
// y = 5 mm runs along cell edges, so no cell centre lies on its centre line; a path still ends inside its
// copper, within a quarter of its width (50 µm) of the line. The same trunk not fixed (Loom's own) keeps
// T10's exact rule: it gives no end cell, and the path goes on to pad B.
TEST(RouteJoinAnywhereTest, APathEndsInsideAFixedTrackOffTheGrid)
{
    const TeeBoard tee;
    SearchCopper fixed = Track({Nm(2'000'000), Nm(5'000'000)}, {Nm(18'000'000), Nm(5'000'000)});
    fixed.isLocked = true;
    const std::optional<FoundPath> found = FindFromC(tee, {fixed}, {k_joinedToTo});
    ASSERT_TRUE(found.has_value());
    const FoundPath& joined = found.value_or(FoundPath{});
    ASSERT_TRUE(joined.toCopper.has_value());
    EXPECT_LE(std::abs(joined.corners.back().at.y.GetValue() - 5'000'000), 50'000);
    EXPECT_LT(joined.costNm, 4'500'000); // straight up, about 4 mm

    SearchCopper ours = fixed;
    ours.isLocked = false;
    const std::optional<FoundPath> toPad = FindFromC(tee, {ours}, {k_joinedToTo});
    ASSERT_TRUE(toPad.has_value());
    EXPECT_FALSE(toPad.value_or(FoundPath{}).toCopper.has_value());
}

TEST(RouteJoinAnywhereTest, APathEndsOnTheMiddleOfATrackJoinedToItsLastPad)
{
    const TeeBoard tee;
    const std::vector<SearchCopper> copper = {Trunk()};
    const std::optional<FoundPath> found = FindFromC(tee, copper, {k_joinedToTo});
    ASSERT_TRUE(found.has_value());
    const FoundPath& joined = found.value_or(FoundPath{});
    EXPECT_FALSE(joined.fromCopper.has_value()); // it starts at C
    ASSERT_TRUE(joined.toCopper.has_value());
    EXPECT_EQ(joined.toCopper.value_or(99), 0U);
    EXPECT_EQ(joined.corners.back().at.y.GetValue(), k_trunkYNm); // exactly on the trunk's centre line
    EXPECT_FALSE(joined.isToCentre);
    EXPECT_LT(joined.costNm, 4'500'000); // straight up, about 4 mm

    // With no marks, and with the trunk there but not marked: from pad to pad, as before.
    for (const std::vector<std::uint8_t>& marks :
         {std::vector<std::uint8_t>{}, std::vector<std::uint8_t>{0}}) {
        const FoundPath toPad = FindFromC(tee, copper, marks).value_or(FoundPath{});
        ASSERT_FALSE(toPad.corners.empty());
        EXPECT_FALSE(toPad.toCopper.has_value());
        EXPECT_GT(toPad.costNm, 8'000'000); // 8 mm across and 4 mm up
    }
}

TEST(RouteJoinAnywhereTest, APathStartsOnCopperJoinedToItsFirstPadAndHasNoLegThere)
{
    const TeeBoard tee;
    const std::vector<SearchCopper> copper = {Trunk()};
    const std::vector<std::int64_t> prices(copper.size(), 0);
    const std::vector<std::uint8_t> marks = {k_joinedToFrom};
    PathQuery query{PadIndex{1}, PadIndex{2}, NetIndex{0}, k_frontOnly, {}, Nm(10'000'000), prices};
    query.joined = marks;
    PathSearch search(tee.board, tee.facts);
    const std::optional<FoundPath> path = search.Find(query, copper);
    ASSERT_TRUE(path.has_value());
    const FoundPath& found = path.value_or(FoundPath{});
    ASSERT_TRUE(found.fromCopper.has_value());
    EXPECT_FALSE(found.toCopper.has_value());
    EXPECT_EQ(found.corners.front().at.y.GetValue(), k_trunkYNm);

    // Its copper starts at the path's first corner, on the trunk, with no leg from B's centre point; at C,
    // where it ends in the pad, the leg to the pad's centre point is there.
    const Connection pads{NetIndex{0}, PadIndex{1}, PadIndex{2}};
    const std::vector<SearchCopper> pieces = PathCopper(found, pads, tee.board, tee.facts);
    ASSERT_FALSE(pieces.empty());
    EXPECT_EQ(pieces.front().a, found.corners.front().at);
    EXPECT_EQ(pieces.back().b, tee.board.GetBoardPosition(PadIndex{2}));
}

TEST(RouteJoinAnywhereTest, TheStoreSaysWhichCopperIsJoinedToAPad)
{
    const TeeBoard tee;
    RouteCopper store(tee.board, tee.facts);
    static_cast<void>(store.Add(Track(Mm(2, 5), Mm(18, 5))));  // A to B
    static_cast<void>(store.Add(Track(Mm(10, 9), Mm(10, 7)))); // a stub up from C
    static_cast<void>(store.Add(Track(Mm(14, 5), Mm(14, 3)))); // a branch off the trunk
    EXPECT_EQ(store.LiveJoinedTo(PadIndex{0}), (std::vector<std::uint8_t>{1, 0, 1}));
    EXPECT_EQ(store.LiveJoinedTo(PadIndex{1}), (std::vector<std::uint8_t>{1, 0, 1}));
    EXPECT_EQ(store.LiveJoinedTo(PadIndex{2}), (std::vector<std::uint8_t>{0, 1, 0}));
}

TEST(RouteJoinAnywhereTest, AThreePadNetIsDrawnAsATee)
{
    const TeeBoard tee;
    RouteCopper store(tee.board, tee.facts);
    const PassJob job = tee.Job();
    RoutePasses passes(tee.board, tee.facts, store, job);

    passes.Run(NeverStop);

    EXPECT_TRUE(passes.GetLeft().empty());
    EXPECT_TRUE(store.AreJoined(PadIndex{0}, PadIndex{1}));
    EXPECT_TRUE(store.AreJoined(PadIndex{0}, PadIndex{2}));
    EXPECT_EQ(store.GetViaCount(), 0);
    // The copper made for A to C runs from C up to the trunk: about 4 mm, where a track to pad A would be
    // 8 mm across and 4 mm up; one of its pieces ends on the trunk's centre line, between the pads.
    std::int64_t branchNm = 0;
    bool endsOnTrunk = false;
    std::vector<PieceId> trunk;
    const std::span<const SearchCopper> live = store.GetLive();
    const std::span<const PieceId> ids = store.GetLiveIds();
    for (std::size_t i = 0; i < live.size(); ++i) {
        EXPECT_FALSE(store.IsLoose(ids[i])) << "piece " << ids[i].value;
        if (store.GetConnection(ids[i]) == 1) {
            branchNm += LengthNm(live[i]);
            for (const Point& end : {live[i].a, live[i].b}) {
                endsOnTrunk = endsOnTrunk || (end.y.GetValue() == k_trunkYNm && end.x > Nm(3'000'000) &&
                                              end.x < Nm(17'000'000));
            }
        } else {
            trunk.push_back(ids[i]);
        }
    }
    EXPECT_GT(branchNm, 3'500'000);
    EXPECT_LT(branchNm, 5'000'000);
    EXPECT_TRUE(endsOnTrunk);

    // The branch hangs on the trunk: with the trunk gone both connections are open (the rule's point 1).
    static_cast<void>(store.TakeOut(trunk));
    EXPECT_FALSE(store.AreJoined(PadIndex{0}, PadIndex{1}));
    EXPECT_FALSE(store.AreJoined(PadIndex{0}, PadIndex{2}));
}

// A track joined in its middle is made two that meet there (as KiCad's own router does), and put back as one.
TEST(RouteJoinAnywhereTest, ATrackIsSplitWhereAnotherJoinsItsMiddle)
{
    const TeeBoard tee;
    RouteCopper store(tee.board, tee.facts);
    const PieceId trunk = store.Add(Trunk(), 7);
    const CopperMark mark = store.Save();
    const Point middle{Nm(10'012'500), Nm(k_trunkYNm)};

    const std::array<PieceId, 2> halves = store.Split(trunk, middle);

    EXPECT_FALSE(store.IsIn(trunk));
    ASSERT_EQ(store.GetLive().size(), 2U);
    EXPECT_EQ(store.GetPiece(halves[0]).a, Trunk().a);
    EXPECT_EQ(store.GetPiece(halves[0]).b, middle);
    EXPECT_EQ(store.GetPiece(halves[1]).a, middle);
    EXPECT_EQ(store.GetPiece(halves[1]).b, Trunk().b);
    EXPECT_EQ(store.GetConnection(halves[0]), 7U); // the old piece's connection
    EXPECT_EQ(store.GetConnection(halves[1]), 7U);
    EXPECT_TRUE(store.AreJoined(PadIndex{0}, PadIndex{1}));
    EXPECT_FALSE(store.IsLoose(halves[0]));
    EXPECT_FALSE(store.IsLoose(halves[1]));
    // At one of its ends there is nothing to split.
    EXPECT_EQ(store.Split(halves[0], Trunk().a), (std::array<PieceId, 2>{halves[0], halves[0]}));

    store.PutBack(mark);
    ASSERT_EQ(store.GetLive().size(), 1U);
    EXPECT_TRUE(store.IsIn(trunk));
}

// The case that showed why the split is needed (M7b-T10's review): a slanted trunk from A (2, 2) to B
// (12, 12), and a pad C whose path ends on it with one short step. By KiCad's rule for a loose end the
// trunk, which reaches both ends of that step, held only the end nearer to one of its own ends: the wrong
// one. The try was never kept, in any pass. With the trunk split at the join, the join is at track ends.
TEST(RouteJoinAnywhereTest, APathThatEndsOnASlantedTrackWithAShortStepIsKept)
{
    BoardBuilder builder({"N0"});
    builder.SetOutlineBox(MmBox(0, 0, 14, 14));
    const std::vector<std::tuple<std::string, double, double>> pads = {
        {"A", 2.0, 2.0}, {"B", 12.0, 12.0}, {"C", 9.025, 5.0}};
    for (const auto& [name, x, y] : pads) {
        const PartIndex part = builder.AddPart(perfboard::solvers::test::Part(name, x, y, 1.0, 1.0));
        builder.AddPad({part, Mm(0, 0), NetIndex{0}, std::nullopt});
    }
    const Board board = builder.Build();
    const RoutingFacts facts = TeeBoard::Facts(board);
    RouteCopper store(board, facts);
    static_cast<void>(store.Add(Track({Nm(2'012'500), Nm(2'012'500)}, {Nm(12'012'500), Nm(12'012'500)})));
    ASSERT_TRUE(store.AreJoined(PadIndex{0}, PadIndex{1}));
    const std::vector<Connection> connections = {{NetIndex{0}, PadIndex{0}, PadIndex{1}},
                                                 {NetIndex{0}, PadIndex{0}, PadIndex{2}}};
    const std::vector<std::uint8_t> isTried = {1, 1};
    const std::vector<std::uint32_t> order = {0, 1};
    const std::vector<std::vector<Point>> ways = {{}, {}};
    const PassJob job{connections, isTried, order, ways, k_frontOnly, 2'000'000};
    RoutePasses passes(board, facts, store, job);

    passes.Run(NeverStop);

    EXPECT_TRUE(passes.GetLeft().empty());
    EXPECT_EQ(passes.GetCounts().drawnFirst, 1); // in the first pass, not after tries that weren't kept
    EXPECT_TRUE(store.AreJoined(PadIndex{0}, PadIndex{2}));
    std::size_t trunkPieces = 0;
    const std::span<const PieceId> ids = store.GetLiveIds();
    for (const PieceId piece : ids) {
        EXPECT_FALSE(store.IsLoose(piece)) << "piece " << piece.value;
        trunkPieces += store.GetConnection(piece) == k_noConnection ? 1U : 0U;
    }
    EXPECT_EQ(trunkPieces, 2U); // the trunk, split where C's track joins it
}

TEST(RouteJoinAnywhereTest, TheSameJobGivesTheSameCopperTwice)
{
    const auto run = [] {
        const TeeBoard tee;
        RouteCopper store(tee.board, tee.facts);
        const PassJob job = tee.Job();
        RoutePasses passes(tee.board, tee.facts, store, job);
        passes.Run(NeverStop);
        std::vector<std::array<std::int64_t, 4>> copper;
        for (const SearchCopper& piece : store.GetLive()) {
            copper.push_back(
                {piece.a.x.GetValue(), piece.a.y.GetValue(), piece.b.x.GetValue(), piece.b.y.GetValue()});
        }
        return copper;
    };
    EXPECT_EQ(run(), run());
}

} // namespace
