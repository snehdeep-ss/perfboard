// L1-F1 (BACKLOG B491): a route by our own router that clears multichannel-unrouted's tracks replays, as
// `perfboard-engine run` then `replay` do it: the journal goes through its one-line text and back. The board
// has four vias of the net `vbias` with no track on them, where the route's refill pours GND. Before the
// route is taken in for good, its checks take it in on trial (the thermal check, the pour check) and undo it
// (kicad::BoardEditor::RestoreRouting). That undo put the vias back onto the trial's GND pour, KiCad gave
// them GND, and nothing put `vbias` back: the run's record named them GND, the replay's (no trial) `vbias`,
// so the replay answered REPLAY_DIFFERS though the board at the end was the same. The undo of a route a user
// asks for went the same way. About 8 s a session on the build machine: a long test (smoke runs it); the
// kicad test RestoreNetsTest pins the rule in every run.
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kernel/JsonCodec.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/kicad/BoardFingerprint.hpp"

#include <filesystem>
#include <gtest/gtest.h>
#include <string>

namespace {

using perfboard::kicad::BoardFingerprint;
using namespace perfboard::kernel;

std::filesystem::path Unrouted()
{
    return std::filesystem::path(PERFBOARD_REPO_ROOT) /
           "third_party/kicad/demos/multichannel/multichannel_mixer-unrouted.kicad_pcb";
}

// The engine's defaults (the thermal and the pour checks on), and no Freerouting: a job that reached it
// would answer ROUTER_UNAVAILABLE. The path under build/tools/no-such-router is a stand-in that must never
// exist (as SessionRouteTest's NoFreerouting).
SessionOptions Options()
{
    SessionOptions options{"test", "test", /* shouldFingerprintEntries */ true};
    options.routerLauncher =
        std::filesystem::path(PERFBOARD_REPO_ROOT) / "build/tools/no-such-router/bin/freerouting";
    return options;
}

// One route with no router named (ours, the default) that clears the board's tracks.
RouteRequest Cleared()
{
    RouteRequest request;
    request.expectRevision = 0;
    request.intent = "route it from an empty board";
    request.timeBudgetMs = 600'000;
    request.clearExisting = true;
    return request;
}

TEST(ClearedRouteReplayTest, MultichannelUnroutedReplaysAndUndoesExactly)
{
    std::string line;
    BoardFingerprint atLoad;
    {
        Session session(Unrouted(), Options());
        atLoad = session.GetHeaderConst().loadFingerprint;
        const RouteResult routed = session.Route(Cleared());
        ASSERT_TRUE(routed.apply.isCommitted) << routed.apply.transactionError.value_or(ErrorInfo{}).message;
        const RouteReport report = routed.report.value_or(RouteReport{});
        EXPECT_GT(report.removedItems, 0) << "the board's own tracks and vias were cleared";
        EXPECT_EQ(session.GetJournalConst().GetEntriesConst().back().router.router, k_loomName);
        line = JournalLine(session.GetHeaderConst(), session.GetJournalConst(), session.ComputeFingerprint());

        // The user's undo is exact too: every via back with the net it had.
        const ApplyResult undone = session.Undo(0, "take it back");
        ASSERT_TRUE(undone.isCommitted);
        EXPECT_EQ(undone.netsNotRestored, 0);
        EXPECT_EQ(undone.routingMismatches, 0);
        EXPECT_EQ(session.ComputeFingerprint(), atLoad);
    }
    const ParsedJournal parsed = ParseJournalLine(line);
    ASSERT_TRUE(parsed.loaded.has_value()) << parsed.error;
    const LoadedJournal loaded = parsed.loaded.value_or(LoadedJournal{});
    const ReplayResult replay = Session::Replay(Unrouted(), loaded.header, loaded.journal);
    EXPECT_FALSE(replay.error.has_value())
        << replay.error.value_or(ErrorInfo{}).code << ": " << replay.error.value_or(ErrorInfo{}).message;
    EXPECT_EQ(replay.entriesReplayed, 1);
    EXPECT_TRUE(IsReplayMatch(replay, loaded.atHead));
    EXPECT_NE(ReplayLine(replay, loaded.atHead).find("\"fingerprint_match\":true"), std::string::npos);
}

} // namespace
