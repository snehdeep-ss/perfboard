// Session::OptimizePlacement (D1-T7) on ecc83, from a scramble: the winner is ONE journal entry that undo
// takes back exactly and replay applies again; the same request gives the same entry with 1 thread or many;
// an illegal winner, a bad job and a stale revision change nothing; a dry run changes nothing; the report
// says whether the decoupling pairs were detected or given.
//
// License: GPL-3.0-or-later (links KiCad).

#include "TestBoards.hpp"
#include "perfboard/kernel/ModelPlacement.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/solvers/FixedParts.hpp"
#include "perfboard/solvers/PlacementJob.hpp"
#include "perfboard/solvers/Starts.hpp"

#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

using perfboard::kicad::BoardFingerprint;
using perfboard::test_boards::FindTestBoard;
using namespace perfboard;
using namespace perfboard::kernel;

SessionOptions Options()
{
    return {"test", "test", false};
}

std::filesystem::path Ecc83()
{
    return FindTestBoard("ecc83-pp").path;
}

// Revision 1: every part the default job moves, scrambled inside the board (seed 5).
void Scramble(Session& session)
{
    const model::Board& model = session.GetModelConst();
    const solvers::FixedParts fixed(model, solvers::PlacementJob{});
    const solvers::Placement scrambled = solvers::Scramble(model, fixed.GetMovable(), 5);
    std::vector<PartTarget> targets;
    for (const std::uint32_t p : fixed.GetMovable()) {
        targets.push_back({{p}, scrambled.poses[p], scrambled.sides[p] != 0});
    }
    ASSERT_TRUE(session.Apply(MakePlacementTransaction(model, targets, "scramble")).isCommitted);
}

PlacementRequest Request(const std::int32_t threads)
{
    PlacementRequest request;
    request.intent = "place ecc83";
    request.seed = 3;
    request.seeds = 4;
    request.threads = threads;
    return request;
}

TEST(OptimizePlacementTest, TheWinnerIsOneEntryUndoneExactlyReplayedAndTheSameWithAnyThreadCount)
{
    JournalEntry manyThreads;
    Journal journal;
    JournalHeader header;
    BoardFingerprint placed;
    {
        Session session(Ecc83(), Options());
        Scramble(session);
        const BoardFingerprint scrambled = session.ComputeFingerprint();
        const OptimizeResult result = session.OptimizePlacement(Request(0));
        ASSERT_FALSE(result.apply.transactionError)
            << result.apply.transactionError.value_or(ErrorInfo{}).message;
        ASSERT_TRUE(result.report.has_value());
        const PlacementReport report = result.report.value_or(PlacementReport{});
        EXPECT_TRUE(report.isLegal);
        EXPECT_TRUE(report.isRepeatable);
        EXPECT_TRUE(report.illegalParts.empty());
        EXPECT_EQ(report.movable, 7);
        EXPECT_EQ(report.seeds.size(), 4U);
        EXPECT_LT(report.after.hpwlNm, report.before.hpwlNm);
        EXPECT_TRUE(result.apply.isCommitted);
        EXPECT_EQ(result.apply.newRevision, 2U);
        ASSERT_EQ(session.GetJournalConst().GetEntriesConst().size(), 2U);
        const JournalEntry& entry = session.GetJournalConst().GetEntriesConst().back();
        EXPECT_EQ(entry.intent, "place ecc83 (placement search: seed 3, 4 seeds, 140000 moves each)");
        EXPECT_LE(entry.ops.size(), 7U);
        manyThreads = entry;
        journal = session.GetJournalConst();
        header = session.GetHeaderConst();
        placed = session.ComputeFingerprint();
        ASSERT_TRUE(session.Undo(1, "back to the scramble").isCommitted);
        EXPECT_EQ(session.ComputeFingerprint(), scrambled);
    }
    {
        Session session(Ecc83(), Options());
        Scramble(session);
        ASSERT_TRUE(session.OptimizePlacement(Request(1)).apply.isCommitted);
        const JournalEntry& oneThread = session.GetJournalConst().GetEntriesConst().back();
        EXPECT_EQ(oneThread.intent, manyThreads.intent);
        EXPECT_EQ(oneThread.ops, manyThreads.ops);
        EXPECT_EQ(oneThread.after, manyThreads.after);
    }
    // Replay applies the winner's ops again (it never searches) and ends where the search left the board.
    const ReplayResult replay = Session::Replay(Ecc83(), header, journal);
    EXPECT_FALSE(replay.error);
    EXPECT_EQ(replay.entriesReplayed, 2);
    EXPECT_EQ(replay.fingerprint, placed);
}

TEST(OptimizePlacementTest, AnIllegalWinnerIsRefusedAndChangesNothing)
{
    Session session(Ecc83(), Options());
    const BoardFingerprint before = session.ComputeFingerprint();
    PlacementRequest request = Request(0);
    // The tube's middle on the left edge's middle: the fixed connectors P2 and P3 are there.
    request.edgeRules = {{{ItemRef::Kind::k_Refdes, "U1"}, model::BoardEdge::k_Left, 0.5, core::Nm(0), {}}};
    const OptimizeResult result = session.OptimizePlacement(request);
    const ErrorInfo error = result.apply.transactionError.value_or(ErrorInfo{});
    EXPECT_EQ(error.code, error_code::k_placementNotLegal);
    EXPECT_FALSE(error.involved.empty());
    EXPECT_FALSE(result.apply.isCommitted);
    ASSERT_TRUE(result.report.has_value());
    EXPECT_FALSE(result.report.value_or(PlacementReport{}).isLegal);
    EXPECT_FALSE(result.report.value_or(PlacementReport{}).illegalParts.empty());
    EXPECT_EQ(session.GetHeadRevision(), 0U);
    EXPECT_EQ(session.ComputeFingerprint(), before);
}

TEST(OptimizePlacementTest, ABadJobAStaleRevisionOrAFullJournalIsRefusedBeforeTheSearch)
{
    Session session(Ecc83(), SessionOptions{"test", "test", false, 1}); // room for one entry
    PlacementRequest unknown = Request(0);
    unknown.movable = {{ItemRef::Kind::k_Refdes, "R99"}};
    PlacementRequest tooMany = Request(0);
    tooMany.seeds = 300;
    PlacementRequest stale = Request(0);
    stale.expectRevision = 4;
    PlacementRequest both = Request(0);
    both.fixed = {{ItemRef::Kind::k_Refdes, "R1"}};
    both.movable = {{ItemRef::Kind::k_Refdes, "R1"}};
    PlacementRequest branch = Request(0);
    branch.branchId = "draft";
    PlacementRequest badGap = Request(0); // D1c-T5: over 10 mm
    badGap.gapNm = core::Nm(solvers::k_maxGapNm.GetValue() + 1);
    PlacementRequest gapTwice = Request(0);
    const ItemRef r1{ItemRef::Kind::k_Refdes, "R1"};
    gapTwice.partGaps = {{r1, core::Nm(1)}, {r1, core::Nm(2)}};
    const auto expectRefused = [&session](const PlacementRequest& request, const std::string_view code) {
        const OptimizeResult result = session.OptimizePlacement(request);
        EXPECT_EQ(result.apply.transactionError.value_or(ErrorInfo{}).code, code);
        EXPECT_FALSE(result.report.has_value()); // nothing searched
        EXPECT_FALSE(result.apply.isCommitted);
    };
    expectRefused(unknown, error_code::k_unknownRef);
    expectRefused(tooMany, error_code::k_invalidJob);
    expectRefused(stale, error_code::k_staleRevision);
    expectRefused(both, error_code::k_invalidJob);
    expectRefused(branch, error_code::k_unknownBranch);
    expectRefused(badGap, error_code::k_invalidJob);
    expectRefused(gapTwice, error_code::k_invalidJob);
    EXPECT_EQ(session.GetHeadRevision(), 0U);
    Scramble(session); // the one entry
    expectRefused(Request(0), error_code::k_journalFull);
    PlacementRequest dryRun = Request(0); // a dry run adds no entry, so a full journal doesn't stop it
    dryRun.isDryRun = true;
    EXPECT_FALSE(session.OptimizePlacement(dryRun).apply.transactionError.has_value());
    EXPECT_EQ(session.GetHeadRevision(), 1U);
}

TEST(OptimizePlacementTest, ADryRunChangesNothing)
{
    Session session(Ecc83(), Options());
    Scramble(session);
    const BoardFingerprint before = session.ComputeFingerprint();
    PlacementRequest request = Request(0);
    request.isDryRun = true;
    const OptimizeResult result = session.OptimizePlacement(request);
    EXPECT_FALSE(result.apply.transactionError);
    EXPECT_FALSE(result.apply.isCommitted);
    EXPECT_FALSE(result.apply.modifiedRefdes.empty()); // measured
    EXPECT_EQ(session.GetHeadRevision(), 1U);
    EXPECT_EQ(session.ComputeFingerprint(), before);
}

// ecc83 has no decoupling pair the analysis finds; one given with the job is used and reported as given.
TEST(OptimizePlacementTest, TheReportSaysWhereTheDecouplingPairsCameFrom)
{
    Session session(Ecc83(), Options());
    PlacementRequest request = Request(0);
    request.seeds = 2;
    request.isDryRun = true;
    const OptimizeResult detected = session.OptimizePlacement(request);
    ASSERT_TRUE(detected.report.has_value());
    EXPECT_EQ(detected.report.value_or(PlacementReport{}).decouplingPairCount, 0);
    EXPECT_FALSE(detected.report.value_or(PlacementReport{}).areDecouplingPairsGiven);
    request.decouplingPairs = {{"C1.1", "U1.1", "C1.2", "U1.2"}};
    const OptimizeResult given = session.OptimizePlacement(request);
    ASSERT_FALSE(given.apply.transactionError) << given.apply.transactionError.value_or(ErrorInfo{}).message;
    ASSERT_TRUE(given.report.has_value());
    EXPECT_EQ(given.report.value_or(PlacementReport{}).decouplingPairCount, 1);
    EXPECT_TRUE(given.report.value_or(PlacementReport{}).areDecouplingPairsGiven);
    EXPECT_GT(given.report.value_or(PlacementReport{}).before.pairDistanceNm, 0);
}

} // namespace
