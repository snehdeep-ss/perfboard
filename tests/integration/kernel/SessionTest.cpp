// Session on real boards: undo to any revision is exact (exit check 5), rejected and stale transactions
// change nothing (exit check 6), a dry run changes nothing, and a replay on a fresh load ends the same.
// M4 exit check 3: the Session's model follows every commit (it equals a model built fresh from the board).
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kernel/Session.hpp"

#include "TestBoards.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/model/Digest.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <format>
#include <gtest/gtest.h>
#include <iostream>
#include <map>
#include <optional>
#include <random>
#include <string>
#include <vector>

namespace {

using perfboard::core::Ddeg;
using perfboard::core::Nm;
using perfboard::kicad::BoardFingerprint;
using perfboard::kicad::FootprintInfo;
using perfboard::kicad::PointNm;
using perfboard::model::Digest;
using perfboard::test_boards::TestBoard;
using namespace perfboard::kernel;

SessionOptions Options()
{
    return {"test", "test", false};
}

ItemRef Uuid(const FootprintInfo& footprint)
{
    return {ItemRef::Kind::k_Uuid, footprint.id};
}

// One random op on a random footprint (plain modulo on a seeded generator: the same everywhere).
Op RandomOp(const Session& session, std::mt19937_64& rng, const std::string& id)
{
    const std::vector<FootprintInfo> footprints = session.ListFootprints();
    const FootprintInfo& footprint = footprints[rng() % footprints.size()];
    constexpr std::array<std::int32_t, 7> k_angles{900, -900, 1800, 333, 450, 1, -1234};
    switch (rng() % 4) {
    case 0: {
        const PointNm& at = footprint.placement.anchor;
        const PointNm to{at.x + Nm(static_cast<std::int64_t>(rng() % 10'001) - 5'000) * 1'000,
                         at.y + Nm(static_cast<std::int64_t>(rng() % 10'001) - 5'000) * 1'000};
        const Side side = (rng() % 3 == 0) ? Side::k_Bottom : Side::k_Unspecified;
        return {id,
                "random place",
                {},
                PlaceAt{Uuid(footprint), to, Ddeg(k_angles.at(rng() % k_angles.size())), side}};
    }
    case 1:
        return {id, "random turn", {}, Rotate{Uuid(footprint), Ddeg(k_angles.at(rng() % k_angles.size()))}};
    case 2:
        return {id, "random flip", {}, Flip{Uuid(footprint)}};
    default:
        return {id, "random lock", {}, Lock{Uuid(footprint), !footprint.placement.isLocked}};
    }
}

Transaction RandomTransaction(const Session& session, std::mt19937_64& rng)
{
    Transaction transaction;
    transaction.intent = "random";
    const auto ops = 1 + rng() % 3;
    for (std::uint64_t k = 0; k < ops; ++k) {
        transaction.ops.push_back(RandomOp(session, rng, "op" + std::to_string(k)));
    }
    return transaction;
}

class SessionTest : public ::testing::TestWithParam<TestBoard>
{
};

// Exit check 5 (M2), and M4's exit check 3: after every 50th step the model equals a fresh one.
TEST_P(SessionTest, UndoToZeroRestoresLoadFingerprint)
{
    Session session(GetParam().path, Options());
    const BoardFingerprint atLoad = session.ComputeFingerprint();
    const std::uint64_t modelAtLoad = Digest(session.GetModelConst());
    std::int64_t modelChecks = 0;
    const std::vector<FootprintInfo> footprintsAtLoad = session.ListFootprints();
    const auto metricsAtLoad = session.GetMetricsConst();
    std::mt19937_64 rng(5); // NOLINT(cert-msc32-c,cert-msc51-cpp): a fixed seed is the point
    std::map<std::uint64_t, BoardFingerprint> checkpoints; // revision -> fingerprint
    std::int64_t committed = 0;
    std::int64_t undos = 0;
    std::int64_t netsNotRestored = 0;
    for (int i = 0; i < 1'000; ++i) {
        if (session.GetHeadRevision() > 0 && rng() % 8 == 0) { // undo or redo to any earlier revision
            const ApplyResult undo = session.Undo(rng() % session.GetHeadRevision(), "random undo");
            ASSERT_TRUE(undo.isCommitted);
            netsNotRestored += undo.netsNotRestored;
            ++undos;
        } else {
            committed += session.Apply(RandomTransaction(session, rng)).isCommitted ? 1 : 0;
        }
        if (session.GetHeadRevision() % 100 == 0 && !checkpoints.contains(session.GetHeadRevision())) {
            checkpoints[session.GetHeadRevision()] = session.ComputeFingerprint();
        }
        if (i % 50 == 49) {
            ASSERT_EQ(Digest(session.GetModelConst()), Digest(session.BuildModelFromBoard().model))
                << "step " << i;
            ++modelChecks;
        }
    }
    // A middle revision first (the undo path merges many entries, through earlier undos), then 0.
    for (const auto& [revision, fingerprint] : checkpoints) {
        if (revision > 0 && revision < session.GetHeadRevision()) {
            const ApplyResult undo = session.Undo(revision, "back to a checkpoint");
            ASSERT_TRUE(undo.isCommitted);
            netsNotRestored += undo.netsNotRestored;
            EXPECT_EQ(session.ComputeFingerprint(), fingerprint) << "revision " << revision;
            RecordProperty("middle_revision", std::to_string(revision));
            break;
        }
    }
    const ApplyResult toZero = session.Undo(0, "back to the loaded board");
    ASSERT_TRUE(toZero.isCommitted);
    netsNotRestored += toZero.netsNotRestored;
    EXPECT_EQ(session.ComputeFingerprint(), atLoad);
    EXPECT_EQ(session.ListFootprints(), footprintsAtLoad);   // KiCad's footprints are back as loaded
    EXPECT_EQ(Digest(session.GetModelConst()), modelAtLoad); // and the model (the planner's input) followed
    EXPECT_EQ(Digest(session.BuildModelFromBoard().model), modelAtLoad);
    EXPECT_EQ(session.GetMetricsConst(), metricsAtLoad);
    EXPECT_EQ(netsNotRestored, 0);
    EXPECT_EQ(modelChecks, 20);
    EXPECT_GT(committed, 500);
    RecordProperty("committed", std::to_string(committed));
    RecordProperty("undos", std::to_string(undos));
    RecordProperty("head", std::to_string(session.GetHeadRevision()));
}

// Exit check 6.
TEST_P(SessionTest, RejectedOrStaleTransactionsChangeNothing)
{
    Session session(GetParam().path, Options());
    const BoardFingerprint atLoad = session.ComputeFingerprint();
    std::mt19937_64 rng(6); // NOLINT(cert-msc32-c,cert-msc51-cpp): a fixed seed is the point

    Transaction oneBadOp = RandomTransaction(session, rng);
    oneBadOp.ops.push_back({"bad", "no such part", {}, Flip{{ItemRef::Kind::k_Refdes, "NO_SUCH_PART"}}});
    const ApplyResult rejected = session.Apply(oneBadOp);
    EXPECT_FALSE(rejected.isCommitted);
    EXPECT_EQ(rejected.results.back().status, OpResult::Status::k_Rejected);

    Transaction stale = RandomTransaction(session, rng);
    stale.expectRevision = 7;
    const ApplyResult staleResult = session.Apply(stale);
    EXPECT_FALSE(staleResult.isCommitted);
    ASSERT_TRUE(staleResult.transactionError.has_value());
    EXPECT_EQ(staleResult.transactionError.value_or(ErrorInfo{}).code, error_code::k_staleRevision);

    EXPECT_EQ(session.GetHeadRevision(), 0U);
    EXPECT_TRUE(session.GetJournalConst().GetEntriesConst().empty());
    EXPECT_EQ(session.ComputeFingerprint(), atLoad);
}

// R1 of the locked-group board is inside a locked group (KiCad reports it locked): unlocking it alone is a
// clear op error, never an engine error, and changes nothing.
TEST(SessionLockTest, UnlockingAPartOfALockedGroupIsRejected)
{
    Session session(perfboard::test_boards::FindTestBoard("locked-group").path, Options());
    const BoardFingerprint atLoad = session.ComputeFingerprint();
    Transaction unlock;
    unlock.ops.push_back({"unlock", "try to unlock R1", {}, Lock{{ItemRef::Kind::k_Refdes, "R1"}, false}});
    const ApplyResult result = session.Apply(unlock);
    EXPECT_FALSE(result.isCommitted);
    ASSERT_EQ(result.results.size(), 1U);
    ASSERT_TRUE(result.results.front().error.has_value());
    EXPECT_EQ(result.results.front().error.value_or(ErrorInfo{}).code, error_code::k_lockedByGroup);
    EXPECT_EQ(session.GetHeadRevision(), 0U);
    EXPECT_EQ(session.ComputeFingerprint(), atLoad);
}

TEST_P(SessionTest, DryRunChangesNothing)
{
    Session session(GetParam().path, Options());
    const BoardFingerprint atLoad = session.ComputeFingerprint();
    const std::vector<FootprintInfo> footprintsAtLoad = session.ListFootprints();
    const auto metricsAtLoad = session.GetMetricsConst();
    const std::uint64_t modelAtLoad = Digest(session.GetModelConst());
    std::mt19937_64 rng(7);           // NOLINT(cert-msc32-c,cert-msc51-cpp): a fixed seed is the point
    std::int64_t triedOnTheBoard = 0; // dry runs that really committed and took back a change
    for (int i = 0; i < 20; ++i) {
        Transaction transaction = RandomTransaction(session, rng);
        transaction.isDryRun = true;
        const ApplyResult result = session.Apply(transaction);
        EXPECT_FALSE(result.isCommitted);
        EXPECT_EQ(result.newRevision, 0U);
        EXPECT_EQ(Digest(session.GetModelConst()), modelAtLoad); // both commits of the dry run synced
        triedOnTheBoard += result.modifiedRefdes.empty() ? 0 : 1;
    }
    EXPECT_GT(triedOnTheBoard, 0);
    EXPECT_TRUE(session.GetJournalConst().GetEntriesConst().empty());
    EXPECT_EQ(session.ComputeFingerprint(), atLoad);
    EXPECT_EQ(session.ListFootprints(), footprintsAtLoad);
    EXPECT_EQ(session.GetMetricsConst(), metricsAtLoad);
}

TEST_P(SessionTest, ReplayOnAFreshLoadEndsTheSame)
{
    std::optional<JournalHeader> header;
    std::optional<Journal> journal;
    std::optional<BoardFingerprint> atEnd;
    {
        Session session(GetParam().path, Options());
        std::mt19937_64 rng(8); // NOLINT(cert-msc32-c,cert-msc51-cpp): a fixed seed is the point
        for (int i = 0; i < 40; ++i) {
            if (session.GetHeadRevision() > 0 && i % 9 == 8) {
                static_cast<void>(session.Undo(rng() % session.GetHeadRevision(), "undo"));
            } else {
                static_cast<void>(session.Apply(RandomTransaction(session, rng)));
            }
        }
        header = session.GetHeaderConst();
        journal = session.GetJournalConst();
        atEnd = session.ComputeFingerprint();
    } // one board per process: the first session is gone before the replay loads the board again
    const ReplayResult replay = Session::Replay(GetParam().path, *header, *journal);
    EXPECT_FALSE(replay.error.has_value()) << replay.error.value_or(ErrorInfo{}).message;
    EXPECT_EQ(replay.entriesReplayed, static_cast<std::int64_t>(journal->GetHeadRevision()));
    EXPECT_EQ(replay.fingerprint, atEnd);
}

INSTANTIATE_TEST_SUITE_P(Corpus, SessionTest,
                         ::testing::ValuesIn(perfboard::test_boards::LoadTestBoards({"core"})),
                         [](const ::testing::TestParamInfo<TestBoard>& board) { return board.param.name; });

// The tests below need one small board only.
std::filesystem::path Ecc83()
{
    return perfboard::test_boards::FindTestBoard("ecc83-pp").path;
}

TEST(SessionReplayTest, ReplayRefusesAnotherBoardAndChecksEveryEntryFingerprint)
{
    std::optional<JournalHeader> header;
    std::optional<Journal> journal;
    {
        Session session(Ecc83(), {"test", "test", /* shouldFingerprintEntries */ true});
        std::mt19937_64 rng(9); // NOLINT(cert-msc32-c,cert-msc51-cpp): a fixed seed is the point
        for (int i = 0; i < 10; ++i) {
            static_cast<void>(session.Apply(RandomTransaction(session, rng)));
        }
        static_cast<void>(session.Undo(3, "undo"));
        header = session.GetHeaderConst();
        journal = session.GetJournalConst();
    }
    ASSERT_TRUE(journal->GetEntriesConst().back().fingerprint.has_value());
    const ReplayResult replay = Session::Replay(Ecc83(), *header, *journal);
    EXPECT_FALSE(replay.error.has_value()) << replay.error.value_or(ErrorInfo{}).message;

    JournalHeader otherBoard = *header;
    otherBoard.loadFingerprint.hash ^= 1U;
    const ReplayResult refused = Session::Replay(Ecc83(), otherBoard, *journal);
    EXPECT_EQ(refused.error.value_or(ErrorInfo{}).code, error_code::k_boardMismatch);
    EXPECT_EQ(refused.entriesReplayed, 0);

    JournalHeader otherSeed = *header;
    otherSeed.itemIdSeed ^= 1U;
    EXPECT_EQ(Session::Replay(Ecc83(), otherSeed, *journal).error.value_or(ErrorInfo{}).code,
              error_code::k_boardMismatch);

    // A journal whose revision 2 ended differently: replay stops there and says which revision.
    Journal tampered;
    for (JournalEntry entry : journal->GetEntriesConst()) {
        if (entry.revision == 2) {
            entry.after.front().anchor.x += Nm(1);
        }
        tampered.Append(std::move(entry));
    }
    const ReplayResult differs = Session::Replay(Ecc83(), *header, tampered);
    EXPECT_EQ(differs.error.value_or(ErrorInfo{}).code, error_code::k_replayDiffers);
    EXPECT_NE(differs.error.value_or(ErrorInfo{}).message.find("revision 2"), std::string::npos);
    EXPECT_EQ(differs.entriesReplayed, 1);
}

TEST(SessionApplyTest, NonAtomicJournalsOnlyTheAcceptedOpsAndReplays)
{
    std::optional<JournalHeader> header;
    std::optional<Journal> journal;
    std::optional<BoardFingerprint> atEnd;
    std::vector<FootprintInfo> footprints;
    {
        Session session(Ecc83(), Options());
        footprints = session.ListFootprints();
        Transaction transaction;
        transaction.isAtomic = false;
        transaction.intent = "ok, bad, ok";
        transaction.ops = {{"a", "turn", {}, Rotate{Uuid(footprints[0]), Ddeg(900)}},
                           {"b", "no such part", {}, Flip{{ItemRef::Kind::k_Refdes, "NO_SUCH_PART"}}},
                           {"c", "flip", {}, Flip{Uuid(footprints[1])}}};
        const ApplyResult result = session.Apply(transaction);
        ASSERT_TRUE(result.isCommitted);
        EXPECT_EQ(result.results[1].status, OpResult::Status::k_Rejected);
        const JournalEntry& entry = session.GetJournalConst().GetEntriesConst().back();
        ASSERT_EQ(entry.ops.size(), 2U); // the rejected op is not journaled
        EXPECT_EQ(entry.ops[0].op.opId, "a");
        EXPECT_EQ(entry.ops[0].footprintId, footprints[0].id);
        EXPECT_EQ(entry.ops[1].op.opId, "c");
        EXPECT_EQ(entry.ops[1].footprintId, footprints[1].id);
        header = session.GetHeaderConst();
        journal = session.GetJournalConst();
        atEnd = session.ComputeFingerprint();
    }
    const ReplayResult replay = Session::Replay(Ecc83(), *header, *journal);
    EXPECT_FALSE(replay.error.has_value()) << replay.error.value_or(ErrorInfo{}).message;
    EXPECT_EQ(replay.fingerprint, atEnd);
}

TEST(SessionUndoTest, UndoToTheHeadOrPastItIsRejected)
{
    Session session(Ecc83(), Options());
    const ApplyResult nothing = session.Undo(0, "nothing to undo");
    EXPECT_FALSE(nothing.isCommitted);
    EXPECT_EQ(nothing.transactionError.value_or(ErrorInfo{}).code, error_code::k_nothingToUndo);
    const ApplyResult past = session.Undo(5, "no such revision");
    EXPECT_EQ(past.transactionError.value_or(ErrorInfo{}).code, error_code::k_unknownRevision);
    EXPECT_EQ(session.GetHeadRevision(), 0U);
}

TEST(SessionApplyTest, ResultListsChangedPartsMetricsAndStaleZones)
{
    Session session(Ecc83(), Options());
    const std::vector<FootprintInfo> footprints = session.ListFootprints();
    const auto metricsBefore = session.GetMetricsConst();
    Transaction transaction;
    transaction.intent = "move two parts";
    for (std::size_t i = 0; i < 2; ++i) {
        const PointNm& at = footprints[i].placement.anchor;
        transaction.ops.push_back({"move" + std::to_string(i),
                                   "test",
                                   {},
                                   PlaceAt{Uuid(footprints[i]), PointNm{at.x + Nm(500'000), at.y}, Ddeg(0)}});
    }
    const ApplyResult result = session.Apply(transaction);
    ASSERT_TRUE(result.isCommitted);
    EXPECT_EQ(result.newRevision, 1U);
    std::vector<std::string> expected{footprints[0].refdes, footprints[1].refdes};
    std::ranges::sort(expected);
    EXPECT_EQ(result.modifiedRefdes, expected);
    EXPECT_EQ(result.metricsDelta.unconnected, result.metrics.unconnected - metricsBefore.unconnected);
    EXPECT_EQ(result.metricsDelta.ratsnestLength,
              result.metrics.ratsnestLength - metricsBefore.ratsnestLength);
    EXPECT_FALSE(result.staleZoneIds.empty()); // ecc83's GND zone is under its parts
    EXPECT_EQ(session.GetMetricsConst(), result.metrics);
    // The journal keeps the ops with the footprint each resolved to.
    const JournalEntry& entry = session.GetJournalConst().GetEntriesConst().back();
    ASSERT_EQ(entry.ops.size(), 2U);
    EXPECT_EQ(entry.ops[1].footprintId, footprints[1].id);
    EXPECT_EQ(entry.intent, "move two parts");
}

// ── Journal size and limit (M3-T10) ──

// The first footprint (by ID) that isn't locked: ops on it are accepted.
FootprintInfo FirstUnlocked(const Session& session)
{
    const std::vector<FootprintInfo> footprints = session.ListFootprints();
    const auto it =
        std::ranges::find_if(footprints, [](const FootprintInfo& f) { return !f.placement.isLocked; });
    EXPECT_NE(it, footprints.end());
    return *it;
}

Transaction OneOp(const std::string& intent, Op op)
{
    Transaction transaction;
    transaction.intent = intent;
    transaction.ops.push_back(std::move(op));
    return transaction;
}

TEST(SessionJournalTest, TheEntryAfterTheLimitIsRefusedAndChangesNothing)
{
    SessionOptions options = Options();
    options.maxJournalEntries = 2;
    Session session(Ecc83(), options);
    const FootprintInfo footprint = FirstUnlocked(session);
    const Transaction flip = OneOp("flip", {"flip", "test", {}, Flip{Uuid(footprint)}});
    ASSERT_TRUE(session.Apply(flip).isCommitted);
    ASSERT_TRUE(session.Apply(flip).isCommitted);
    const BoardFingerprint before = session.ComputeFingerprint();
    const std::size_t bytesBefore = session.GetJournalConst().GetBytes();

    const ApplyResult full = session.Apply(flip);
    EXPECT_FALSE(full.isCommitted);
    const ErrorInfo error = full.transactionError.value_or(ErrorInfo{});
    EXPECT_EQ(error.code, error_code::k_journalFull);
    EXPECT_NE(error.hint.find("GetJournal"), std::string::npos);
    ASSERT_EQ(full.results.size(), 1U);
    EXPECT_EQ(full.results[0].status, OpResult::Status::k_Skipped);
    EXPECT_EQ(full.newRevision, 2U);

    const ApplyResult undo = session.Undo(0, "undo everything");
    EXPECT_EQ(undo.transactionError.value_or(ErrorInfo{}).code, error_code::k_journalFull);

    Transaction dryRun = flip; // adds no entry, so it still works
    dryRun.isDryRun = true;
    const ApplyResult measured = session.Apply(dryRun);
    EXPECT_FALSE(measured.transactionError.has_value());
    EXPECT_EQ(measured.results[0].status, OpResult::Status::k_Ok);

    EXPECT_EQ(session.GetHeadRevision(), 2U);
    EXPECT_EQ(session.ComputeFingerprint(), before);
    EXPECT_EQ(session.GetJournalConst().GetBytes(), bytesBefore);
}

// L1-F2 (B623): the undo memory's byte limit. Eight flips fill the journal to the limit exactly (the same
// edits give the same bytes): the ninth change is refused and changes nothing, a dry run still works, an undo
// and a redo still work in the undo's margin (a quarter of the limit), undo and redo are refused once the
// margin runs out, and the journal of the refused session replays as it is.
TEST(SessionJournalTest, TheByteLimitRefusesTheNextChangeAndUndoKeepsAMargin)
{
    constexpr int k_flips = 8;
    const auto flipAll = [](Session& session) {
        const Transaction flip = OneOp("flip", {"flip", "test", {}, Flip{Uuid(FirstUnlocked(session))}});
        for (int i = 0; i < k_flips; ++i) {
            ASSERT_TRUE(session.Apply(flip).isCommitted) << "flip " << i;
        }
    };
    std::uint64_t limit = 0;
    {
        Session probe(Ecc83(), Options());
        flipAll(probe);
        limit = probe.GetJournalConst().GetBytes();
    }
    std::optional<JournalHeader> header;
    std::optional<Journal> journal;
    BoardFingerprint atEnd;
    {
        SessionOptions options = Options();
        options.maxJournalBytes = limit;
        Session session(Ecc83(), options);
        flipAll(session);
        ASSERT_EQ(session.GetJournalConst().GetBytes(), limit);
        const Transaction flip = OneOp("flip", {"flip", "test", {}, Flip{Uuid(FirstUnlocked(session))}});
        const BoardFingerprint before = session.ComputeFingerprint();

        const ApplyResult full = session.Apply(flip);
        EXPECT_FALSE(full.isCommitted);
        const ErrorInfo error = full.transactionError.value_or(ErrorInfo{});
        EXPECT_EQ(error.code, error_code::k_journalFull);
        EXPECT_NE(error.message.find("undo memory of this session is full"), std::string::npos)
            << error.message;
        EXPECT_NE(error.message.find("nothing was changed"), std::string::npos) << error.message;
        EXPECT_NE(error.hint.find("save the board, then open the saved board again"), std::string::npos)
            << error.hint;
        EXPECT_NE(error.hint.find("undo still works"), std::string::npos) << error.hint;
        ASSERT_EQ(full.results.size(), 1U);
        EXPECT_EQ(full.results[0].status, OpResult::Status::k_Skipped);
        EXPECT_EQ(full.newRevision, static_cast<std::uint64_t>(k_flips));
        EXPECT_EQ(session.GetHeadRevision(), static_cast<std::uint64_t>(k_flips));
        EXPECT_EQ(session.GetJournalConst().GetEntriesConst().size(), static_cast<std::size_t>(k_flips));
        EXPECT_EQ(session.GetJournalConst().GetBytes(), limit);
        EXPECT_EQ(session.ComputeFingerprint(), before);

        Transaction dryRun = flip; // adds no entry, so it still works
        dryRun.isDryRun = true;
        EXPECT_FALSE(session.Apply(dryRun).transactionError.has_value());

        // Undo and redo in the margin, back and forth, until the margin runs out; then neither changes
        // anything.
        int steps = 0;
        std::optional<ErrorInfo> refused;
        for (; steps < 100 && !refused; ++steps) {
            const auto to = static_cast<std::uint64_t>(steps % 2 == 0 ? k_flips - 1 : k_flips); // undo, redo
            const BoardFingerprint now = session.ComputeFingerprint();
            const std::uint64_t head = session.GetHeadRevision();
            const std::uint64_t bytes = session.GetJournalConst().GetBytes();
            const ApplyResult undone = session.Undo(to, "test: undo in the margin");
            refused = undone.transactionError;
            if (refused) {
                EXPECT_FALSE(undone.isCommitted);
                EXPECT_EQ(session.GetHeadRevision(), head);
                EXPECT_EQ(session.GetJournalConst().GetBytes(), bytes);
                EXPECT_EQ(session.ComputeFingerprint(), now);
            }
        }
        EXPECT_GE(steps, 3) << "an undo and a redo must work at the limit";
        const ErrorInfo undoError = refused.value_or(ErrorInfo{});
        EXPECT_EQ(undoError.code, error_code::k_journalFull) << "the margin never ran out";
        EXPECT_NE(undoError.message.find("even for an undo"), std::string::npos) << undoError.message;
        EXPECT_LE(session.GetJournalConst().GetBytes(), limit + limit / k_undoMarginDivisor);
        header = session.GetHeaderConst();
        journal = session.GetJournalConst();
        atEnd = session.ComputeFingerprint();
    }
    const ReplayResult replay = Session::Replay(Ecc83(), *header, *journal); // replay has no limit
    EXPECT_FALSE(replay.error.has_value()) << replay.error.value_or(ErrorInfo{}).message;
    EXPECT_EQ(replay.fingerprint, atEnd);
}

// Where one entry's bytes go, for a move, a turn, a flip and an undo, on each core board (printed for the
// M3 plan, T10). The part changed is the first unlocked one by ID; its text count drives the size.
TEST(SessionJournalTest, EntryBytesPerKindOnTheCoreBoards)
{
    for (const TestBoard& board : perfboard::test_boards::LoadTestBoards({"core"})) {
        SCOPED_TRACE(board.name);
        Session session(board.path, Options());
        const FootprintInfo footprint = FirstUnlocked(session);
        const PointNm& at = footprint.placement.anchor;
        const std::array<Transaction, 3> edits{
            OneOp("move", {"move",
                           "make room",
                           {},
                           PlaceAt{Uuid(footprint),
                                   {at.x + Nm(1'000'000), at.y},
                                   footprint.placement.angle,
                                   Side::k_Unspecified}}),
            OneOp("turn", {"turn", "align pin 1", {}, Rotate{Uuid(footprint), Ddeg(900)}}),
            OneOp("flip", {"flip", "to the bottom", {}, Flip{Uuid(footprint)}})};
        for (const Transaction& edit : edits) {
            ASSERT_TRUE(session.Apply(edit).isCommitted) << edit.intent;
        }
        ASSERT_TRUE(session.Undo(0, "back to the start").isCommitted);
        std::size_t sum = 0;
        for (const JournalEntry& entry : session.GetJournalConst().GetEntriesConst()) {
            const EntryBytes bytes = MeasureEntry(entry);
            sum += bytes.Total();
            const std::size_t texts = entry.after.empty() ? 0 : entry.after.front().texts.size();
            std::cout << std::format(
                "[ journal ] {} {:5}: {:5} B = before {:4} + after {:4} + ops {:3} + other {:3}"
                " | ids {:4}, text snapshots {:4} ({} texts)\n",
                board.name, entry.kind == JournalEntry::Kind::k_Undo ? "undo" : entry.intent, bytes.Total(),
                bytes.before, bytes.after, bytes.ops, bytes.other, bytes.ids, bytes.texts, texts);
            EXPECT_EQ(bytes.Total(), bytes.before + bytes.after + bytes.ops + bytes.other);
            EXPECT_LE(bytes.texts, bytes.before + bytes.after);
        }
        EXPECT_EQ(session.GetJournalConst().GetBytes(), sum);
    }
}

} // namespace
