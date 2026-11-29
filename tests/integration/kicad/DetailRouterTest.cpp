// M7-T4 on a real board: Loom's drawing step (kicad::DetailRouter) on KiCad's multichannel demo as the
// engineer placed it (the route bar's control), its tracks cleared: every connection tried in a fixed order
// (solvers:: NetTrees), the share drawn and the time per connection printed; the board unchanged by the
// drawing; PNS's clock limits never fired; the tracks taken in by BoardEditor::ImportTracks with 0 copper
// errors after the refill; and the same tracks every time (a recorded hash, so across processes, and two
// loads in one process). M7-T11: a planned route with a via, and bad plans refused. A saved drawing put back
// exactly (Save, Restore). LoadCopper: DetailRouterLoadTest.cpp.

// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/DetailRouter.hpp"

#include "DetailRouterKit.hpp"
#include "perfboard/core/Hash.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardFingerprint.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/ModelBuilder.hpp"
#include "perfboard/kicad/PnsJointCheck.hpp"
#include "perfboard/kicad/RoutingReader.hpp"
#include "perfboard/kicad/TrackData.hpp"
#include "perfboard/solvers/NetTrees.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <functional>
#include <gtest/gtest.h>
#include <iostream>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>

namespace {

using perfboard::core::ErrorCode;
using perfboard::kicad::BoardEditor;
using perfboard::kicad::BoardFingerprint;
using perfboard::kicad::BoardInspector;
using perfboard::kicad::BoardLoader;
using perfboard::kicad::CheckViaRemovalSplitsJoint;
using perfboard::kicad::ComputeBoardFingerprint;
using perfboard::kicad::DetailRouter;
using perfboard::kicad::DrawConnection;
using perfboard::kicad::DrawLimits;
using perfboard::kicad::DrawMode;
using perfboard::kicad::DrawOutcome;
using perfboard::kicad::DrawTry;
using perfboard::kicad::ExistingTracks;
using perfboard::kicad::RoutingResult;
using perfboard::kicad::TrackData;
using perfboard::kicad::test::CodeOf;
using perfboard::kicad::test::Connections;
using perfboard::kicad::test::ControlBoard;
using perfboard::kicad::test::ExpectCleanAfterImport;
using perfboard::kicad::test::FirstThroughHoleConnection;
using perfboard::kicad::test::ThroughHoleConnection;

// The track list multichannel's control gives (a hash of every field, in CollectTracks' order), recorded when
// M7-T4 was built (KiCad 137344c0 with patches 0001-0009). Another value means the route changed: a KiCad
// upgrade, a patch, or our drawing code. Check the new route (this test's other checks, and the route bar),
// then record it.
constexpr std::uint64_t k_controlTracksHash = 0xc39294fac4f3bb55;

// Our placement of multichannel: the D1 demo's (job seed 1), with Freerouting's tracks on it.
std::filesystem::path OurBoard()
{
    return std::filesystem::path(PERFBOARD_REPO_ROOT) /
           "docs/demo/d1/boards/multichannel/multichannel_mixer-perfboard.kicad_pcb";
}

std::uint64_t HashTracks(const std::vector<TrackData>& tracks)
{
    std::string text;
    for (const TrackData& t : tracks) {
        text += std::format("{} {} {} {} {} {} {} {} {} {} {} {} {}\n", static_cast<int>(t.kind), t.net,
                            t.layer, t.endLayer, t.start.x.GetValue(), t.start.y.GetValue(),
                            t.mid.x.GetValue(), t.mid.y.GetValue(), t.end.x.GetValue(), t.end.y.GetValue(),
                            t.width.GetValue(), t.drill.GetValue(), t.isFree ? 1 : 0);
    }
    return perfboard::core::Fnv1a64(text);
}

struct Drawing
{
    std::vector<DrawTry> tries;
    std::vector<TrackData> tracks;
    double syncMs = 0.0;
    std::int64_t clusterTimeouts = -1;
    std::int64_t shoveTimeouts = -1;
    bool mayHaveHitTimeLimit = false;
};

Drawing Draw(BoardLoader& loaded, const std::vector<DrawConnection>& connections, const DrawLimits& limits,
             const DrawMode mode = DrawMode::k_Walkaround)
{
    DetailRouter router(loaded.GetBoard(), ExistingTracks::k_Clear, limits);
    Drawing drawing;
    drawing.tries = router.Draw(connections, mode);
    drawing.tracks = router.CollectTracks();
    drawing.syncMs = router.GetSyncMs();
    drawing.clusterTimeouts = router.GetClusterTimeouts();
    drawing.shoveTimeouts = router.GetShoveTimeouts();
    drawing.mayHaveHitTimeLimit = router.MayHaveHitTimeLimit();
    return drawing;
}

void PrintTries(const Drawing& drawing)
{
    std::map<std::string, int> outcomes;
    std::vector<double> ms;
    for (const DrawTry& attempt : drawing.tries) {
        ++outcomes[perfboard::kicad::DrawOutcomeName(attempt.outcome)];
        ms.push_back(attempt.durationMs);
    }
    std::ranges::sort(ms);
    const auto at = [&](const double share) {
        return ms[static_cast<std::size_t>(share * static_cast<double>(ms.size() - 1))];
    };
    std::cout << "[ draw ] " << drawing.tries.size() << " connections:";
    for (const auto& [outcome, count] : outcomes) {
        std::cout << " " << outcome << " " << count;
    }
    std::cout << std::format("; per try median {:.1f} ms, p99 {:.1f} ms, max {:.1f} ms; copy {:.1f} ms; "
                             "{} pieces\n",
                             at(0.5), at(0.99), ms.back(), drawing.syncMs, drawing.tracks.size());
}

TEST(DetailRouterControl, DrawsTheControlCleanlyAndTheSameEveryTime)
{
    BoardLoader loaded(ControlBoard());
    const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());
    const std::vector<DrawConnection> connections = Connections(loaded);
    ASSERT_EQ(connections.size(), 200U) << "multichannel's 200 connections (the route bar's count)";

    const Drawing drawing = Draw(loaded, connections, {.isCountingTimeouts = true});
    PrintTries(drawing);
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad) << "drawing changed the board";
    ASSERT_EQ(drawing.tries.size(), connections.size());
    EXPECT_EQ(drawing.clusterTimeouts, 0) << "a walk-around clock limit fired: it may have changed the route";
    EXPECT_EQ(drawing.shoveTimeouts, 0);
    // M7-T12b: a limit that fired implies a call that ran as long. (A slow call alone, on a loaded machine,
    // only says one may have: the count above says none did.)
    EXPECT_TRUE(drawing.clusterTimeouts == 0 || drawing.mayHaveHitTimeLimit);
    EXPECT_FALSE(drawing.tracks.empty());
    const std::uint64_t hash = HashTracks(drawing.tracks);
    std::cout << std::format("[ draw ] track list hash {:016x}\n", hash);
    EXPECT_EQ(hash, k_controlTracksHash) << "the route changed (see k_controlTracksHash)";

    ExpectCleanAfterImport(loaded, drawing.tracks, atLoad.hash);
}

// M7-T12s: this build carries KiCad patch 0010. Making a DetailRouter checks that KiCad's router never gives
// a new track a freed track's clearance (PnsCacheCheck.hpp); without the patch it throws k_Internal.
TEST(DetailRouterChecks, KiCadsClearanceCacheForgetsFreedItems)
{
    BoardLoader loaded(ControlBoard());
    EXPECT_NO_THROW(DetailRouter(loaded.GetBoard(), ExistingTracks::k_Clear));
}

// M7-T12p: this build carries KiCad patch 0011. A through via taken out of the router's copy leaves the F.Cu
// and B.Cu tracks that met on it apart (PnsJointCheck.hpp); without the patch the check throws k_Internal for
// both link orders (shown both ways, 2026-11-10). Making a DetailRouter runs it too.
TEST(DetailRouterChecks, ARemovedViaLeavesItsLayersApart)
{
    EXPECT_NO_THROW(CheckViaRemovalSplitsJoint());
}

// M7-T12c (kept from the rip-up's test when Loom 1.0's passes went, M7b-T8; the fallback puts back a try it
// doesn't keep): with 100 connections drawn, a saved drawing put back after 20 more are drawn in shove mode
// gives the same track list, with its joined pairs (drawing them again finds them joined).
TEST(DetailRouterSnapshot, ADrawingPutBackIsTheSameWithItsJoinedPairs)
{
    BoardLoader loaded(ControlBoard());
    DetailRouter router(loaded.GetBoard(), ExistingTracks::k_Clear);
    const std::vector<DrawConnection> connections = Connections(loaded);
    ASSERT_GT(connections.size(), 120U);
    const std::vector<DrawConnection> first(connections.begin(), connections.begin() + 100);
    static_cast<void>(router.Draw(first, DrawMode::k_Walkaround));
    const std::vector<TrackData> before = router.CollectTracks();
    ASSERT_FALSE(before.empty());

    perfboard::kicad::DrawSnapshot saved = router.Save();
    const std::vector<DrawConnection> more(connections.begin() + 100, connections.begin() + 120);
    static_cast<void>(router.Draw(more, DrawMode::k_Shove));
    EXPECT_NE(router.CollectTracks(), before) << "the test wants the drawing changed before Restore";
    router.Restore(std::move(saved));
    EXPECT_EQ(router.CollectTracks(), before);
    for (const DrawTry& again : router.Draw(first, DrawMode::k_Walkaround)) {
        EXPECT_NE(again.outcome, DrawOutcome::k_Drawn) << "a pair drawn before wasn't joined after Restore";
    }
    EXPECT_EQ(router.CollectTracks(), before);
}

// Long tier: shove mode on our placement (the demo's, seed 1). Shove can lose a segment of a branching net
// (B312), so the break check drops such routes (ADR-0020, point 5): what is kept is clean after the import.
TEST(DetailRouterShove, OurPlacementInShoveModeStaysClean)
{
    // Keyed on the folder, not the file: a board renamed here must still fail.
    if (!std::filesystem::is_directory(std::filesystem::path(PERFBOARD_REPO_ROOT) / "docs/demo")) {
        GTEST_SKIP() << "docs/demo/ is not in this tree (the public tree leaves it out)";
    }
    BoardLoader loaded(OurBoard());
    const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());
    const Drawing drawing =
        Draw(loaded, Connections(loaded), {.isCountingTimeouts = true}, DrawMode::k_Shove);
    PrintTries(drawing);
    std::int32_t dropped = 0;
    for (const DrawTry& attempt : drawing.tries) {
        dropped += attempt.droppedRoutes;
    }
    std::cout << "[ draw ] shove: " << dropped << " routes dropped by the break check\n";
    EXPECT_EQ(drawing.shoveTimeouts, 0);
    ExpectCleanAfterImport(loaded, drawing.tracks, atLoad.hash);
}

// Long tier: the board opened twice in one process gives the same tracks (B188's lesson: memory order).
TEST(DetailRouterRepeat, TwoLoadsGiveTheSameTracks)
{
    std::vector<std::vector<TrackData>> tracks;
    for (int load = 0; load < 2; ++load) {
        BoardLoader loaded(ControlBoard());
        tracks.push_back(Draw(loaded, Connections(loaded), {}).tracks);
    }
    EXPECT_EQ(tracks[0], tracks[1]);
}

// Long tier: the timeout count works (the user's M7-T2 answer Q4 a): at a 10 ms walk-around limit it fires.
TEST(DetailRouterLimits, ALowWalkaroundLimitIsCounted)
{
    BoardLoader loaded(ControlBoard());
    const Drawing drawing =
        Draw(loaded, Connections(loaded), {.clusterTimeoutMs = 10, .isCountingTimeouts = true});
    std::cout << "[ draw ] at a 10 ms limit: " << drawing.clusterTimeouts << " walk-around timeouts\n";
    EXPECT_GT(drawing.clusterTimeouts, 0);
    // M7-T12b: a limit that fired means a call ran at least as long, so the free yes/no says it may have.
    EXPECT_TRUE(drawing.mayHaveHitTimeLimit);
}

// M7-T12f: a planned connection reversed runs from its last pad to its first, starting on the layer it would
// have ended on, through the same waypoints backwards, each going on with the layer the route had before it.
TEST(DetailRouterPlanned, AReversedConnectionRunsBackOnTheSameLayers)
{
    const auto at = [](const std::int64_t mm) {
        return perfboard::kicad::PointNm{perfboard::core::Nm(mm * 1'000'000), perfboard::core::Nm(0)};
    };
    DrawConnection forward;
    forward.from = perfboard::model::PadIndex{3};
    forward.to = perfboard::model::PadIndex{7};
    forward.layer = 0;                                        // F.Cu
    forward.waypoints = {{at(1), 0}, {at(2), 2}, {at(3), 2}}; // a bend, a via to B.Cu, a bend
    forward.snapReach = perfboard::core::Nm(500'000);
    const DrawConnection back = perfboard::kicad::ReversedConnection(forward);
    EXPECT_EQ(back.from.value, 7U);
    EXPECT_EQ(back.to.value, 3U);
    EXPECT_EQ(back.layer, 2); // it ended on B.Cu
    ASSERT_EQ(back.waypoints.size(), 3U);
    EXPECT_EQ(back.waypoints[0].at, at(3));
    EXPECT_EQ(back.waypoints[0].layer, 2);
    EXPECT_EQ(back.waypoints[1].at, at(2));
    EXPECT_EQ(back.waypoints[1].layer, 0); // the via back to F.Cu
    EXPECT_EQ(back.waypoints[2].at, at(1));
    EXPECT_EQ(back.waypoints[2].layer, 0);
    EXPECT_EQ(back.snapReach, forward.snapReach);
}

// M7-T11: a planned connection follows its plan: here a two-pad net of through-hole pads, started on F.Cu
// with a via halfway to B.Cu; drawn with one via, its tracks on both layers, clean after the import.
TEST(DetailRouterPlanned, APlannedRouteChangesLayerByAVia)
{
    BoardLoader loaded(ControlBoard());
    const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());
    const std::optional<ThroughHoleConnection> found = FirstThroughHoleConnection(loaded);
    ASSERT_TRUE(found.has_value());
    const ThroughHoleConnection pair = found.value_or(ThroughHoleConnection{});
    DrawConnection planned = pair.connection;
    planned.layer = 0; // F.Cu
    planned.waypoints = {{{perfboard::core::Nm((pair.from.x.GetValue() + pair.to.x.GetValue()) / 2),
                           perfboard::core::Nm((pair.from.y.GetValue() + pair.to.y.GetValue()) / 2)},
                          2}}; // a via to B.Cu halfway
    planned.snapReach = perfboard::core::Nm(1'000'000);
    DetailRouter router(loaded.GetBoard(), ExistingTracks::k_Clear);
    const std::vector<DrawTry> tries = router.Draw(std::vector{planned}, DrawMode::k_Walkaround);
    ASSERT_EQ(tries.size(), 1U);
    EXPECT_EQ(tries[0].outcome, DrawOutcome::k_Drawn);
    EXPECT_TRUE(tries[0].isPlanned);
    EXPECT_FALSE(tries[0].isStuckNearEnd); // M7-T12f: a drawn route never is
    EXPECT_EQ(tries[0].vias, 1);
    const std::vector<TrackData> tracks = router.CollectTracks();
    const auto count = [&tracks](const auto& test) { return std::ranges::count_if(tracks, test); };
    EXPECT_EQ(count([](const TrackData& t) { return t.kind == perfboard::kicad::TrackKind::k_Via; }), 1);
    EXPECT_GT(count([](const TrackData& t) {
                  return t.kind != perfboard::kicad::TrackKind::k_Via && t.layer == 0;
              }),
              0);
    EXPECT_GT(count([](const TrackData& t) {
                  return t.kind != perfboard::kicad::TrackKind::k_Via && t.layer == 2;
              }),
              0);
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad) << "drawing changed the board";
    ExpectCleanAfterImport(loaded, tracks, atLoad.hash);
}

// M7-T11: a plan the drawing can't follow (a via where the route stands: no place to put it, the snap reach
// 0) fails cleanly, and the drawing goes on: the same connection with no plan is drawn next.
TEST(DetailRouterPlanned, APlanThatCantBeFollowedFailsAndTheNextConnectionDraws)
{
    BoardLoader loaded(ControlBoard());
    const std::optional<ThroughHoleConnection> found = FirstThroughHoleConnection(loaded);
    ASSERT_TRUE(found.has_value());
    const ThroughHoleConnection pair = found.value_or(ThroughHoleConnection{});
    DrawConnection stuck = pair.connection;
    stuck.layer = 0;
    stuck.waypoints = {{{pair.from.x, pair.from.y}, 2}}; // a via on the first pad's own place
    DetailRouter router(loaded.GetBoard(), ExistingTracks::k_Clear);
    const std::vector<DrawTry> failed = router.Draw(std::vector{stuck}, DrawMode::k_Walkaround);
    ASSERT_EQ(failed.size(), 1U);
    EXPECT_EQ(failed[0].outcome, DrawOutcome::k_Failed);
    EXPECT_FALSE(
        failed[0].isStuckNearEnd); // M7-T12f: it stopped at its via, before following its plan to the end
    EXPECT_TRUE(router.CollectTracks().empty()) << "a failed route left copper";
    const std::vector<DrawTry> drawn = router.Draw(std::vector{pair.connection}, DrawMode::k_Walkaround);
    ASSERT_EQ(drawn.size(), 1U);
    EXPECT_EQ(drawn[0].outcome, DrawOutcome::k_Drawn);
    EXPECT_FALSE(drawn[0].isPlanned);
    EXPECT_FALSE(router.CollectTracks().empty());
}

// A bad connection draws nothing; and only one DetailRouter may live at a time.
TEST(DetailRouterChecks, BadConnectionsDrawNothing)
{
    BoardLoader loaded(ControlBoard());
    const perfboard::kicad::ModelBuildResult built = perfboard::kicad::BuildModel(loaded.GetBoard());
    const perfboard::model::Board& model = built.model;
    const std::vector<perfboard::solvers::Connection> trees = perfboard::solvers::NetTrees(model);
    ASSERT_GE(trees.size(), 2U);
    std::optional<perfboard::model::PadIndex> netless;
    for (std::uint32_t pad = 0; pad < model.PadCount() && !netless; ++pad) {
        if (!model.GetNet({pad})) {
            netless = perfboard::model::PadIndex{pad};
        }
    }
    const DrawConnection good{trees[0].from, trees[0].to};
    std::vector<std::pair<std::string, DrawConnection>> bad = {
        {"a pad the board hasn't", {trees[0].from, {static_cast<std::uint32_t>(model.PadCount())}}},
        {"the same pad twice", {trees[0].from, trees[0].from}},
        {"pads on two nets", {trees[0].from, trees.back().to}},
    };
    if (netless) {
        bad.push_back(
            {"a pad with no net", {*netless, *netless == trees[0].from ? trees[0].to : trees[0].from}});
    }
    // M7-T11: bad plans.
    const auto plan = [&good](const std::int32_t layer,
                              const std::vector<perfboard::kicad::DrawWaypoint>& waypoints,
                              const std::int64_t reachNm) {
        DrawConnection connection = good;
        connection.layer = layer;
        connection.waypoints = waypoints;
        connection.snapReach = perfboard::core::Nm(reachNm);
        return connection;
    };
    const perfboard::kicad::PointNm here{perfboard::core::Nm(100'000'000), perfboard::core::Nm(100'000'000)};
    const perfboard::kicad::PointNm far{BoardEditor::k_maxReachNm + perfboard::core::Nm(1),
                                        perfboard::core::Nm(0)};
    bad.emplace_back("a plan on a layer that isn't copper", plan(1, {}, 0));
    bad.emplace_back("a plan on a layer the board hasn't", plan(4, {}, 0));
    bad.emplace_back("a waypoint on a layer that isn't copper", plan(0, {{here, 3}}, 0));
    bad.emplace_back("a waypoint out of reach", plan(0, {{far, 0}}, 0));
    bad.emplace_back("a negative snap reach", plan(0, {{here, 0}}, -1));
    bad.emplace_back("a snap reach over its limit",
                     plan(0, {{here, 0}}, perfboard::kicad::k_maxSnapReach.GetValue() + 1));
    const perfboard::kicad::PointNm edge{BoardEditor::k_maxReachNm, perfboard::core::Nm(0)};
    bad.emplace_back("a waypoint that snapping could move out of reach", plan(0, {{edge, 0}}, 1));
    bad.emplace_back("waypoints with no layer to start on", plan(-1, {{here, 0}}, 0));
    DetailRouter router(loaded.GetBoard(), ExistingTracks::k_Clear);
    for (const auto& [what, connection] : bad) {
        const std::vector<DrawConnection> list = {good, connection};
        EXPECT_EQ(CodeOf([&] { static_cast<void>(router.Draw(list, DrawMode::k_Walkaround)); }),
                  ErrorCode::k_InvalidArgument)
            << what;
        EXPECT_TRUE(router.CollectTracks().empty()) << what << ": something was drawn";
    }
    EXPECT_EQ(CodeOf([&] { const DetailRouter second(loaded.GetBoard(), ExistingTracks::k_Clear); }),
              ErrorCode::k_Conflict);
}

} // namespace
