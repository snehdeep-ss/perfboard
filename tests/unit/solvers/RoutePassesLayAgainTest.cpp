// M7b-T12, the M7b plan's "T12 rule, part 2", A: drawn again at once, on small hand-made boards. Right after
// a kept try of a pass takes another net's copper out, each connection that opened gets one try to be drawn
// again, with every other net's copper a wall. It is kept with no more vias than before; if not, the store is
// as right after the take-out and the connection waits for its turn in the pass. The first pass never does
// it. The net's take-out count and the memory still rise.
//
// Also the via clean-up on the same boards: it moves no other net's copper, also where that would save vias
// (M7b-T13 took its negotiated try out: the M7b plan's "T13 rule", point 9, and the user's Q22 b).
//
// Seen while writing these: a try to draw again takes the cheapest path, and only then counts its vias. So a
// neighbour with a way round at no via, but a cheaper way with vias, is not drawn again (the cross board's
// net 1 would hop net 0 with two vias for 12.6 mm). The boards below keep net 1 on F.Cu with no via.

#include "HandBoards.hpp"
#include "perfboard/model/BoardBuilder.hpp"
#include "perfboard/model/RoutingWalls.hpp"
#include "perfboard/solvers/CopperTouch.hpp"
#include "perfboard/solvers/RoutePasses.hpp"
#include "perfboard/solvers/RoutePieces.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <iterator>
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

constexpr std::size_t k_front = 0;
constexpr std::size_t k_back = 1;
constexpr std::uint64_t k_frontOnly = 0b01;
constexpr std::uint64_t k_bothLayers = 0b11;
constexpr std::uint64_t k_frontPad = 0b1;   // KiCad's layer bits: F.Cu
constexpr std::uint64_t k_bothPads = 0b101; // F.Cu and B.Cu
constexpr std::int64_t k_viaPriceNm = 2'000'000;

// A pad of a net, a 0.4 mm square at (x, y) mm, on `layers` (KiCad's bits).
struct PadAt
{
    std::string name;
    double x = 0.0;
    double y = 0.0;
    std::uint32_t net = 0;
    std::uint64_t layers = k_frontPad;
};

// A wall: a pad of no net that covers `box` on `layers` (KiCad's bits). A hand-made board has no edge the
// search knows, so walls that keep a track from going round reach far past the board.
struct WallAt
{
    Box box;
    std::uint64_t layers = k_bothPads;
};

// A hand-made board on F.Cu and B.Cu with its routing facts and its work list. The pads come first, in the
// order given, then the walls. Tracks are 0.2 mm with 0.2 mm clearance, vias 0.6 mm with a 0.3 mm hole.
struct HandRoute
{
    HandRoute(const std::vector<std::string>& nets, const std::vector<PadAt>& pads,
              const std::vector<WallAt>& walls)
        : padList(pads), wallList(walls), board(Build(nets, pads, walls)), facts(Facts(board, pads, walls))
    {
    }

    // Connection from pad `from` to pad `to` (indices into the pads), tried, next in the plan's order.
    void Connect(const std::uint32_t from, const std::uint32_t to)
    {
        order.push_back(static_cast<std::uint32_t>(connections.size()));
        connections.push_back({NetIndex{padList.at(from).net}, PadIndex{from}, PadIndex{to}});
        isTried.push_back(1);
        ways.emplace_back();
    }

    [[nodiscard]] PassJob Job(const std::uint64_t layers) const
    {
        return {connections, isTried, order, ways, layers, k_viaPriceNm};
    }

    // Every pad's copper and every wall as the board's walls (model::RoutingWalls), for a search and an
    // exact check that see them all (a query given walls marks from them alone).
    [[nodiscard]] RoutingWalls PadWalls() const
    {
        RoutingWalls all;
        const auto layersOf = [](const std::uint64_t kicadBits) {
            return ((kicadBits & 0b1U) != 0 ? 0b01U : 0U) | ((kicadBits & 0b100U) != 0 ? 0b10U : 0U);
        };
        for (std::uint32_t p = 0; p < padList.size(); ++p) {
            Wall wall;
            wall.kind = WallKind::k_PadCopper;
            wall.shape.box =
                MmBox(padList[p].x - 0.2, padList[p].y - 0.2, padList[p].x + 0.2, padList[p].y + 0.2);
            wall.layers = layersOf(padList[p].layers);
            wall.net = NetIndex{padList[p].net};
            wall.pad = PadIndex{p};
            all.walls.push_back(wall);
        }
        for (const WallAt& at : wallList) {
            Wall wall;
            wall.kind = WallKind::k_PadCopper;
            wall.shape.box = at.box;
            wall.layers = layersOf(at.layers);
            all.walls.push_back(wall);
        }
        return all;
    }

    std::vector<PadAt> padList;
    std::vector<WallAt> wallList;
    Board board;
    RoutingFacts facts;
    std::vector<Connection> connections;
    std::vector<std::uint8_t> isTried;
    std::vector<std::uint32_t> order;
    std::vector<std::vector<Point>> ways;

    static Board Build(const std::vector<std::string>& nets, const std::vector<PadAt>& pads,
                       const std::vector<WallAt>& walls)
    {
        BoardBuilder builder(nets);
        builder.SetOutlineBox(MmBox(0, 0, 20, 10));
        for (const PadAt& pad : pads) {
            const PartIndex part =
                builder.AddPart(perfboard::solvers::test::Part(pad.name, pad.x, pad.y, 1.0, 1.0));
            builder.AddPad({part, Mm(0, 0), NetIndex{pad.net}, std::nullopt});
        }
        for (std::size_t w = 0; w < walls.size(); ++w) {
            const PartIndex part =
                builder.AddPart(perfboard::solvers::test::Part("W" + std::to_string(w), 0, 0, 0.2, 0.2));
            builder.AddPad({part, Mm(0, 0), std::nullopt, std::nullopt});
        }
        return builder.Build();
    }

    static RoutingFacts Facts(const Board& board, const std::vector<PadAt>& pads,
                              const std::vector<WallAt>& walls)
    {
        RoutingFacts made;
        for (const PadAt& pad : pads) {
            made.padLibCopper.push_back(MmBox(-0.2, -0.2, 0.2, 0.2));
            made.padCopperLayers.push_back(pad.layers);
        }
        for (const WallAt& wall : walls) {
            made.padLibCopper.push_back(wall.box); // its part sits at (0, 0)
            made.padCopperLayers.push_back(wall.layers);
        }
        made.copperLayers = {{0, "F.Cu", false}, {2, "B.Cu", false}};
        made.minimums.clearance = Nm(200'000);
        made.minimums.trackWidth = Nm(200'000);
        made.minimums.holeClearance = Nm(250'000);
        made.minimums.holeToHole = Nm(250'000);
        NetSizes sizes;
        sizes.trackWidth = Nm(200'000);
        sizes.clearance = Nm(200'000);
        sizes.viaDiameter = Nm(600'000);
        sizes.viaDrill = Nm(300'000);
        made.netSizes.assign(board.NetCount() * 2, sizes);
        made.netTrackLayers.assign(board.NetCount(), k_bothPads);
        made.netCanHaveVias.assign(board.NetCount(), 1);
        return made;
    }
};

// Walls that keep a vertical connection at x mm from going round its ends: from far above to y0, and from
// y1 to far below.
std::vector<WallAt> EndWalls(const double x, const double y0, const double y1)
{
    return {{MmBox(x - 0.1, -20, x + 0.1, y0)}, {MmBox(x - 0.1, y1, x + 0.1, 30)}};
}

// Walls left of (2, 5) mm and right of (18, 5) mm along y = 5: net 0's connection from A to B seals the
// board's middle, nothing goes round its ends.
std::vector<WallAt> SealingWalls()
{
    return {{MmBox(-30, 4.9, 1.75, 5.1)}, {MmBox(18.25, 4.9, 50, 5.1)}};
}

std::vector<WallAt> Joined(std::vector<WallAt> one, const std::vector<WallAt>& other)
{
    one.insert(one.end(), other.begin(), other.end());
    return one;
}

// Board "short": net 0 from A (2, 5) to B (18, 5), sealed at both ends; net 1 from D (10, 0.5), walled above,
// to E (10, 7), open below. Drawn first, net 0 runs straight and net 1 has no way across it. Net 1 drawn
// straight, net 0 has a way round below E. With `third`: net 2 from G (10, 7.7) to H (10, 9.5), walled
// below, closes that way. With `fourth`: net 3 from J (5, 3) to K (5, 8), which must cross net 0.
HandRoute ShortBoard(const bool third = false, const bool fourth = false)
{
    std::vector<PadAt> pads = {{"A", 2, 5, 0}, {"B", 18, 5, 0}, {"D", 10, 0.5, 1}, {"E", 10, 7, 1}};
    std::vector<WallAt> walls = Joined({{MmBox(9.9, -20, 10.1, 0.25)}}, SealingWalls());
    if (third) {
        pads.push_back({"G", 10, 7.7, 2});
        pads.push_back({"H", 10, 9.5, 2});
        walls.push_back({MmBox(9.9, 9.75, 10.1, 30)});
    }
    if (fourth) {
        pads.push_back({"J", 5, 3, 3});
        pads.push_back({"K", 5, 8, 3});
    }
    HandRoute made({"N0", "N1", "N2", "N3"}, pads, walls);
    made.Connect(0, 1);
    made.Connect(2, 3);
    if (third) {
        made.Connect(4, 5);
    }
    if (fourth) {
        made.Connect(third ? 6 : 4, third ? 7 : 5);
    }
    return made;
}

// Board "cross": net 0 from A (2, 5) to B (18, 5); net 1 from D (10, 0.5) to E (10, 9.5), walled above and
// below, so net 0 has no way round it. Net 1 (F.Cu only, no via) has a way round A unless `isSealed`.
HandRoute CrossBoard(const bool isSealed)
{
    std::vector<WallAt> walls = EndWalls(10, 0.25, 9.75);
    if (isSealed) {
        walls = Joined(walls, SealingWalls());
    }
    HandRoute made({"N0", "N1"}, {{"A", 2, 5, 0}, {"B", 18, 5, 0}, {"D", 10, 0.5, 1}, {"E", 10, 9.5, 1}},
                   walls);
    made.Connect(0, 1);
    made.Connect(2, 3);
    // Net 1 on F.Cu with no via: else, drawn again, its cheapest way hops net 0 with two vias (12.6 mm
    // against the way round A), and a try to draw again keeps no more vias than before.
    made.facts.netTrackLayers[1] = k_frontPad;
    made.facts.netCanHaveVias[1] = 0;
    return made;
}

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

// Net 0's connection (0) from (2, 5) to (18, 5) mm over to B.Cu between x0 and x1 mm and back: two vias.
void AddHop(RouteCopper& store, const double x0, const double x1)
{
    store.Add(Track(0, k_front, Mm(2, 5), Mm(x0, 5)), 0);
    store.Add(Via(0, Mm(x0, 5)), 0);
    store.Add(Track(0, k_back, Mm(x0, 5), Mm(x1, 5)), 0);
    store.Add(Via(0, Mm(x1, 5)), 0);
    store.Add(Track(0, k_front, Mm(x1, 5), Mm(18, 5)), 0);
}

bool NeverStop()
{
    return false;
}

// A piece in the store as a test compares it: its number, kind, layer, ends, net and connection.
using Piece = std::tuple<std::uint32_t, int, std::size_t, std::int64_t, std::int64_t, std::int64_t,
                         std::int64_t, std::uint32_t, std::uint32_t>;

// The store as it stands: every piece, in its order, and the via count.
struct Snapshot
{
    std::vector<Piece> pieces;
    std::int64_t vias = 0;

    bool operator==(const Snapshot&) const = default;
};

Snapshot SnapshotOf(const RouteCopper& store)
{
    Snapshot snapshot;
    const std::span<const SearchCopper> live = store.GetLive();
    const std::span<const PieceId> ids = store.GetLiveIds();
    for (std::size_t i = 0; i < live.size(); ++i) {
        snapshot.pieces.emplace_back(ids[i].value, static_cast<int>(live[i].kind), live[i].layer,
                                     live[i].a.x.GetValue(), live[i].a.y.GetValue(), live[i].b.x.GetValue(),
                                     live[i].b.y.GetValue(), live[i].net.value_or(NetIndex{}).value,
                                     store.GetConnection(ids[i]));
    }
    snapshot.vias = store.GetViaCount();
    return snapshot;
}

// The pieces of a snapshot that are not of `net`.
std::vector<Piece> OthersThan(const Snapshot& snapshot, const std::uint32_t net)
{
    std::vector<Piece> others;
    std::ranges::copy_if(snapshot.pieces, std::back_inserter(others),
                         [net](const Piece& piece) { return std::get<7>(piece) != net; });
    return others;
}

// No piece in the store is closer to another net's piece than allowed.
bool IsClean(const RouteCopper& store, const RoutingFacts& facts)
{
    return std::ranges::all_of(store.GetLive(), [&](const SearchCopper& piece) {
        return FindCopperInWay(std::vector{piece}, store, facts).others.empty();
    });
}

bool IsNoneLoose(const RouteCopper& store)
{
    return std::ranges::none_of(store.GetLiveIds(), [&store](const PieceId id) { return store.IsLoose(id); });
}

bool IsLayAgain(const TryOutcome outcome)
{
    return outcome == TryOutcome::k_LaidAgain || outcome == TryOutcome::k_NotLaidAgain;
}

// One try as a watcher was told of it.
using Told = std::tuple<std::uint32_t, std::int32_t, TryOutcome, std::int64_t, std::int32_t, std::int32_t>;

// Writes down every try, and for each "drawn again at once" try the store as it stood then. It also checks
// that no such try took other nets' copper out: their pieces are the same as at the try told just before.
class TryLog : public PassObserver
{
public:
    TryLog(const RouteCopper& store, const HandRoute& made, const RoutePasses& passes)
        : m_store(&store), m_made(&made), m_passes(&passes), m_last(SnapshotOf(store))
    {
    }

    void OnTry(const PassTry& ended) override
    {
        m_tries.emplace_back(ended.connection, ended.pass, ended.outcome, ended.costNm, ended.vias,
                             ended.refusals);
        m_moves.push_back(ended.move);
        const Snapshot now = SnapshotOf(*m_store);
        if (IsLayAgain(ended.outcome)) {
            const std::uint32_t net = m_made->connections[ended.connection].net.value;
            m_isOthersKept = m_isOthersKept && OthersThan(now, net) == OthersThan(m_last, net);
            m_layAgainStores.push_back(now);
            m_beforeLayAgain.push_back(m_last);
            m_memoryAtLayAgain.push_back(m_passes->GetMemoryConst().GetTotal());
        }
        m_last = now;
    }
    void OnRefusal(const PassRefusal& refused) override
    {
        m_refusals.emplace_back(refused.connection, refused.pass, refused.reason, refused.move);
    }

    // The tries of connection c in `pass`, by how they ended, in order.
    [[nodiscard]] std::vector<TryOutcome> Of(const std::uint32_t c, const std::int32_t pass) const
    {
        std::vector<TryOutcome> ends;
        for (const Told& told : m_tries) {
            if (std::get<0>(told) == c && std::get<1>(told) == pass) {
                ends.push_back(std::get<2>(told));
            }
        }
        return ends;
    }

    // The moves of connection c's tries in `pass` (M7b-T13), in order.
    [[nodiscard]] std::vector<TryMove> MovesOf(const std::uint32_t c, const std::int32_t pass) const
    {
        std::vector<TryMove> moves;
        for (std::size_t i = 0; i < m_tries.size(); ++i) {
            if (std::get<0>(m_tries[i]) == c && std::get<1>(m_tries[i]) == pass) {
                moves.push_back(m_moves[i]);
            }
        }
        return moves;
    }

    [[nodiscard]] const std::vector<Told>& GetTriesConst() const noexcept { return m_tries; }
    // Every refused piece as told: its connection, pass, reason and move.
    [[nodiscard]] const std::vector<std::tuple<std::uint32_t, std::int32_t, RefusalReason, TryMove>>&
    GetRefusalsConst() const noexcept
    {
        return m_refusals;
    }
    [[nodiscard]] const std::vector<Snapshot>& GetLayAgainStoresConst() const noexcept
    {
        return m_layAgainStores;
    }
    [[nodiscard]] const std::vector<Snapshot>& GetBeforeLayAgainConst() const noexcept
    {
        return m_beforeLayAgain;
    }
    [[nodiscard]] const std::vector<std::int64_t>& GetMemoryAtLayAgainConst() const noexcept
    {
        return m_memoryAtLayAgain;
    }
    [[nodiscard]] bool IsOthersKept() const noexcept { return m_isOthersKept; }

private:
    std::vector<Told> m_tries;
    std::vector<TryMove> m_moves; // by try, as m_tries
    std::vector<std::tuple<std::uint32_t, std::int32_t, RefusalReason, TryMove>> m_refusals;
    std::vector<Snapshot> m_layAgainStores; // the store as each lay-again try left it
    std::vector<Snapshot> m_beforeLayAgain; // the store when the try before it was told
    std::vector<std::int64_t> m_memoryAtLayAgain;
    bool m_isOthersKept = true;
    const RouteCopper* m_store;
    const HandRoute* m_made;
    const RoutePasses* m_passes;
    Snapshot m_last;
};

// ---- A. Drawn again at once ----

// Board "short" on F.Cu: the first pass draws net 0 straight; net 1 can't cross it. In pass 1 net 1 takes
// net 0 out; net 0 is drawn again at once round below E, with no via, in the same try. It is joined, not
// tried again in that pass, and nothing of it is loose.
TEST(RoutePassesLayAgainTest, AConnectionTakenOutIsDrawnAgainAtOnce)
{
    const HandRoute made = ShortBoard();
    RouteCopper store(made.board, made.facts);
    const PassJob job = made.Job(k_frontOnly);
    RoutePasses passes(made.board, made.facts, store, job);
    TryLog log(store, made, passes);
    passes.SetObserver(&log);

    passes.Run(NeverStop);

    EXPECT_EQ(passes.GetCounts().layAgainTries, 1);
    EXPECT_EQ(passes.GetCounts().laidAgain, 1);
    EXPECT_EQ(passes.GetCounts().passes, 1);
    EXPECT_EQ(log.Of(1, 1), std::vector<TryOutcome>{TryOutcome::k_Kept});
    EXPECT_EQ(log.Of(0, 1), std::vector<TryOutcome>{TryOutcome::k_LaidAgain}); // its only try in pass 1
    EXPECT_EQ(log.MovesOf(1, 1), std::vector<TryMove>{TryMove::k_Pass});
    EXPECT_EQ(log.MovesOf(0, 1), std::vector<TryMove>{TryMove::k_LayAgain});
    EXPECT_EQ(log.MovesOf(0, 0), std::vector<TryMove>{TryMove::k_FirstPass});
    EXPECT_TRUE(log.IsOthersKept());
    EXPECT_TRUE(passes.GetLeft().empty());
    EXPECT_TRUE(store.AreJoined(PadIndex{0}, PadIndex{1}));
    EXPECT_TRUE(store.AreJoined(PadIndex{2}, PadIndex{3}));
    EXPECT_EQ(store.GetViaCount(), 0);
    EXPECT_TRUE(IsNoneLoose(store));
    EXPECT_TRUE(IsClean(store, made.facts));
}

// The first pass takes nothing out, so it never draws anything again.
TEST(RoutePassesLayAgainTest, TheFirstPassNeverDrawsAgain)
{
    const HandRoute made = ShortBoard();
    RouteCopper store(made.board, made.facts);
    const PassJob job = made.Job(k_frontOnly);
    RoutePasses passes(made.board, made.facts, store, job);
    TryLog log(store, made, passes);
    passes.SetObserver(&log);

    ASSERT_TRUE(passes.RunFirstPass(NeverStop));

    EXPECT_EQ(passes.GetCounts().layAgainTries, 0);
    EXPECT_EQ(passes.GetCounts().laidAgain, 0);
    EXPECT_TRUE(log.GetLayAgainStoresConst().empty());
    EXPECT_EQ(passes.GetLeft(), std::vector<std::uint32_t>{1});
}

// The cross board, sealed, both layers (net 1 on F.Cu only, no via). The first pass draws net 0 straight;
// in pass 1 net 1 takes it out. Net 0 could only be joined again by hopping over net 1 with two vias, and it
// had none: it is not drawn again, and the store is exactly as right after the take-out (the same pieces
// with the same numbers). It waits for its turn in the pass, and there it hops (a via is cheaper than taking
// net 1 out again).
TEST(RoutePassesLayAgainTest, AConnectionThatWouldNeedMoreViasIsNotDrawnAgain)
{
    const HandRoute made = CrossBoard(true);
    RouteCopper store(made.board, made.facts);
    const PassJob job = made.Job(k_bothLayers);
    RoutePasses passes(made.board, made.facts, store, job);
    TryLog log(store, made, passes);
    passes.SetObserver(&log);

    ASSERT_TRUE(passes.RunFirstPass(NeverStop));
    ASSERT_EQ(passes.GetLeft(), std::vector<std::uint32_t>{1});
    ASSERT_TRUE(passes.RunPasses(NeverStop));

    EXPECT_EQ(passes.GetCounts().layAgainTries, 1);
    EXPECT_EQ(passes.GetCounts().laidAgain, 0);
    ASSERT_EQ(log.GetLayAgainStoresConst().size(), 1U);
    EXPECT_EQ(log.GetLayAgainStoresConst().front(),
              log.GetBeforeLayAgainConst().front()); // as right after the take-out
    EXPECT_EQ(log.Of(0, 1), (std::vector<TryOutcome>{TryOutcome::k_NotLaidAgain, TryOutcome::k_Kept}));
    const auto layAgain = std::ranges::find_if(log.GetTriesConst(), [](const Told& told) {
        return std::get<2>(told) == TryOutcome::k_NotLaidAgain;
    });
    ASSERT_NE(layAgain, log.GetTriesConst().end());
    EXPECT_EQ(std::get<4>(*layAgain), 2); // the path it found and put back: two vias
    EXPECT_TRUE(passes.GetLeft().empty());
    EXPECT_EQ(store.GetViaCount(), 2);
}

// Board "short" with net 2 under E: the only way back for net 0 crosses net 2's track. A try to draw again
// takes nothing out: net 0 is not drawn again, and net 2's copper is untouched.
TEST(RoutePassesLayAgainTest, ATryToDrawAgainTakesNothingOut)
{
    const HandRoute made = ShortBoard(true);
    RouteCopper store(made.board, made.facts);
    const PassJob job = made.Job(k_frontOnly);
    RoutePasses passes(made.board, made.facts, store, job);
    TryLog log(store, made, passes);
    passes.SetObserver(&log);

    ASSERT_TRUE(passes.RunFirstPass(NeverStop));
    ASSERT_EQ(passes.GetLeft(), std::vector<std::uint32_t>{1}); // net 2 is drawn straight
    passes.Run(NeverStop);

    ASSERT_FALSE(log.GetLayAgainStoresConst().empty());
    EXPECT_EQ(log.Of(0, 1).front(), TryOutcome::k_NotLaidAgain);
    EXPECT_EQ(log.GetLayAgainStoresConst().front(), log.GetBeforeLayAgainConst().front());
    EXPECT_TRUE(log.IsOthersKept()); // no try to draw again ever took other nets' copper out
    EXPECT_GE(passes.GetCounts().layAgainTries, 1);
}

// Net 0 is taken out and drawn again at once (board "short" with net 3, which must cross net 0 at x = 5 mm).
// The take-out still counts: the memory has risen when net 0 is drawn again, and net 3's try later in the
// same pass, through net 0's new copper, pays one take-out of net 0 (5 mm). Shown by the same job with no
// take-out price: the same path, 5 mm cheaper.
TEST(RoutePassesLayAgainTest, TheMemoryAndTheTakeOutPriceRiseThoughItWasDrawnAgain)
{
    const auto run = [](const std::int64_t takeOutPriceNm) {
        const HandRoute made = ShortBoard(false, true);
        RouteCopper store(made.board, made.facts);
        PassJob job = made.Job(k_frontOnly);
        job.takeOutPriceNm = takeOutPriceNm;
        RoutePasses passes(made.board, made.facts, store, job);
        TryLog log(store, made, passes);
        passes.SetObserver(&log);
        passes.Run(NeverStop);
        // Net 0 drawn again in pass 1, before net 3's first try there.
        const auto laid = std::ranges::find_if(log.GetTriesConst(), [](const Told& told) {
            return std::get<0>(told) == 0 && std::get<1>(told) == 1 &&
                   std::get<2>(told) == TryOutcome::k_LaidAgain;
        });
        const auto net3 = std::ranges::find_if(log.GetTriesConst(), [](const Told& told) {
            return std::get<0>(told) == 2 && std::get<1>(told) == 1 &&
                   std::get<2>(told) == TryOutcome::k_Kept;
        });
        EXPECT_NE(laid, log.GetTriesConst().end());
        EXPECT_NE(net3, log.GetTriesConst().end());
        EXPECT_LT(laid - log.GetTriesConst().begin(), net3 - log.GetTriesConst().begin());
        EXPECT_FALSE(log.GetMemoryAtLayAgainConst().empty());
        EXPECT_GT(log.GetMemoryAtLayAgainConst().empty() ? 0 : log.GetMemoryAtLayAgainConst().front(), 0);
        return std::pair(net3 == log.GetTriesConst().end() ? std::int64_t{0} : std::get<3>(*net3),
                         net3 == log.GetTriesConst().end() ? 0 : std::get<4>(*net3));
    };
    const auto [withPrice, viasWith] = run(5'000'000);
    const auto [withoutPrice, viasWithout] = run(0);
    EXPECT_EQ(viasWith, viasWithout);
    EXPECT_EQ(withPrice - withoutPrice, 5'000'000);
}

// The counts a test compares, in one list.
std::vector<std::int64_t> CountsOf(const PassCounts& counts)
{
    return {counts.drawnFirst,    counts.drawnInPasses, counts.passes,          counts.tries,
            counts.kept,          counts.searches,      counts.ownCheckRefused, counts.viasCleaned,
            counts.layAgainTries, counts.laidAgain};
}

// Two runs of the same job give the same store (the same pieces with the same numbers), the same counts and
// the same tries; on board "short" with nets 2 and 3, where nets are taken out and drawn again many times.
TEST(RoutePassesLayAgainTest, TheSameJobGivesTheSameDrawingCountsAndTriesTwice)
{
    const auto run = [] {
        const HandRoute made = ShortBoard(true, true);
        RouteCopper store(made.board, made.facts);
        const PassJob job = made.Job(k_frontOnly);
        RoutePasses passes(made.board, made.facts, store, job);
        TryLog log(store, made, passes);
        passes.SetObserver(&log);
        passes.Run(NeverStop);
        return std::tuple(SnapshotOf(store), CountsOf(passes.GetCounts()), log.GetTriesConst());
    };
    const auto first = run();
    EXPECT_GE(std::get<1>(first)[8], 1) << "no try to draw again: the test shows nothing";
    EXPECT_EQ(first, run());
}

// B418: a refusal inside "drawn again at once" is told with the pass of the try that opened the connection,
// not 0. Board "short" on F.Cu: in pass 1 net 1 takes net 0 out, and net 0's only way back runs below E. The
// exact check sees an F.Cu wall below E that the search does not, so every way back is refused. Those
// refusals (and the try's end, not drawn again after three refusals) say pass 1. The first pass refuses
// nothing on this board, so no refusal of net 0 says 0.
TEST(RoutePassesLayAgainTest, ARefusalWhileDrawingAgainCarriesItsPass)
{
    const HandRoute made = ShortBoard();
    RoutingWalls checkWalls;
    Wall hidden;
    hidden.kind = WallKind::k_PadCopper;
    hidden.shape.box = MmBox(9.9, 7.4, 10.1, 30);
    hidden.layers = 0b01;
    checkWalls.walls.push_back(hidden);
    const ShapeWalls exactCheck(checkWalls, made.facts);
    RouteCopper store(made.board, made.facts);
    const PassJob job = made.Job(k_frontOnly);
    RoutePasses passes(made.board, made.facts, store, job, &exactCheck);
    TryLog log(store, made, passes);
    passes.SetObserver(&log);

    passes.Run(NeverStop);

    ASSERT_GE(passes.GetCounts().layAgainTries, 1);
    ASSERT_FALSE(log.Of(0, 1).empty());
    EXPECT_EQ(log.Of(0, 1).front(), TryOutcome::k_NotLaidAgain);
    const auto ofNet0 = [&log](const std::int32_t pass) {
        return std::ranges::count_if(log.GetRefusalsConst(), [pass](const auto& refused) {
            return std::get<0>(refused) == 0 && std::get<1>(refused) == pass;
        });
    };
    EXPECT_GE(ofNet0(1), 1);
    EXPECT_EQ(ofNet0(0), 0);
    // M7b-T13: those of the try to draw it again say so (its own try later in pass 1 is refused too).
    EXPECT_GE(std::ranges::count_if(log.GetRefusalsConst(),
                                    [](const auto& refused) {
                                        return std::get<0>(refused) == 0 && std::get<1>(refused) == 1 &&
                                               std::get<3>(refused) == TryMove::k_LayAgain;
                                    }),
              1);
}

// ---- B. The via clean-up moves no other net's copper ----

// Board "cross", unsealed, both layers, with net 1 straight down on F.Cu (walled above and below) and net 0
// hopping it. With B (18, 5) on F.Cu, net 0 hops on B.Cu and back: two vias. With B on both layers, net 0
// goes down once and ends on B.Cu: one via. Either way the clean-up finds no way with no via (A is on F.Cu
// only, net 1 blocks F.Cu).
HandRoute HopBoard(const bool isOneVia)
{
    HandRoute made({"N0", "N1"},
                   {{"A", 2, 5, 0},
                    {"B", 18, 5, 0, isOneVia ? k_bothPads : k_frontPad},
                    {"D", 10, 0.5, 1},
                    {"E", 10, 9.5, 1}},
                   EndWalls(10, 0.25, 9.75));
    made.Connect(0, 1);
    made.Connect(2, 3);
    made.facts.netTrackLayers[1] = k_frontPad;
    made.facts.netCanHaveVias[1] = 0;
    return made;
}

// The hop board's copper: net 1 straight down, net 0 over it with one via or two.
void AddHopCopper(RouteCopper& store, const bool isOneVia)
{
    store.Add(Track(1, k_front, Mm(10, 0.5), Mm(10, 9.5)), 1);
    if (isOneVia) {
        store.Add(Track(0, k_front, Mm(2, 5), Mm(8, 5)), 0);
        store.Add(Via(0, Mm(8, 5)), 0);
        store.Add(Track(0, k_back, Mm(8, 5), Mm(18, 5)), 0);
    } else {
        AddHop(store, 8, 12);
    }
}

// The clean-up's try finds no way with no via, and that is all: net 1 is not moved, though moving it round A
// would save net 0's vias, and the store stays as it was. With one via and with two.
TEST(RoutePassesCleanUpTest, NoWayWithNoViaLeavesTheStoreAsItWas)
{
    for (const bool isOneVia : {true, false}) {
        const HandRoute made = HopBoard(isOneVia);
        RouteCopper store(made.board, made.facts);
        AddHopCopper(store, isOneVia);
        const Snapshot before = SnapshotOf(store);
        const PassJob job = made.Job(k_bothLayers);
        RoutePasses passes(made.board, made.facts, store, job);
        TryLog log(store, made, passes);
        passes.SetObserver(&log);
        passes.Run(NeverStop);
        EXPECT_EQ(passes.GetCounts().viasCleaned, 0) << isOneVia;
        EXPECT_EQ(SnapshotOf(store), before) << isOneVia;
        EXPECT_EQ(log.Of(0, k_cleanUpPass), std::vector<TryOutcome>{TryOutcome::k_NoPath}) << isOneVia;
        EXPECT_EQ(log.MovesOf(0, k_cleanUpPass), std::vector<TryMove>{TryMove::k_CleanUp}) << isOneVia;
        EXPECT_TRUE(log.Of(1, k_cleanUpPass).empty()) << isOneVia; // no neighbour was tried
    }
}

// The clean-up's try looks well to the side (its window is k_passReachNm, 10 mm; this board shows about
// 4.5 mm). Net 0 from A (2, 5) to B (18, 5), hopping to
// B.Cu with two vias under an F.Cu wall at x = 14 mm from y = 0.8 to 9.2 mm (the board's grid ends at y = 0
// and 10 mm). The try finds the way round the wall on F.Cu, about 4.5 mm to the side, with no via: kept. The
// via price is high, so the length rule allows the detour.
TEST(RoutePassesCleanUpTest, TheCleanUpFindsAWayRoundAWall)
{
    HandRoute made({"N0", "N1"}, {{"A", 2, 5, 0}, {"B", 18, 5, 0}},
                   {{MmBox(13.9, 0.8, 14.1, 9.2), k_frontPad}});
    made.Connect(0, 1);
    RouteCopper store(made.board, made.facts);
    AddHop(store, 8, 16);
    PassJob job = made.Job(k_bothLayers);
    job.viaCostNm = 20'000'000;
    RoutePasses passes(made.board, made.facts, store, job);
    TryLog log(store, made, passes);
    passes.SetObserver(&log);

    passes.Run(NeverStop);

    EXPECT_EQ(passes.GetCounts().viasCleaned, 2);
    EXPECT_EQ(store.GetViaCount(), 0);
    EXPECT_EQ(log.Of(0, k_cleanUpPass), std::vector<TryOutcome>{TryOutcome::k_Kept});
    EXPECT_EQ(log.MovesOf(0, k_cleanUpPass), std::vector<TryMove>{TryMove::k_CleanUp});
}

// A repair's clean-up is the clean-up, told as such. The cross board with every pad and wall as the board's
// walls, net 1 straight on F.Cu, net 0 hopping it: a ring put up on F.Cu over net 0's first track. The repair
// draws net 0 again (with vias: net 1 is in the way); its clean-up finds no way with no via and moves nothing
// else.
TEST(RoutePassesCleanUpTest, ARepairsCleanUpIsToldAsTheCleanUp)
{
    const HandRoute made = CrossBoard(false);
    RoutingWalls walls = made.PadWalls();
    const ShapeWalls exactCheck(walls, made.facts);
    RouteCopper store(made.board, made.facts);
    store.Add(Track(1, k_front, Mm(10, 0.5), Mm(10, 9.5)), 1);
    AddHop(store, 8, 12);
    PassJob job = made.Job(k_bothLayers);
    job.walls = &walls;
    RoutePasses passes(made.board, made.facts, store, job, &exactCheck);
    TryLog log(store, made, passes);
    passes.SetObserver(&log);

    Wall ring;
    ring.kind = WallKind::k_ThermalRing;
    ring.shape.box = MmBox(4, 4.5, 5, 5.5);
    ring.layers = 0b01;
    ring.net = NetIndex{1};
    ring.pad = PadIndex{2};
    ring.clearanceNm = Nm(300'000);
    walls.walls.push_back(ring);
    RoutingWalls added;
    added.walls.push_back(ring);
    const ShapeWalls newWalls(added, made.facts);
    RoutePasses::RepairCounts repair;
    ASSERT_TRUE(passes.RunRepair(NeverStop, newWalls, repair));

    EXPECT_EQ(repair.connectionsOpened, 1);
    EXPECT_EQ(repair.connectionsLeftOpen, 0);
    const std::optional<CopperChain> chain = store.FindChain(PadIndex{0}, PadIndex{1});
    EXPECT_TRUE(chain.has_value());
    EXPECT_GE(chain.has_value() ? chain->vias : 0, 1);
    EXPECT_FALSE(log.Of(0, k_cleanUpPass).empty()) << "the repair's clean-up tried net 0";
    EXPECT_EQ(log.Of(0, k_cleanUpPass).front(), TryOutcome::k_NoPath);
    // Its clean-up tries are plain ones; the repair is told by the trace's stage line, not by a move.
    for (const TryMove move : log.MovesOf(0, k_cleanUpPass)) {
        EXPECT_EQ(move, TryMove::k_CleanUp);
    }
    EXPECT_TRUE(log.GetLayAgainStoresConst().empty());
    EXPECT_TRUE(passes.GetLeft().empty());
}

} // namespace
