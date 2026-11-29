// The route step through the Session (D1-T13, D1-T14) on real boards, with the pinned Freerouting: route,
// undo and redo across placement edits, a replay from the journal file that never runs Freerouting (D1 exit
// check 12), the same DSN after an undo (BACKLOG B148), the board's own tracks kept by default (B153), and
// every refusal changing nothing (exit check 15: a missing router, a time budget, a session KiCad can't take
// in). The routed board is ecc83 (Freerouting about 5 s; it ships fully routed, so most tests route it from
// an empty board); scripts/smoke.sh routes multichannel.
//
// scripts/test.sh fetches the pinned Freerouting first (scripts/get-freerouting.sh).
//
// License: GPL-3.0-or-later (links KiCad).

#include "TestBoards.hpp"
#include "perfboard/kernel/JsonCodec.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/ScratchFolder.hpp"
#include "perfboard/kicad/SpecctraRouter.hpp"
#include "perfboard/kicad/TrackData.hpp"
#include "perfboard/model/Digest.hpp"
#include "perfboard/solvers/RoutePasses.hpp"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <gtest/gtest.h>
#include <iostream>
#include <malloc.h>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>

namespace {

using perfboard::core::Nm;
using perfboard::kicad::BoardFingerprint;
using perfboard::kicad::FootprintInfo;
using namespace perfboard::kernel;

const std::filesystem::path& RepoRootConst()
{
    static const std::filesystem::path root(PERFBOARD_REPO_ROOT);
    return root;
}

SessionOptions Options(const std::filesystem::path& launcher)
{
    SessionOptions options{"test", "test", /* shouldFingerprintEntries */ true};
    options.routerLauncher = launcher;
    return options;
}

std::filesystem::path Freerouting()
{
    return perfboard::kicad::FreeroutingIn(RepoRootConst() / "build/tools");
}

std::filesystem::path Ecc83()
{
    return perfboard::test_boards::FindTestBoard("ecc83-pp").path;
}

// Moves the first footprint 1 mm to the right: a placement edit before and after the route.
Transaction MoveFirstPart(const Session& session, const std::int64_t byNm)
{
    const FootprintInfo footprint = session.ListFootprints().front();
    Transaction move;
    move.intent = "nudge";
    move.ops.push_back({"m",
                        "nudge",
                        {},
                        PlaceAt{{ItemRef::Kind::k_Uuid, footprint.id},
                                {footprint.placement.anchor.x + Nm(byNm), footprint.placement.anchor.y},
                                footprint.placement.angle,
                                Side::k_Unspecified}});
    return move;
}

// Moves the first resistor 10 mm down, still on the board, so its tracks no longer reach its pads (ecc83's
// R1: 1 connection unrouted; a few millimetres sideways along its tracks leave it connected).
Transaction MoveFirstResistor(const Session& session)
{
    for (const FootprintInfo& footprint : session.ListFootprints()) {
        if (footprint.refdes.starts_with("R")) {
            Transaction move;
            move.intent = "move a resistor off its tracks";
            move.ops.push_back(
                {"m",
                 "move",
                 {},
                 PlaceAt{{ItemRef::Kind::k_Uuid, footprint.id},
                         {footprint.placement.anchor.x, footprint.placement.anchor.y + Nm(10'000'000)},
                         footprint.placement.angle,
                         Side::k_Unspecified}});
            return move;
        }
    }
    ADD_FAILURE() << "the board has no resistor";
    return {};
}

// A Freerouting job with one change: Freerouting by name, since Loom is the default (M7b-T16). Jobs are
// built this way, not from a brace list: GCC warns about a list that leaves out `allowedLayers`, a list with
// no "{}" initializer of its own.
RouteRequest Job(const std::function<void(RouteRequest&)>& change)
{
    RouteRequest job;
    job.router = k_freeroutingName;
    change(job);
    return job;
}

// A Freerouting route from an empty board (D1-T14's clear_existing): the board's own tracks are replaced.
RouteRequest FromEmpty(const std::optional<std::uint64_t> expectRevision, const std::string& intent)
{
    RouteRequest request;
    request.router = k_freeroutingName;
    request.expectRevision = expectRevision;
    request.intent = intent;
    request.timeBudgetMs = 120'000;
    request.clearExisting = true;
    return request;
}

std::string CodeOf(const RouteResult& result)
{
    return result.apply.transactionError.value_or(ErrorInfo{}).code;
}

bool IsJobFolderGone()
{
    const std::filesystem::path folder = perfboard::kicad::ScratchFolder::ProcessFolder("route-jobs");
    return !std::filesystem::exists(folder) || std::filesystem::is_empty(folder);
}

TEST(SessionRouteTest, RouteUndoRedoAndReplayFromTheFileAreExact)
{
    std::string line; // the journal as `run` prints it
    BoardFingerprint atEnd;
    {
        Session session(Ecc83(), Options(Freerouting()));
        const BoardFingerprint atLoad = session.GetHeaderConst().loadFingerprint;
        ASSERT_TRUE(session.Apply(MoveFirstPart(session, 1'000'000)).isCommitted); // rev 1
        const BoardFingerprint moved = session.ComputeFingerprint();

        const RouteResult routed = session.Route(FromEmpty(1, "route it")); // rev 2
        ASSERT_TRUE(routed.apply.isCommitted) << routed.apply.transactionError.value_or(ErrorInfo{}).message;
        ASSERT_TRUE(routed.report.has_value());
        const RouteReport report = routed.report.value_or(RouteReport{});
        EXPECT_GT(report.createdItems, 0);
        EXPECT_TRUE(IsJobFolderGone());
        const JournalEntry& route = session.GetJournalConst().GetEntriesConst().back();
        EXPECT_EQ(route.kind, JournalEntry::Kind::k_Route);
        EXPECT_EQ(route.router.outputSha256, report.run.outputSha256);
        const auto& step = std::get<RoutingStep>(route.undo.front());
        EXPECT_EQ(step.summary.createdIds.front(), perfboard::kicad::EngineItemId(atLoad.hash, 2, 0));
        const BoardFingerprint afterRoute = session.ComputeFingerprint();
        std::cout << "[ route ] ecc83: export " << routed.timing.exportMs << " ms, Freerouting "
                  << routed.timing.routerMs << " ms, import " << routed.timing.importMs << " ms, "
                  << report.createdItems << " created, " << report.removedItems << " removed\n";

        ASSERT_TRUE(session.Apply(MoveFirstPart(session, 500'000)).isCommitted); // rev 3
        const BoardFingerprint movedAgain = session.ComputeFingerprint();

        // Back to the load across both kinds: three steps (placement, routing, placement).
        const ApplyResult undone = session.Undo(0, "all back"); // rev 4
        ASSERT_TRUE(undone.isCommitted);
        EXPECT_EQ(session.GetJournalConst().GetEntriesConst().back().undo.size(), 3U);
        EXPECT_EQ(undone.netsNotRestored, 0);
        EXPECT_EQ(undone.routingMismatches, 0);
        EXPECT_EQ(session.ComputeFingerprint(), atLoad);
        // Redo, step by step.
        ASSERT_TRUE(session.Undo(3, "redo all").isCommitted); // rev 5
        EXPECT_EQ(session.ComputeFingerprint(), movedAgain);
        ASSERT_TRUE(session.Undo(2, "back to the route").isCommitted); // rev 6
        EXPECT_EQ(session.ComputeFingerprint(), afterRoute);
        ASSERT_TRUE(session.Undo(1, "before the route").isCommitted); // rev 7
        EXPECT_EQ(session.ComputeFingerprint(), moved);

        // B148: after the undo the board exports the same DSN, and Freerouting gives the same session.
        const RouteResult again = session.Route(FromEmpty(std::nullopt, "route again")); // rev 8
        ASSERT_TRUE(again.report.has_value());
        const RouteReport reportAgain = again.report.value_or(RouteReport{});
        EXPECT_EQ(reportAgain.run.dsnSha256, report.run.dsnSha256);
        EXPECT_EQ(reportAgain.run.outputSha256, report.run.outputSha256);

        line = JournalLine(session.GetHeaderConst(), session.GetJournalConst(), session.ComputeFingerprint());
        atEnd = session.ComputeFingerprint();
    } // one board per process: the session is gone before the replay loads the board again

    // Replay from the journal file, with no router at all: ROUTE entries are taken in from their session
    // text.
    const ParsedJournal parsed = ParseJournalLine(line);
    ASSERT_TRUE(parsed.loaded.has_value()) << parsed.error;
    const LoadedJournal loaded = parsed.loaded.value_or(LoadedJournal{});
    const ReplayResult replay = Session::Replay(Ecc83(), loaded.header, loaded.journal);
    EXPECT_FALSE(replay.error.has_value()) << replay.error.value_or(ErrorInfo{}).message;
    EXPECT_EQ(replay.entriesReplayed, 8);
    EXPECT_EQ(replay.fingerprint, atEnd);
}

// The session text without its first wire: the whole "(wire ...)", brackets balanced, so KiCad still reads
// it.
std::string WithoutOneWire(std::string session)
{
    const std::size_t wire = session.find("(wire");
    if (wire == std::string::npos) {
        ADD_FAILURE() << "the session has no wire";
        return session;
    }
    std::size_t end = wire;
    for (int depth = 0; end < session.size(); ++end) {
        if (session[end] == '(') {
            ++depth;
        } else if (session[end] == ')' && --depth == 0) {
            ++end; // past the wire's own ')'
            break;
        }
    }
    session.erase(wire, end - wire);
    return session;
}

// D1-T14 (B153, the user's answer: keep): by default the board's own tracks stay exactly, with their IDs, and
// only what is missing is routed; undo takes back only what the route added.
TEST(SessionRouteTest, TheBoardsOwnTracksAreKeptByDefault)
{
    Session session(Ecc83(), Options(Freerouting()));
    ASSERT_TRUE(session.Apply(MoveFirstResistor(session)).isCommitted); // rev 1: its tracks now miss its pads
    const BoardFingerprint moved = session.ComputeFingerprint();
    const std::int64_t unroutedBefore = session.GetMetricsConst().unconnected;
    ASSERT_GT(unroutedBefore, 0);

    const RouteResult kept = session.Route(Job([](RouteRequest& job) { // rev 2
        job.intent = "finish the routing";
        job.timeBudgetMs = 120'000;
    }));
    ASSERT_TRUE(kept.apply.isCommitted) << kept.apply.transactionError.value_or(ErrorInfo{}).message;
    const RouteReport report = kept.report.value_or(RouteReport{});
    EXPECT_EQ(report.run.existing, perfboard::kicad::ExistingTracks::k_Keep);
    EXPECT_EQ(report.removedItems, 0);
    EXPECT_EQ(report.unroutedBefore, unroutedBefore);
    EXPECT_LE(report.unroutedAfter, unroutedBefore);
    EXPECT_GT(report.connections, 0);
    EXPECT_TRUE(std::ranges::any_of(report.run.dsnEdits, [](const std::string& edit) {
        return edit.find("kept as fixed wiring") != std::string::npos;
    }));
    const auto& step = std::get<RoutingStep>(session.GetJournalConst().GetEntriesConst().back().undo.front());
    EXPECT_TRUE(step.summary.removedIds.empty());
    EXPECT_EQ(std::ssize(step.summary.createdIds), report.createdItems);

    ASSERT_TRUE(session.Undo(1, "take the route back").isCommitted); // rev 3
    EXPECT_EQ(session.ComputeFingerprint(), moved);
}

// Replay re-imports a ROUTE entry's session (Q1 a): a changed session is caught by its recorded sha256, and
// one whose sha256 was changed with it by the routing summary.
TEST(SessionRouteTest, AnotherSessionTextIsAReplayDifference)
{
    std::optional<JournalHeader> header;
    std::optional<Journal> journal;
    {
        Session session(Ecc83(), Options(Freerouting()));
        ASSERT_TRUE(session.Route(FromEmpty(std::nullopt, "")).apply.isCommitted);
        header = session.GetHeaderConst();
        journal = session.GetJournalConst();
    }
    const auto replayWith = [&](const bool isHashChangedToo) {
        Journal tampered;
        for (JournalEntry entry : journal->GetEntriesConst()) {
            entry.session = WithoutOneWire(entry.session);
            if (isHashChangedToo) {
                entry.router.outputSha256 = perfboard::kicad::Sha256Hex(entry.session);
            }
            tampered.Append(std::move(entry));
        }
        return Session::Replay(Ecc83(), *header, tampered);
    };
    const ReplayResult changed = replayWith(false);
    EXPECT_EQ(changed.error.value_or(ErrorInfo{}).code, error_code::k_replayDiffers);
    EXPECT_NE(changed.error.value_or(ErrorInfo{}).message.find("doesn't match the sha256"), std::string::npos)
        << changed.error.value_or(ErrorInfo{}).message;
    EXPECT_EQ(changed.entriesReplayed, 0);

    const ReplayResult rehashed = replayWith(true);
    EXPECT_EQ(rehashed.error.value_or(ErrorInfo{}).code, error_code::k_replayDiffers);
    EXPECT_NE(rehashed.error.value_or(ErrorInfo{}).message.find("routed items ended up different"),
              std::string::npos)
        << rehashed.error.value_or(ErrorInfo{}).message;
    EXPECT_EQ(rehashed.entriesReplayed, 0);
}

// A session KiCad can't take in is refused after its report is started: the report then describes the board
// as it still is (1 connection unrouted after a resistor moved off its tracks), never as fully routed. No
// Freerouting run: the session is handed over the way replay hands one over.
TEST(SessionRouteTest, ARefusedSessionReportsTheBoardAsItIs)
{
    Session session(Ecc83(), Options(Freerouting()));
    ASSERT_TRUE(session.Apply(MoveFirstResistor(session)).isCommitted);
    const perfboard::kicad::BoardMetrics before = session.GetMetricsConst();
    ASSERT_EQ(before.unconnected, 1);
    const BoardFingerprint moved = session.ComputeFingerprint();

    const std::string broken = "(session broken)";
    perfboard::kicad::RouterRun run;
    run.outputSha256 = perfboard::kicad::Sha256Hex(broken);
    const RouteResult result = session.ImportRoute(run, broken, "", std::nullopt);
    EXPECT_EQ(CodeOf(result), error_code::k_routerFailed);
    EXPECT_FALSE(result.apply.isCommitted);
    ASSERT_TRUE(result.report.has_value());
    const RouteReport report = result.report.value_or(RouteReport{});
    EXPECT_EQ(report.unroutedBefore, 1);
    EXPECT_EQ(report.unroutedAfter, 1);
    EXPECT_EQ(report.routedLength, before.routedLength);
    EXPECT_EQ(report.vias, before.vias);
    EXPECT_LT(Completion(report), 1.0);
    EXPECT_EQ(session.GetHeadRevision(), 1U);
    EXPECT_EQ(session.ComputeFingerprint(), moved);
}

TEST(SessionRouteTest, MissingRouterIsUnavailableAndChangesNothing)
{
    Session session(Ecc83(), Options(RepoRootConst() / "build/tools/no-such-router/bin/freerouting"));
    const BoardFingerprint atLoad = session.ComputeFingerprint();
    const RouteResult result = session.Route(Job([](RouteRequest&) {}));
    EXPECT_EQ(CodeOf(result), error_code::k_routerUnavailable);
    EXPECT_NE(result.apply.transactionError.value_or(ErrorInfo{}).hint.find("scripts/get-freerouting.sh"),
              std::string::npos);
    EXPECT_FALSE(result.apply.isCommitted);
    EXPECT_FALSE(result.report.has_value());
    EXPECT_EQ(session.GetHeadRevision(), 0U);
    EXPECT_EQ(session.ComputeFingerprint(), atLoad);
}

// The unrouted multichannel demo needs about 22 s: a 1.5 s budget stops it.
TEST(SessionRouteTest, TheTimeBudgetStopsTheRouteAndChangesNothing)
{
    Session session(RepoRootConst() /
                        "third_party/kicad/demos/multichannel/multichannel_mixer-unrouted.kicad_pcb",
                    Options(Freerouting()));
    const BoardFingerprint atLoad = session.ComputeFingerprint();
    const RouteResult result = session.Route(Job([](RouteRequest& job) { job.timeBudgetMs = 1500; }));
    EXPECT_EQ(CodeOf(result), error_code::k_routerTimeout);
    EXPECT_FALSE(result.apply.isCommitted);
    EXPECT_EQ(session.GetHeadRevision(), 0U);
    EXPECT_EQ(session.ComputeFingerprint(), atLoad);
    EXPECT_TRUE(IsJobFolderGone());
}

// Checked before Freerouting starts: the launcher is missing here, so getting past the checks would answer
// ROUTER_UNAVAILABLE instead.
TEST(SessionRouteTest, BadRequestsAreRefusedBeforeFreeroutingStarts)
{
    SessionOptions options = Options(RepoRootConst() / "build/tools/no-such-router/bin/freerouting");
    options.maxJournalEntries = 1;
    Session session(Ecc83(), options);
    EXPECT_EQ(CodeOf(session.Route(Job([](RouteRequest& job) { job.maxPasses = -1; }))),
              error_code::k_invalidJob);
    EXPECT_EQ(CodeOf(session.Route(Job([](RouteRequest& job) { job.maxPasses = k_maxRoutePasses + 1; }))),
              error_code::k_invalidJob);
    EXPECT_EQ(CodeOf(session.Route(Job([](RouteRequest& job) { job.timeBudgetMs = -5; }))),
              error_code::k_invalidJob);
    EXPECT_EQ(CodeOf(session.Route(Job([](RouteRequest& job) { job.expectRevision = 4; }))),
              error_code::k_staleRevision);
    EXPECT_EQ(CodeOf(session.Route(Job([](RouteRequest& job) { job.branchId = "draft"; }))),
              error_code::k_unknownBranch);
    EXPECT_EQ(CodeOf(session.Route(
                  Job([](RouteRequest& job) { job.intent = std::string(k_maxTextBytes + 1, 'x'); }))),
              error_code::k_textTooLong);
    ASSERT_TRUE(session.Apply(MoveFirstPart(session, 1'000'000)).isCommitted);
    EXPECT_EQ(CodeOf(session.Route(Job([](RouteRequest&) {}))), error_code::k_journalFull);
    EXPECT_EQ(session.GetHeadRevision(), 1U);
}

// --- Loom (M7-T5, ADR-0020): our router through the Session, on ecc83 (a few seconds). No Freerouting runs:
// the launcher is missing on purpose, so a Loom job that reached Freerouting would answer ROUTER_UNAVAILABLE.

std::filesystem::path NoFreerouting()
{
    return RepoRootConst() / "build/tools/no-such-router/bin/freerouting";
}

RouteRequest Loom(const std::optional<std::uint64_t> expectRevision, const std::string& intent,
                  const std::vector<std::int32_t>& layers = {})
{
    RouteRequest request = FromEmpty(expectRevision, intent);
    request.router = k_loomName;
    request.allowedLayers = layers;
    return request;
}

// The route bar's copper error types (D1c, KiCad's DRC names).
const std::vector<std::string>& CopperTypes()
{
    static const std::vector<std::string> types = {
        "clearance", "shorting_items", "tracks_crossing", "hole_clearance", "track_dangling", "via_dangling",
        "copper_edge_clearance", "track_width", "holes_co_located",
        // M7b's exit check 4: what a router's own vias can break, and a pad whose spokes to its pour are cut
        // off (bartable.py's COPPER_TYPES; `starved_thermal` since M7b-T10b's repair, BACKLOG B383, B387).
        "starved_thermal", "hole_to_hole", "via_diameter", "annular_width", "drill_out_of_range"};
    return types;
}

// Whether one of the finding's items is one `isOne` picks: every item KiCad names (B441). Where KiCad names
// two, as for the copper types above, these are the two the test read before (its "main" and "aux").
template <typename TPick>
bool NamesAny(const perfboard::kicad::BoardInspector::DrcViolation& found, const TPick& isOne)
{
    return std::ranges::any_of(found.items, [&isOne](const auto& item) { return isOne(item.id); });
}

// M7-T12j (BACKLOG B361): no two vias of a net stand on one spot. Checked on the track list itself: KiCad's
// DRC skips its co-located holes check on a board whose hole-to-hole minimum is 0 (One-Air-Max).
void ExpectNoStackedVias(const std::vector<perfboard::kicad::TrackData>& tracks)
{
    std::vector<std::tuple<std::string, std::int64_t, std::int64_t>> viaPlaces;
    for (const perfboard::kicad::TrackData& track : tracks) {
        if (track.kind == perfboard::kicad::TrackKind::k_Via) {
            viaPlaces.emplace_back(track.net, track.start.x.GetValue(), track.start.y.GetValue());
        }
    }
    ASSERT_FALSE(viaPlaces.empty()) << "no via at all: nothing was checked";
    std::ranges::sort(viaPlaces);
    EXPECT_TRUE(std::ranges::adjacent_find(viaPlaces) == viaPlaces.end()) << "two vias of a net on one spot";
}

// Every connection lands in exactly one of Loom's counts (M7-T11); the limits aren't counted unless asked
// (M7-T12b).
void ExpectLoomCountsAddUp(const RouteResult& routed)
{
    ASSERT_TRUE(routed.loom.has_value());
    const LoomStats stats = routed.loom.value_or(LoomStats{});
    const RouteReport report = routed.report.value_or(RouteReport{});
    // M7b-T8, Loom 2.0: the first pass, the passes' gain, the fallback's gain, what is left, what the layers
    // leave no way.
    EXPECT_EQ(stats.drawnPlanned + stats.drawnRipUp + stats.drawnFallback + stats.failed + stats.notTried,
              report.connections);
    // drawnRipUp is the passes' gain; the best drawing kept never joins fewer, and only a try draws. Each
    // try is a path the search found, kept or put back; each try needs a search. M7b-T10b: a thermal repair
    // takes one off for each connection it opened and left open.
    EXPECT_GE(stats.drawnRipUp, -stats.thermalRedrawnLeft);
    EXPECT_GE(stats.thermalRedrawnLeft, 0);
    EXPECT_LE(stats.thermalRedrawnLeft, stats.failed);
    EXPECT_TRUE(stats.ripUpTries > 0 || stats.drawnRipUp == 0) << "a gain with no try";
    EXPECT_LE(stats.ripUpPasses, perfboard::solvers::k_passCount);
    EXPECT_EQ(stats.searchKept + stats.searchRefused, stats.ripUpTries);
    EXPECT_GE(stats.searches, stats.ripUpTries);
    // A path the exact check refused was searched for; each refusal has one reason.
    EXPECT_LE(stats.ownCheckRefused, stats.searches);
    EXPECT_EQ(stats.refusedByWalls + stats.refusedByCopper + stats.refusedByOwnVia, stats.ownCheckRefused);
    // The fallback's gain is no more than its tries, bar connections a kept try joined by chance; with no
    // try there is no gain.
    EXPECT_GE(stats.drawnFallback, 0);
    EXPECT_TRUE(stats.fallbackTries > 0 || stats.drawnFallback == 0) << "a gain with no try";
    EXPECT_FALSE(stats.isRipUpCutShort) << "no test route has a time budget that runs out";
    EXPECT_EQ(stats.walkaroundLimitsFired, -1);
    EXPECT_EQ(stats.shoveLimitsFired, -1);
}

std::string JournalOf(Session& session)
{
    return JournalLine(session.GetHeaderConst(), session.GetJournalConst(), session.ComputeFingerprint());
}

TEST(SessionLoomTest, LoomRouteUndoRedoAndReplayAreExact)
{
    std::string line;
    BoardFingerprint atEnd;
    {
        Session session(Ecc83(), Options(NoFreerouting()));
        const BoardFingerprint atLoad = session.GetHeaderConst().loadFingerprint;
        const std::uint64_t modelAtLoad = perfboard::model::Digest(session.GetModelConst());
        const RouteResult routed = session.Route(Loom(0, "route it with Loom")); // rev 1
        ASSERT_TRUE(routed.apply.isCommitted) << routed.apply.transactionError.value_or(ErrorInfo{}).message;
        ExpectLoomCountsAddUp(routed);
        const RouteReport report = routed.report.value_or(RouteReport{});
        EXPECT_GT(report.createdItems, 0);
        EXPECT_GT(report.removedItems, 0) << "ecc83's own tracks were cleared";
        const JournalEntry& route = session.GetJournalConst().GetEntriesConst().back();
        EXPECT_EQ(route.router.router, k_loomName);
        EXPECT_EQ(route.router.version, k_loomVersion);
        EXPECT_EQ(static_cast<std::int64_t>(route.tracks.size()), report.createdItems);
        EXPECT_TRUE(route.session.empty());
        EXPECT_EQ(route.router.outputSha256, perfboard::kicad::Sha256Hex(TracksText(route.tracks)));
        std::cout << "[ loom ] ecc83: copy " << routed.timing.exportMs << " ms, drawing "
                  << routed.timing.routerMs << " ms, import " << routed.timing.importMs << " ms, "
                  << report.createdItems << " created, " << report.unroutedAfter << " of "
                  << report.connections << " unrouted\n";
        const BoardFingerprint afterRoute = session.ComputeFingerprint();
        ASSERT_TRUE(session.Undo(0, "take it back").isCommitted); // rev 2
        EXPECT_EQ(session.ComputeFingerprint(), atLoad);
        EXPECT_EQ(perfboard::model::Digest(session.GetModelConst()), modelAtLoad); // BACKLOG B375
        ASSERT_TRUE(session.Undo(1, "again").isCommitted);                         // rev 3
        EXPECT_EQ(session.ComputeFingerprint(), afterRoute);
        line = JournalOf(session);
        atEnd = session.ComputeFingerprint();
    }
    // The same job in a new session gives the same journal (the copper and its IDs).
    {
        Session session(Ecc83(), Options(NoFreerouting()));
        ASSERT_TRUE(session.Route(Loom(0, "route it with Loom")).apply.isCommitted);
        ASSERT_TRUE(session.Undo(0, "take it back").isCommitted);
        ASSERT_TRUE(session.Undo(1, "again").isCommitted);
        EXPECT_EQ(JournalOf(session), line);
    }
    // Replay takes the tracks in again from the file, and never draws.
    const ParsedJournal parsed = ParseJournalLine(line);
    ASSERT_TRUE(parsed.loaded.has_value()) << parsed.error;
    const LoadedJournal loaded = parsed.loaded.value_or(LoadedJournal{});
    const ReplayResult replay = Session::Replay(Ecc83(), loaded.header, loaded.journal);
    EXPECT_FALSE(replay.error.has_value()) << replay.error.value_or(ErrorInfo{}).message;
    EXPECT_EQ(replay.entriesReplayed, 3);
    EXPECT_EQ(replay.fingerprint, atEnd);

    // The route entry changed in the file: replay says so, and takes nothing in.
    const auto replayChanged = [&loaded](const std::function<void(JournalEntry&)>& change) {
        std::vector<JournalEntry> entries = loaded.journal.GetEntriesConst();
        change(entries.front());
        Journal tampered;
        for (JournalEntry& entry : entries) {
            tampered.Append(std::move(entry));
        }
        return Session::Replay(Ecc83(), loaded.header, tampered);
    };
    ASSERT_FALSE(loaded.journal.GetEntriesConst().front().tracks.empty());
    const ReplayResult wider = replayChanged([](JournalEntry& route) { // its hash no longer matches
        route.tracks.front().width = route.tracks.front().width + Nm(1);
    });
    EXPECT_EQ(wider.error.value_or(ErrorInfo{}).code, error_code::k_replayDiffers);
    EXPECT_EQ(wider.entriesReplayed, 0);
    const ReplayResult rippedUp = replayChanged( // Loom never rips up the board's tracks (M7b-T11)
        [](JournalEntry& route) { route.router.existing = perfboard::kicad::ExistingTracks::k_RipUp; });
    EXPECT_EQ(rippedUp.error.value_or(ErrorInfo{}).code, error_code::k_replayDiffers);
    EXPECT_NE(rippedUp.error.value_or(ErrorInfo{}).message.find("must keep or clear"), std::string::npos)
        << rippedUp.error.value_or(ErrorInfo{}).message;
}

// allowed_layers [0]: every track Loom draws is on F.Cu, and there is no via.
TEST(SessionLoomTest, AllowedLayersKeepEveryTrackOnThem)
{
    Session session(Ecc83(), Options(NoFreerouting()));
    const RouteResult routed = session.Route(Loom(0, "F.Cu only", {0}));
    ASSERT_TRUE(routed.apply.isCommitted) << routed.apply.transactionError.value_or(ErrorInfo{}).message;
    const JournalEntry& route = session.GetJournalConst().GetEntriesConst().back();
    ASSERT_FALSE(route.tracks.empty());
    EXPECT_EQ(route.router.allowedLayers, (std::vector<std::int32_t>{0}));
    for (const perfboard::kicad::TrackData& track : route.tracks) {
        EXPECT_EQ(track.layer, 0);
        EXPECT_NE(track.kind, perfboard::kicad::TrackKind::k_Via);
    }
    EXPECT_EQ(routed.report.value_or(RouteReport{}).vias, 0);
}

// M7b-T8 (the user's Q15 c, Q17 a and Q18 a): the job's switch for the fallback. On ecc83 with F.Cu only
// (some connections are left) the fallback, switched on, tries them; switched off it tries none, what the
// passes did is the same, and the journal says which it was. A job that says nothing gets the default
// (k_isLoomFallbackOnByDefault), whichever it is. With both layers nothing is left, so the fallback has
// nothing to try and the route is the same either way.
TEST(SessionLoomTest, TheFallbackSwitchedOffTriesNothing)
{
    const auto route = [](const std::optional<bool> fallback, const std::vector<std::int32_t>& layers) {
        Session session(Ecc83(), Options(NoFreerouting()));
        RouteRequest job = Loom(0, "the fallback switched", layers);
        job.loomFallback = fallback;
        const RouteResult routed = session.Route(job);
        EXPECT_TRUE(routed.apply.isCommitted) << routed.apply.transactionError.value_or(ErrorInfo{}).message;
        ExpectLoomCountsAddUp(routed);
        return std::pair{routed.loom.value_or(LoomStats{}),
                         session.GetJournalConst().GetEntriesConst().back()};
    };
    const auto [on, onEntry] = route(true, {0});
    ASSERT_GT(on.fallbackTries, 0) << "nothing for the fallback to try: the switch was not checked";
    EXPECT_EQ(onEntry.router.loomFallback, std::optional<bool>(true));
    const auto [off, offEntry] = route(false, {0});
    EXPECT_EQ(off.fallbackTries, 0);
    EXPECT_EQ(off.drawnFallback, 0);
    EXPECT_EQ(offEntry.router.loomFallback, std::optional<bool>(false));
    EXPECT_EQ(off.drawnPlanned, on.drawnPlanned);
    EXPECT_EQ(off.drawnRipUp, on.drawnRipUp);
    EXPECT_EQ(off.failed, on.failed + on.drawnFallback);
    const auto [unset, unsetEntry] = route(std::nullopt, {0});
    EXPECT_EQ(unsetEntry.router.loomFallback, std::optional<bool>(k_isLoomFallbackOnByDefault));
    EXPECT_EQ(unset, k_isLoomFallbackOnByDefault ? on : off);
    EXPECT_EQ(unsetEntry.tracks, k_isLoomFallbackOnByDefault ? onEntry.tracks : offEntry.tracks);

    const auto [bothOn, bothOnEntry] = route(true, {});
    const auto [bothOff, bothOffEntry] = route(false, {});
    ASSERT_EQ(bothOn.failed, 0) << "ecc83 on both layers left something: pick a board with nothing left";
    EXPECT_EQ(bothOn.fallbackTries, 0);
    EXPECT_EQ(bothOff, bothOn);
    EXPECT_EQ(bothOffEntry.tracks, bothOnEntry.tracks);
    EXPECT_EQ(bothOffEntry.router.outputSha256, bothOnEntry.router.outputSha256);
    EXPECT_EQ(bothOnEntry.router.loomFallback, std::optional<bool>(true));
}

// M7-T12b: a check run counts the time limits fired (SessionOptions::isCountingTimeLimits); counting changes
// nothing else: the same journal as with no count.
TEST(SessionLoomTest, CountingTimeLimitsChangesOnlyTheCount)
{
    const auto journalOf = [](const bool isCounting) {
        SessionOptions options = Options(NoFreerouting());
        options.isCountingTimeLimits = isCounting;
        Session session(Ecc83(), options);
        const RouteResult routed = session.Route(Loom(0, "route it with Loom"));
        EXPECT_TRUE(routed.apply.isCommitted) << routed.apply.transactionError.value_or(ErrorInfo{}).message;
        const LoomStats stats = routed.loom.value_or(LoomStats{});
        EXPECT_EQ(stats.walkaroundLimitsFired, isCounting ? 0 : -1);
        EXPECT_EQ(stats.shoveLimitsFired, isCounting ? 0 : -1);
        EXPECT_FALSE(routed.report.value_or(RouteReport{}).run.mayHaveHitTimeLimit);
        return JournalOf(session);
    };
    const std::string notCounted = journalOf(false);
    const std::string counted = journalOf(true);
    EXPECT_EQ(notCounted, counted);
}

// M7b-T7: the cross-check (SessionOptions::isCrossCheckingLoom) checks every piece of the finished route and
// changes nothing else: the same journal as with it off, the count only when asked, and in the route's line.
// Written only against "route, ask for the cross-check, read the line", whatever Loom's stages are.
TEST(SessionLoomTest, TheCrossCheckChangesNoRouteAndIsInTheLine)
{
    const auto routeWith = [](const bool isCrossChecking, std::string& line) {
        SessionOptions options = Options(NoFreerouting());
        options.isCrossCheckingLoom = isCrossChecking;
        Session session(Ecc83(), options);
        const RouteResult routed = session.Route(Loom(0, "route it with Loom"));
        EXPECT_TRUE(routed.apply.isCommitted) << routed.apply.transactionError.value_or(ErrorInfo{}).message;
        const LoomStats stats = routed.loom.value_or(LoomStats{});
        EXPECT_EQ(stats.crossCheck.has_value(), isCrossChecking);
        if (stats.crossCheck) {
            EXPECT_TRUE(stats.crossCheck->error.empty()) << stats.crossCheck->error;
            EXPECT_GT(stats.crossCheck->pieces, 0);
            EXPECT_EQ(stats.crossCheck->differences.size(), 0U); // Loom's routes keep KiCad's clearances
        }
        line = RouteResultLine(routed);
        return JournalOf(session);
    };
    std::string lineOff;
    std::string lineOn;
    const std::string off = routeWith(false, lineOff);
    const std::string on = routeWith(true, lineOn);
    EXPECT_EQ(off, on);
    EXPECT_EQ(lineOff.find("cross_check"), std::string::npos);
    EXPECT_NE(lineOn.find(R"("cross_check":{"differences":0,"list":[])"), std::string::npos) << lineOn;
}

// M7b-T2: Loom's trace (SessionOptions::loomTracePath) changes no route: on ecc83 with F.Cu only (so some
// connections are left, and the end-of-run look runs) the route's report, Loom's counts and the journal are
// the same with it off and on. The trace has its first line, its stages, a "left" and a look for each
// connection left, and KiCad's own list with the route's hash. M7b-T12: one `moves` line with the new
// moves' counts, each a whole number (not their values: they move with tuning).
TEST(SessionLoomTest, TheTraceChangesNoRouteAndSaysWhatWasLeft)
{
    const std::filesystem::path file = std::filesystem::temp_directory_path() /
                                       ("perfboard-session-trace-" + std::to_string(::getpid()) + ".jsonl");
    std::filesystem::remove(file);
    const auto route = [&file](const bool isTraced) {
        SessionOptions options = Options(NoFreerouting());
        if (isTraced) {
            options.loomTracePath = file;
        }
        Session session(Ecc83(), options);
        const RouteResult routed = session.Route(Loom(0, "F.Cu only", {0}));
        EXPECT_TRUE(routed.apply.isCommitted) << routed.apply.transactionError.value_or(ErrorInfo{}).message;
        return std::pair{routed, JournalOf(session)};
    };
    const auto [off, offJournal] = route(false);
    const auto [on, onJournal] = route(true);
    const auto withoutTimes = [](RouteResult routed) { // the times differ from run to run
        routed.timing = {};
        routed.apply.durationMs = 0.0;
        routed.apply.modelSyncMs = 0.0;
        return RouteResultLine(routed);
    };
    EXPECT_EQ(withoutTimes(off), withoutTimes(on));
    EXPECT_EQ(off.loom, on.loom);
    EXPECT_EQ(offJournal, onJournal);
    const std::int64_t left = off.loom.value_or(LoomStats{}).failed;
    ASSERT_GT(left, 0) << "nothing left: the look was not checked";
    std::ifstream in(file);
    std::map<std::string, std::int64_t> events;
    std::string kicadLeft;
    std::string routeLine;
    std::string movesLine;
    for (std::string line; std::getline(in, line);) {
        const std::size_t start = line.find(R"("ev":")") + 6;
        ++events[line.substr(start, line.find('"', start) - start)];
        if (line.starts_with(R"({"ev":"kicad_left")")) {
            kicadLeft = line;
        }
        if (line.starts_with(R"({"ev":"route")")) {
            routeLine = line;
        }
        if (line.starts_with(R"({"ev":"moves")")) {
            movesLine = line;
        }
    }
    std::filesystem::remove(file);
    EXPECT_EQ(events["route"], 1);
    const std::string fallback =
        std::string(R"("fallback":)") + (k_isLoomFallbackOnByDefault ? "true" : "false");
    EXPECT_NE(routeLine.find(fallback), std::string::npos)
        << routeLine; // M7b-T8: the job's, here the default
    // M7b-T12: the passes' three prices, Loom's own here (5 mm, 0 and 5 mm since M7b-T14's tuning round).
    EXPECT_NE(routeLine.find(R"("pass_nm":5000000,"take_out_nm":0,"memory_nm":5000000)"), std::string::npos)
        << routeLine;
    EXPECT_GE(events["stage"], 2) << "the first pass and the passes at least";
    EXPECT_GE(events["try"], 1);
    EXPECT_EQ(events["left"], left);
    EXPECT_EQ(events["left_on_empty_board"], left);
    EXPECT_EQ(events["trace_failed"], 0);
    EXPECT_EQ(events["kicad_left"], 1);
    EXPECT_EQ(events["moves"], 1);
    for (const char* const key : {"lay_again_tries", "laid_again", "memory_raised"}) {
        const std::string named = std::string("\"") + key + "\":";
        const std::size_t at = movesLine.find(named);
        ASSERT_NE(at, std::string::npos) << key << " in " << movesLine;
        const std::size_t first = at + named.size();
        const std::size_t end = movesLine.find_first_not_of("0123456789", first);
        EXPECT_GT(end, first) << key << ": no whole number in " << movesLine;
        EXPECT_TRUE(end != std::string::npos && (movesLine[end] == ',' || movesLine[end] == '}'))
            << key << " in " << movesLine;
    }
    const std::string hash = off.report.value_or(RouteReport{}).run.outputSha256;
    EXPECT_NE(kicadLeft.find(R"("tracks_sha256":")" + hash + "\""), std::string::npos) << kicadLeft;
}

// M7-T11 (exit check 8): on tests/boards/layer-rules (ecc83 with its own rules file, M7-T8) Loom keeps to the
// "disallow" rules it can read: no B.Cu track on Net-(U1A-G) or the Output class (Net-(P4-*), no via on GND
// or Net-(U1B-K) (no holes); the full DRC finds no items_not_allowed on anything Loom made, and no copper
// error. (Net-(U1B-K)'s own through-hole pads have holes, so the board's rule flags them, routed or not.)
// The rule it can't read (a place in its condition) is named in the run and left to the DRC.
TEST(SessionLoomTest, TheBoardsLayerRulesAreKept)
{
    Session session(perfboard::test_boards::FindTestBoard("layer-rules").path, Options(NoFreerouting()));
    const RouteResult routed = session.Route(Loom(0, "keep the board's layer rules"));
    ASSERT_TRUE(routed.apply.isCommitted) << routed.apply.transactionError.value_or(ErrorInfo{}).message;
    ExpectLoomCountsAddUp(routed);
    const JournalEntry& route = session.GetJournalConst().GetEntriesConst().back();
    EXPECT_EQ(route.router.rulesLeftToDrc, (std::vector<std::string>{"no_vias_inside_u1"}));
    EXPECT_TRUE(route.router.netsNotTried.empty());
    ASSERT_FALSE(route.tracks.empty());
    for (const perfboard::kicad::TrackData& track : route.tracks) {
        if (track.kind == perfboard::kicad::TrackKind::k_Via) {
            EXPECT_NE(track.net, "GND");
            EXPECT_NE(track.net, "Net-(U1B-K)");
        } else if (track.net == "Net-(U1A-G)" || track.net.starts_with("Net-(P4-")) {
            EXPECT_EQ(track.layer, 0) << track.net << " may not use B.Cu";
        }
    }
    ASSERT_EQ(route.undo.size(), 1U);
    const std::vector<std::string>& made = std::get<RoutingStep>(route.undo.front()).summary.createdIds;
    ASSERT_EQ(made.size(), route.tracks.size());
    const auto isMade = [&made](const std::string& id) { return std::ranges::find(made, id) != made.end(); };
    const perfboard::kicad::BoardInspector::DrcResult drc = session.RunDrc();
    ASSERT_TRUE(drc.failure.empty()) << drc.failure;
    std::int64_t onPads = 0;
    for (const perfboard::kicad::BoardInspector::DrcViolation& found : drc.violations) {
        if (found.type == "items_not_allowed") { // KiCad names one item here (B441: `items`)
            EXPECT_FALSE(NamesAny(found, isMade)) << found.message;
            onPads += !found.items.empty() && !found.items.front().refdes.empty() ? 1 : 0;
        }
    }
    for (const std::string& type : CopperTypes()) {
        const auto count = drc.countByType.find(type);
        EXPECT_TRUE(count == drc.countByType.end() || count->second == 0) << type;
    }
    const RouteReport report = routed.report.value_or(RouteReport{});
    std::cout << "[ loom ] layer-rules: " << report.unroutedAfter << " of " << report.connections
              << " unrouted, " << report.vias
              << " vias; items_not_allowed on the board's own pads: " << onPads << "\n";
}

// M7-T11: a job's layers can leave a net no way. On layer-rules with B.Cu only, Net-(U1A-G) (the board keeps
// it off B.Cu) is not tried: named in the run (the names sorted, each once), drawn nowhere, counted.
TEST(SessionLoomTest, NetsTheLayersLeaveNoWayAreNotTried)
{
    Session session(perfboard::test_boards::FindTestBoard("layer-rules").path, Options(NoFreerouting()));
    const RouteResult routed = session.Route(Loom(0, "B.Cu only", {2}));
    ASSERT_TRUE(routed.apply.isCommitted) << routed.apply.transactionError.value_or(ErrorInfo{}).message;
    ExpectLoomCountsAddUp(routed);
    const JournalEntry& route = session.GetJournalConst().GetEntriesConst().back();
    const std::vector<std::string>& notTried = route.router.netsNotTried;
    EXPECT_TRUE(std::ranges::is_sorted(notTried));
    EXPECT_EQ(std::ranges::adjacent_find(notTried), notTried.end());
    EXPECT_NE(std::ranges::find(notTried, "Net-(U1A-G)"), notTried.end());
    for (const std::string& net : notTried) {
        EXPECT_TRUE(net == "Net-(U1A-G)" || net.starts_with("Net-(P4-"))
            << net << ": the board allows it B.Cu";
    }
    for (const perfboard::kicad::TrackData& track : route.tracks) {
        EXPECT_EQ(track.layer, 2);
        EXPECT_EQ(std::ranges::find(notTried, track.net), notTried.end()) << track.net << " was drawn";
    }
    EXPECT_GT(routed.loom.value_or(LoomStats{}).notTried, 0);
}

// Undoing the route just made gives the board as loaded and the model as it was (BACKLOG B375: M7a showed
// this for an import only, and on One-Air-Max not at all).
void ExpectUndoGivesTheLoadedBoard(Session& session, const std::uint64_t modelAtLoad)
{
    ASSERT_TRUE(session.Undo(0, "take the route back").isCommitted);
    EXPECT_EQ(session.ComputeFingerprint(), session.GetHeaderConst().loadFingerprint);
    EXPECT_EQ(perfboard::model::Digest(session.GetModelConst()), modelAtLoad);
}

// M7-T12 (exit check 4), long tier: Loom on One-Air-Max as the engineer placed it (4 layers, 492 connections)
// puts no copper error on anything it made. The board's own 10 clearance findings (inside F2, Q1 and Q2) are
// its footprints'. Before M7-T12's fix a shoved route was kept touching another net's via: a short. M7b-T8,
// Loom 2.0: the copper is our own, checked by our own exact check before it is written; KiCad's router only
// tries what the passes leave (the fallback, off by default since the user's Q18 a, so this job turns it on:
// its copper is checked too), and the counts say how often. Then the route is undone.
TEST(SessionLoomLong, OneAirMaxCopperIsClean)
{
    // Far more than Loom's time here, so a busy machine can't cut the passes short and change the route this
    // test checks: its job is the copper. The time is measured in the task notes, not here. A route cut
    // short anyway is flagged by ExpectLoomCountsAddUp.
    constexpr std::int32_t k_anHourMs = 60 * 60 * 1000;
    Session session(perfboard::test_boards::FindTestBoard("One-Air-Max").path, Options(NoFreerouting()));
    const std::uint64_t modelAtLoad = perfboard::model::Digest(session.GetModelConst());
    RouteRequest job = Loom(0, "route One-Air-Max with Loom");
    job.timeBudgetMs = k_anHourMs;
    job.loomFallback = true;
    const RouteResult routed = session.Route(job);
    ASSERT_TRUE(routed.apply.isCommitted) << routed.apply.transactionError.value_or(ErrorInfo{}).message;
    ExpectLoomCountsAddUp(routed);
    const JournalEntry& route = session.GetJournalConst().GetEntriesConst().back();
    ASSERT_EQ(route.undo.size(), 1U);
    const std::vector<std::string>& made = std::get<RoutingStep>(route.undo.front()).summary.createdIds;
    ASSERT_FALSE(made.empty()) << "Loom drew nothing: the check below would pass on its own";
    ASSERT_EQ(made.size(), route.tracks.size());
    ExpectNoStackedVias(route.tracks); // M7-T12j: this board's DRC can't see them
    const auto isMade = [&made](const std::string& id) { return std::ranges::find(made, id) != made.end(); };
    const perfboard::kicad::BoardInspector::DrcResult drc = session.RunDrc();
    ASSERT_TRUE(drc.failure.empty()) << drc.failure;
    for (const perfboard::kicad::BoardInspector::DrcViolation& found : drc.violations) {
        if (std::ranges::find(CopperTypes(), found.type) != CopperTypes().end()) {
            EXPECT_FALSE(NamesAny(found, isMade)) << found.type << ": " << found.message;
        }
    }
    const RouteReport report = routed.report.value_or(RouteReport{});
    const LoomStats stats = routed.loom.value_or(LoomStats{});
    std::cout << "[ loom ] One-Air-Max: " << report.unroutedAfter << " of " << report.connections
              << " unrouted, " << report.vias << " vias, " << routed.timing.routerMs / 1000.0
              << " s drawing; passes: " << stats.ripUpPasses << ", tries " << stats.ripUpTries << ", gain "
              << stats.drawnRipUp << ", " << routed.timing.ripUpMs / 1000.0 << " s; refused by our check "
              << stats.ownCheckRefused << "; fallback: " << stats.drawnFallback << " of "
              << stats.fallbackTries << " tries, " << routed.timing.retryMs / 1000.0 << " s\n";
    // The passes join connections the first pass left, all without a copper error (checked above).
    EXPECT_GE(stats.drawnRipUp, 1);
    // The fallback is the last resort (the M7b plan's exit check 5): at most 1 % of the connections.
    EXPECT_LE(stats.drawnFallback * 100, report.connections);
    ExpectUndoGivesTheLoadedBoard(session, modelAtLoad);
}

// M7b-T8: on multichannel's control Loom 2.0 joins every connection on its own copper (Freerouting leaves
// 5): the passes make tries, our exact check refuses no path, nothing is left, so KiCad's router is never
// started, and a full DRC finds none of CopperTypes() on the board (it has none of its own; a starved
// thermal relief counts since M7b-T10b, whose repair ends the one this drawing had). The route is the
// recorded one: another hash means the route changed: check it (the count sheet), then record it. Then the
// route is undone (BACKLOG B375).
TEST(SessionLoomLong, TheControlsPassesGiveTheRecordedRoute)
{
    Session session(RepoRootConst() / "third_party/kicad/demos/multichannel/multichannel_mixer.kicad_pcb",
                    Options(NoFreerouting()));
    const std::uint64_t modelAtLoad = perfboard::model::Digest(session.GetModelConst());
    const RouteResult routed = session.Route(Loom(0, "route the control with Loom"));
    ASSERT_TRUE(routed.apply.isCommitted) << routed.apply.transactionError.value_or(ErrorInfo{}).message;
    ExpectLoomCountsAddUp(routed);
    const LoomStats stats = routed.loom.value_or(LoomStats{});
    EXPECT_GE(stats.ripUpTries, 1);
    EXPECT_EQ(stats.failed + stats.notTried, routed.report.value_or(RouteReport{}).unroutedAfter);
    EXPECT_EQ(stats.ownCheckRefused, 0); // the M7b plan's rule, point 3, and gate G1
    EXPECT_EQ(stats.fallbackTries, 0);
    // M7b-T10b: the drawing starved one pad's thermal relief (C2's pad 1, net vbias, on F.Cu: 1 spoke of 2);
    // one repair round drew the connections round it again, and KiCad finds none starved (the DRC below).
    EXPECT_EQ(stats.thermalStarved, 1);
    EXPECT_EQ(stats.thermalRounds, 1);
    EXPECT_GE(stats.thermalRedrawn, 1);
    EXPECT_EQ(stats.thermalLeft, 0);
    EXPECT_EQ(stats.thermalRedrawnLeft, 0);
    EXPECT_GT(routed.timing.thermalCheckMs, 0.0);
    EXPECT_GT(routed.timing.thermalRepairMs, 0.0);
    ExpectNoStackedVias(session.GetJournalConst().GetEntriesConst().back().tracks);
    const perfboard::kicad::BoardInspector::DrcResult drc = session.RunDrc();
    ASSERT_TRUE(drc.failure.empty()) << drc.failure;
    for (const perfboard::kicad::BoardInspector::DrcViolation& found : drc.violations) {
        EXPECT_TRUE(std::ranges::find(CopperTypes(), found.type) == CopperTypes().end())
            << found.type << " at " << found.xNm << ", " << found.yNm << " nm: " << found.message;
    }
    EXPECT_EQ(routed.report.value_or(RouteReport{}).unroutedAfter, 0);
    // Recorded anew by M7b-T14's pick (the search's via price 12 mm, the take-out price 0).
    EXPECT_EQ(routed.report.value_or(RouteReport{}).run.outputSha256,
              "7e7dd6119c95ba4755341c37f0462bc655e4a54aab88ce8f36067f6b1f439109");
    ExpectUndoGivesTheLoadedBoard(session, modelAtLoad);
}

// BACKLOG B375 (M7a's exit check 5, shown until now for an import only): twenty times a session opens
// multichannel, routes it with Loom, undoes the route and closes. Nothing is kept between the cycles, so the
// heap must stay flat: a leak in Loom's plan, its copper store, its passes or the walls shows as growth.
TEST(SessionLoomLong, TwentyRouteUndoCyclesOnMultichannelStayFlat)
{
    std::vector<std::int64_t> heapBytes;
    for (int cycle = 0; cycle < 20; ++cycle) {
        {
            Session session(RepoRootConst() /
                                "third_party/kicad/demos/multichannel/multichannel_mixer.kicad_pcb",
                            Options(NoFreerouting()));
            const std::uint64_t modelAtLoad = perfboard::model::Digest(session.GetModelConst());
            ASSERT_TRUE(session.Route(Loom(0, "route it with Loom")).apply.isCommitted) << "cycle " << cycle;
            ExpectUndoGivesTheLoadedBoard(session, modelAtLoad);
        }
        heapBytes.push_back(static_cast<std::int64_t>(mallinfo2().uordblks));
    }
    std::cout << "[ heap ] MB after each cycle:";
    for (const std::int64_t bytes : heapBytes) {
        std::cout << " " << static_cast<double>(bytes) / 1e6;
    }
    std::cout << "\n";
    const std::int64_t first = heapBytes.front();
    const std::int64_t heapMax = *std::ranges::max_element(heapBytes);
    const auto [tailMin, tailMax] = std::ranges::minmax_element(heapBytes.begin() + 10, heapBytes.end());
    EXPECT_LT(*tailMax - *tailMin, 2'000'000) << "heap moved between the last cycles (first " << first << ")";
    EXPECT_LT(heapMax - first, 4'000'000)
        << "heap grew over the cycles: first " << first << ", max " << heapMax;
}

// M7b-T11 (the T11 rule, point 2; was refused since M7b-T8, BACKLOG B398): a board with locked copper routes
// with `clear`; the locked track stays on the board as fixed copper, Loom draws nothing on it or across it,
// and a full DRC finds none of CopperTypes(). The board: ecc83 with its first track locked in the file's
// text.
TEST(SessionLoomTest, ABoardWithLockedCopperKeepsIt)
{
    std::ifstream in(Ecc83());
    std::string text;
    for (std::string line; std::getline(in, line);) {
        text += line + "\n";
    }
    const std::string width = "\t\t(width 0.8)\n\t\t(layer \"B.Cu\")";
    const std::size_t at = text.find(width, text.find("\t(segment\n"));
    ASSERT_NE(at, std::string::npos);
    text.insert(at + std::string("\t\t(width 0.8)\n").size(), "\t\t(locked yes)\n");
    const std::filesystem::path folder =
        std::filesystem::temp_directory_path() / ("perfboard-locked-" + std::to_string(getpid()));
    std::filesystem::create_directories(folder);
    const std::filesystem::path board = folder / "ecc83-locked.kicad_pcb";
    std::ofstream(board) << text;
    {
        Session session(board, Options(NoFreerouting()));
        const auto lockedNow = [&session] {
            std::vector<perfboard::kicad::TrackData> locked =
                perfboard::kicad::BoardEditor(session.GetBoardForTests()).ListTracks();
            std::erase_if(locked, [](const perfboard::kicad::TrackData& track) { return !track.isLocked; });
            return locked;
        };
        const std::vector<perfboard::kicad::TrackData> lockedBefore = lockedNow();
        ASSERT_EQ(lockedBefore.size(), 1U);
        const RouteResult routed = session.Route(Loom(0, "route it with Loom"));
        ASSERT_TRUE(routed.apply.isCommitted) << routed.apply.transactionError.value_or(ErrorInfo{}).message;
        EXPECT_EQ(lockedNow(), lockedBefore); // the locked track stayed, unchanged
        const RouteReport report = routed.report.value_or(RouteReport{});
        EXPECT_EQ(report.unroutedAfter, 0);
        const perfboard::kicad::BoardInspector::DrcResult drc = session.RunDrc();
        for (const auto& found : drc.violations) {
            EXPECT_TRUE(std::ranges::find(CopperTypes(), found.type) == CopperTypes().end())
                << found.type << ": " << found.message;
        }
    }
    std::filesystem::remove_all(folder);
}

// Checked before Loom draws, nothing changed.
TEST(SessionLoomTest, BadLoomRequestsAreRefused)
{
    Session session(Ecc83(), Options(NoFreerouting()));
    const BoardFingerprint atLoad = session.ComputeFingerprint();
    RouteRequest ripUpJob = Loom(0, ""); // M7b-T11: keep is Loom's now; rip_up stays Freerouting's (B369)
    ripUpJob.clearExisting = false;
    ripUpJob.allowRipUp = true;
    const RouteResult ripUp = session.Route(ripUpJob);
    EXPECT_EQ(CodeOf(ripUp), error_code::k_invalidJob);
    EXPECT_NE(ripUp.apply.transactionError.value_or(ErrorInfo{}).hint.find("freerouting"), std::string::npos)
        << ripUp.apply.transactionError.value_or(ErrorInfo{}).hint;
    RouteRequest unknown = Loom(0, "");
    unknown.router = "maze";
    EXPECT_EQ(CodeOf(session.Route(unknown)), error_code::k_invalidJob);
    RouteRequest freeroutingWithLayers = FromEmpty(0, "");
    freeroutingWithLayers.allowedLayers = {0};
    const RouteResult layers = session.Route(freeroutingWithLayers);
    EXPECT_EQ(CodeOf(layers), error_code::k_unsupportedField);
    EXPECT_NE(layers.apply.transactionError.value_or(ErrorInfo{}).hint.find(R"(router: "loom")"),
              std::string::npos);
    RouteRequest passes = Loom(0, "");
    passes.maxPasses = 5;
    const RouteResult passesRefused = session.Route(passes);
    EXPECT_EQ(CodeOf(passesRefused), error_code::k_unsupportedField);
    // M7b-T16: the hint names Freerouting.
    EXPECT_NE(passesRefused.apply.transactionError.value_or(ErrorInfo{}).hint.find(k_freeroutingName),
              std::string::npos);
    RouteRequest freeroutingWithFallback = FromEmpty(0, ""); // M7b-T8: the fallback is Loom's
    freeroutingWithFallback.loomFallback = false;
    const RouteResult fallback = session.Route(freeroutingWithFallback);
    EXPECT_EQ(CodeOf(fallback), error_code::k_unsupportedField);
    EXPECT_NE(fallback.apply.transactionError.value_or(ErrorInfo{}).message.find("loom_fallback"),
              std::string::npos);
    EXPECT_EQ(CodeOf(session.Route(Loom(0, "", {4}))), error_code::k_invalidJob); // ecc83 has 2 copper layers
    EXPECT_EQ(CodeOf(session.Route(Loom(0, "", {1}))), error_code::k_invalidJob); // not a copper layer
    // M7-T6: a layer named twice (33 of them would pass the journal's limit, so replay couldn't read it).
    const RouteResult twice = session.Route(Loom(0, "", {0, 2, 0}));
    EXPECT_EQ(CodeOf(twice), error_code::k_invalidJob);
    EXPECT_NE(twice.apply.transactionError.value_or(ErrorInfo{}).message.find("0 is named twice"),
              std::string::npos);
    EXPECT_EQ(session.GetHeadRevision(), 0U);
    EXPECT_EQ(session.ComputeFingerprint(), atLoad);
}

// M7b-T16 (exit check 9, the user's Q26 a): a job that names no router is Loom's, and allow_rip_up alone is
// refused with a hint naming Freerouting. No Freerouting here: reaching it would answer ROUTER_UNAVAILABLE.
TEST(SessionLoomTest, AJobThatNamesNoRouterIsLooms)
{
    Session session(Ecc83(), Options(NoFreerouting()));
    const BoardFingerprint atLoad = session.ComputeFingerprint();
    RouteRequest ripUp;
    ripUp.allowRipUp = true;
    const RouteResult refused = session.Route(ripUp);
    EXPECT_EQ(CodeOf(refused), error_code::k_invalidJob);
    EXPECT_NE(refused.apply.transactionError.value_or(ErrorInfo{}).hint.find(k_freeroutingName),
              std::string::npos)
        << refused.apply.transactionError.value_or(ErrorInfo{}).hint;
    EXPECT_EQ(session.ComputeFingerprint(), atLoad);
    RouteRequest job;
    job.clearExisting = true;
    job.intent = "route it, no router named";
    const RouteResult routed = session.Route(job);
    ASSERT_TRUE(routed.apply.isCommitted) << CodeOf(routed);
    ASSERT_TRUE(routed.report.has_value());
    const RouteReport report = routed.report.value_or(RouteReport{});
    EXPECT_EQ(report.run.router, k_loomName);
    EXPECT_EQ(report.run.version, k_loomVersion);
    EXPECT_EQ(session.GetHeadRevision(), 1U);
}

// Between connections, Loom looks at the cancel flag and the time budget; stopping (here: in the first pass)
// changes nothing.
TEST(SessionLoomTest, CancelAndTheTimeBudgetChangeNothing)
{
    Session session(Ecc83(), Options(NoFreerouting()));
    const BoardFingerprint atLoad = session.ComputeFingerprint();
    const std::atomic<bool> cancel{true};
    EXPECT_EQ(CodeOf(session.Route(Loom(0, ""), &cancel)), error_code::k_jobCancelled);
    RouteRequest quick = Loom(0, "");
    quick.timeBudgetMs = 1;
    EXPECT_EQ(CodeOf(session.Route(quick)), error_code::k_routerTimeout);
    EXPECT_EQ(session.GetHeadRevision(), 0U);
    EXPECT_EQ(session.ComputeFingerprint(), atLoad);
}

} // namespace
