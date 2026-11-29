// M5-T10 (B7, B8, B477, B497, B601, B610, B614): the refill on request through the Session, mostly on
// tests/boards/unused-layers (its README: two inner pours saved unfilled, vias and pads with "remove unused
// layers", a part, Z1, whose own copper zone is saved filled).
//
// 1. A refill alone is one REFILL entry; its undo and redo give the fingerprints back exactly (fills and
//    overrides), an undo to revision 0 gives the board as loaded (Z1's fill too, B477), and the journal, read
//    back from its line, replays to the same fingerprint, entry by entry. The pours' age after every step
//    (B497, B610).
// 2. B614: a refill resets the kept findings; its own scoped check and a check of an undo over it are
//    refused and say why; a full DRC starts them again, and the next edit is judged.
// 3. Ops and a refill in one call: two entries, the ops' check, the refill's report; JOURNAL_FULL counts
//    both.
// 4. What is refused, nothing changed: a refill in a dry run, after ops that were all refused, in an undo,
//    and (B601) of tied pours, which names them and can't hang.
// 5. Determinism: the same edits and refills give byte-identical journals whatever size KiCad's pool had
//    before (the refill asks for all its threads), and a refill draws no KiCad ID on the board thread (the
//    next drawn ID is the one of the same edits with no refill).
// 6. Long (exit check 12): 20 cycles of an edit, a refill, its undo and its redo on One-Air-Max, cm5,
//    tinytapeout and unused-layers, every fingerprint exact, then an undo to the board as loaded and a replay
//    of the journal. The refill's time and the saved fills' bytes are printed (a shared machine's times, not
//    a result).
//
// License: GPL-3.0-or-later (links KiCad).

#include "Deadline.hpp"
#include "KeptFindingsJudge.hpp"
#include "ScopedDrcJudge.hpp"
#include "ScopedDrcOracle.hpp"
#include "TestBoards.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/ErrorCode.hpp"
#include "perfboard/core/Units.hpp"
#include "perfboard/kernel/Journal.hpp"
#include "perfboard/kernel/JsonCodec.hpp"
#include "perfboard/kernel/Op.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kernel/SessionTypes.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardFingerprint.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/KicadThreads.hpp"
#include "perfboard/kicad/ZoneTies.hpp"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <gtest/gtest.h>
#include <iostream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace perfboard::oracle {
namespace {

using kernel::ApplyResult;
using kernel::JournalEntry;
using kernel::Session;
using kicad::BoardFingerprint;

// A refill of a big board takes about a second; ten minutes leave room for a busy machine and a replay.
constexpr std::chrono::seconds k_refillLimit{600};
constexpr std::int64_t k_mmNm = 1'000'000;
constexpr int k_cycles = 20;

kernel::SessionOptions Options(const bool shouldFingerprintEntries = false)
{
    return {
        .engineCommit = "test", .kicadCommit = "test", .shouldFingerprintEntries = shouldFingerprintEntries};
}

std::filesystem::path Board(const std::string_view stem)
{
    return test_boards::FindTestBoard(stem).path;
}

// What `value` holds; a test that reaches here without it fails (and lint sees the access checked).
template <typename T> const T& Have(const std::optional<T>& value, const std::string_view what)
{
    if (!value) {
        throw std::runtime_error(std::string(what) + " is missing");
    }
    return *value;
}

// tests/boards/zone-twins (B601): not a corpus board, read where it lies.
std::filesystem::path ZoneTwinsBoard()
{
    return std::filesystem::path(PERFBOARD_REPO_ROOT) / "tests/boards/zone-twins/zone-twins.kicad_pcb";
}

kernel::Transaction RefillAlone(const bool shouldCheck = false)
{
    kernel::Transaction transaction;
    transaction.intent = "test: refill";
    transaction.checks.refillZones = true;
    transaction.checks.scopedDrc = shouldCheck;
    return transaction;
}

kicad::FootprintInfo Part(const Session& session, const std::string& refdes)
{
    const std::vector<kicad::FootprintInfo> parts = session.ListFootprints();
    const auto found = std::ranges::find(parts, refdes, &kicad::FootprintInfo::refdes);
    if (found == parts.end()) {
        throw std::runtime_error("the board has no " + refdes);
    }
    return *found;
}

// `refdes` moved `dxNm` to the right, as one transaction.
kernel::Transaction Move(const Session& session, const std::string& refdes, const std::int64_t dxNm,
                         const bool shouldCheck = false)
{
    const kicad::FootprintInfo part = Part(session, refdes);
    kernel::PlaceAt place;
    place.item = {.kind = kernel::ItemRef::Kind::k_Uuid, .value = part.id};
    place.position = {.x = part.placement.anchor.x + core::Nm(dxNm), .y = part.placement.anchor.y};
    place.rotation = part.placement.angle;
    kernel::Transaction transaction;
    transaction.intent = "test: move " + refdes;
    transaction.checks.scopedDrc = shouldCheck;
    transaction.ops.push_back({.opId = "move", .rationale = {}, .sources = {}, .kind = place});
    return transaction;
}

kernel::CheckPolicy ScopedDrcPolicy()
{
    kernel::CheckPolicy checks;
    checks.scopedDrc = true;
    return checks;
}

kernel::PourAge Fresh(const std::uint64_t filledAt)
{
    return {.hasPours = true, .filledAtRevision = filledAt, .staleSince = std::nullopt};
}

kernel::PourAge Stale(const std::uint64_t filledAt, const std::uint64_t since)
{
    return {.hasPours = true, .filledAtRevision = filledAt, .staleSince = since};
}

ApplyResult RefillUnderDeadline(Session& session, const kernel::Transaction& transaction)
{
    const test_time::Deadline deadline(k_refillLimit, "SessionRefillTest: the refill");
    return session.Apply(transaction);
}

// What a session left: its journal's line and the fingerprint at its head.
struct Left
{
    std::string journalLine;
    BoardFingerprint atHead;
};

Left LeftBy(Session& session)
{
    const BoardFingerprint atHead = session.ComputeFingerprint();
    return {kernel::JournalLine(session.GetHeaderConst(), session.GetJournalConst(), atHead), atHead};
}

// The journal read back from its line and replayed on a fresh load (no other session may be open).
void ExpectReplays(const std::filesystem::path& board, const Left& left)
{
    const kernel::ParsedJournal parsed = kernel::ParseJournalLine(left.journalLine);
    ASSERT_TRUE(parsed.loaded.has_value()) << parsed.error;
    const kernel::LoadedJournal& loaded = Have(parsed.loaded, "the journal");
    const kernel::ReplayResult replay = Session::Replay(board, loaded.header, loaded.journal);
    EXPECT_FALSE(replay.error.has_value()) << replay.error.value_or(kernel::ErrorInfo{}).message;
    EXPECT_EQ(replay.entriesReplayed, static_cast<std::int64_t>(loaded.journal.GetHeadRevision()));
    EXPECT_EQ(replay.fingerprint, std::optional<BoardFingerprint>(left.atHead));
}

// The refill alone that just made revision 2 after Z1's move at revision 1 (which left the board with
// `metricsBefore`), as its answer and its journal entry should be.
void ExpectTheRefill(const Session& session, const ApplyResult& refilled,
                     const kicad::BoardMetrics& metricsBefore)
{
    ASSERT_TRUE(refilled.isCommitted);
    EXPECT_EQ(refilled.newRevision, 2U);
    EXPECT_TRUE(refilled.results.empty());
    EXPECT_TRUE(refilled.modifiedRefdes.empty());
    EXPECT_TRUE(refilled.staleZoneIds.empty());
    EXPECT_EQ(refilled.pours, Fresh(2));
    ASSERT_TRUE(refilled.refill.has_value());
    const kernel::RefillReport& report = Have(refilled.refill, "the refill's report");
    EXPECT_EQ(report.revision, 2U);
    EXPECT_EQ(report.zones, 2);
    EXPECT_EQ(report.zoneLayers, 2);
    EXPECT_EQ(report.zoneLayersChanged, 2); // both saved unfilled
    EXPECT_EQ(report.poursBefore, Stale(0, 1));
    EXPECT_EQ(report.metricsBefore, metricsBefore);
    EXPECT_TRUE(refilled.whyNotChecked.empty()); // no check was asked
    const JournalEntry& entry = session.GetJournalConst().GetEntriesConst().back();
    EXPECT_EQ(entry.kind, JournalEntry::Kind::k_Refill);
    EXPECT_TRUE(entry.ops.empty());
    EXPECT_TRUE(entry.after.empty());
    ASSERT_EQ(entry.undo.size(), 1U);
    const auto* step = std::get_if<kernel::RoutingStep>(&entry.undo.front());
    ASSERT_NE(step, nullptr);
    EXPECT_TRUE(step->summary.createdIds.empty());
    EXPECT_EQ(step->summary.fillDigestsAfter.size(), 2U);
    ASSERT_TRUE(step->record.has_value());
    // The journal's size estimate counts the saved fills (B14).
    EXPECT_GE(kernel::MeasureEntry(entry).routing,
              Have(step->record, "the refill's record").fillsBeforeBytes);
}

TEST(SessionRefillTest, ARefillIsOneEntryAndItsUndoAndRedoAreExact)
{
    Left left;
    {
        Session session(Board("unused-layers"), Options(true));
        const BoardFingerprint atLoad = session.ComputeFingerprint();
        EXPECT_EQ(session.GetPourAgeConst(), Fresh(0));
        const ApplyResult moved = session.Apply(Move(session, "Z1", k_mmNm)); // rev 1: Z1's own zone emptied
        ASSERT_TRUE(moved.isCommitted);
        EXPECT_EQ(moved.pours, Stale(0, 1));
        const BoardFingerprint atMoved = session.ComputeFingerprint();
        ExpectTheRefill(session, RefillUnderDeadline(session, RefillAlone()), moved.metrics); // rev 2
        const BoardFingerprint atRefill = session.ComputeFingerprint();
        EXPECT_NE(atRefill, atMoved);

        const ApplyResult undone = session.Undo(1, "test: the refill back");
        EXPECT_EQ(undone.routingMismatches + undone.netsNotRestored, 0);
        EXPECT_EQ(session.ComputeFingerprint(), atMoved);
        EXPECT_EQ(undone.pours, Stale(0, 1));
        const ApplyResult redone = session.Undo(2, "test: the refill again");
        EXPECT_EQ(redone.routingMismatches, 0);
        EXPECT_EQ(session.ComputeFingerprint(), atRefill);
        EXPECT_EQ(redone.pours, Fresh(2));
        // Back to the board as loaded, through the refill and Z1's move: Z1's own zone fill comes back
        // (B477), so "fresh" is right (B610).
        const ApplyResult toLoad = session.Undo(0, "test: the board as loaded");
        EXPECT_EQ(toLoad.routingMismatches, 0);
        EXPECT_EQ(session.ComputeFingerprint(), atLoad);
        EXPECT_EQ(toLoad.pours, Fresh(0));
        left = LeftBy(session);
    } // one board per process: the session is gone before the replay loads the board again
    EXPECT_NE(left.journalLine.find(R"("kind":"REFILL")"), std::string::npos);
    ExpectReplays(Board("unused-layers"), left);
}

// The edit's check, judged against full DRCs before (`fullBefore`, updated) and after it (as
// EditFindingsTest).
void ExpectJudged(Session& session, const kernel::FindingSet& keptBefore, const ApplyResult& applied,
                  DrcResult& fullBefore)
{
    ASSERT_TRUE(applied.check.has_value());
    const kernel::EditCheck& check = Have(applied.check, "the edit's check");
    ASSERT_TRUE(check.findings.hasBase);
    const DrcResult fullAfter = session.RunDrc(Session::FindingBase::k_Keep);
    const KeptJudgement judgement =
        JudgeKeptFindings(keptBefore, check.findings, session.GetFindingsConst(), fullBefore, fullAfter,
                          session.GetPourIdsConst(), NotCheckedTypes(check.scoped));
    EXPECT_EQ(judgement.Problems(), 0);
    EXPECT_GT(judgement.keptCompared, 0);
    fullBefore = fullAfter;
}

// B614: the fills decide which pads are joined and what the pours' findings are, so a refill makes the kept
// findings unknown; a scoped DRC never looks at pours, so it can't check a refill either.
TEST(SessionRefillTest, ARefillResetsTheKeptFindings)
{
    Session session(Board("unused-layers"), Options());
    DrcResult full = session.RunDrc();
    kernel::FindingSet kept = session.GetFindingsConst();
    const ApplyResult edit = session.Apply(Move(session, "R1", k_mmNm, true));
    ExpectJudged(session, kept, edit, full);

    const ApplyResult refilled = RefillUnderDeadline(session, RefillAlone(true));
    ASSERT_TRUE(refilled.isCommitted);
    EXPECT_FALSE(refilled.check.has_value());
    EXPECT_NE(refilled.whyNotChecked.find("never looks at copper pours"), std::string::npos)
        << refilled.whyNotChecked;
    EXPECT_FALSE(session.GetFindingsConst().HasBase());
    const kernel::ScopedDrcAnswer ofRefill = session.RunScopedDrc();
    const kernel::ErrorInfo refusal = Have(ofRefill.error, "the scoped DRC's refusal");
    EXPECT_EQ(refusal.code, kernel::error_code::k_unsupportedScope);
    EXPECT_NE(refusal.message.find("refilled the copper pours"), std::string::npos);

    const ApplyResult unbased = session.Apply(Move(session, "C1", k_mmNm, true));
    EXPECT_FALSE(Have(unbased.check, "the edit's check").findings.hasBase);
    full = session.RunDrc(); // a fresh base, the pours' findings checked too
    kept = session.GetFindingsConst();
    const ApplyResult based = session.Apply(Move(session, "C2", k_mmNm, true));
    ExpectJudged(session, kept, based, full);

    // An undo back over the refill: committed, not checked, and it says why; nothing is known afterwards.
    const ApplyResult overRefill = session.Undo(1, "test: back over the refill", ScopedDrcPolicy());
    EXPECT_TRUE(overRefill.isCommitted);
    EXPECT_FALSE(overRefill.check.has_value());
    EXPECT_NE(overRefill.whyNotChecked.find("refilled the copper pours"), std::string::npos)
        << overRefill.whyNotChecked;
    EXPECT_FALSE(session.GetFindingsConst().HasBase());
    EXPECT_EQ(overRefill.pours, Stale(0, 1)); // the fills of revision 1: the load's, R1 moved since
}

TEST(SessionRefillTest, OpsAndARefillInOneCallAreTwoEntries)
{
    kernel::SessionOptions options = Options();
    options.maxJournalEntries = 2;
    Session session(Board("unused-layers"), options);
    static_cast<void>(session.RunDrc());
    kernel::Transaction both = Move(session, "R1", k_mmNm, true);
    both.checks.refillZones = true;
    both.expectRevision = 0;
    const ApplyResult result = RefillUnderDeadline(session, both);
    ASSERT_TRUE(result.isCommitted);
    EXPECT_EQ(result.newRevision, 2U);
    ASSERT_EQ(result.results.size(), 1U);
    EXPECT_EQ(result.results.front().status, kernel::OpResult::Status::k_Ok);
    EXPECT_EQ(result.modifiedRefdes, std::vector<std::string>{"R1"});
    // The ops' edit, checked against the full DRC's base.
    const kernel::EditCheck& opsCheck = Have(result.check, "the ops' check");
    EXPECT_TRUE(opsCheck.findings.hasBase);
    EXPECT_EQ(opsCheck.revision, 1U);       // the ops' revision, not the refill's
    EXPECT_EQ(opsCheck.pours, Stale(0, 1)); // made on the ops' stale pours
    EXPECT_EQ(Have(result.refill, "the refill's report").revision, 2U);
    EXPECT_EQ(Have(result.refill, "the refill's report").poursBefore, Stale(0, 1));
    EXPECT_EQ(result.pours, Fresh(2));
    EXPECT_FALSE(session.GetFindingsConst().HasBase());
    const std::vector<JournalEntry>& entries = session.GetJournalConst().GetEntriesConst();
    ASSERT_EQ(entries.size(), 2U);
    EXPECT_EQ(entries[0].kind, JournalEntry::Kind::k_Apply);
    EXPECT_EQ(entries[0].expectRevision, std::optional<std::uint64_t>(0));
    EXPECT_EQ(entries[1].kind, JournalEntry::Kind::k_Refill);
    EXPECT_FALSE(entries[1].expectRevision.has_value()); // it follows the ops' entry
    const ApplyResult full = session.Apply(RefillAlone());
    EXPECT_FALSE(full.isCommitted);
    EXPECT_EQ(full.transactionError.value_or(kernel::ErrorInfo{}).code, kernel::error_code::k_journalFull);
}

// JOURNAL_FULL counts both entries: with room for the ops' entry only, nothing is done at all.
TEST(SessionRefillTest, OpsAndARefillNeedRoomForBoth)
{
    kernel::SessionOptions options = Options();
    options.maxJournalEntries = 1;
    Session session(Board("unused-layers"), options);
    const BoardFingerprint atLoad = session.ComputeFingerprint();
    kernel::Transaction both = Move(session, "R1", k_mmNm);
    both.checks.refillZones = true;
    const ApplyResult refused = session.Apply(both);
    EXPECT_FALSE(refused.isCommitted);
    EXPECT_EQ(refused.transactionError.value_or(kernel::ErrorInfo{}).code, kernel::error_code::k_journalFull);
    ASSERT_EQ(refused.results.size(), 1U);
    EXPECT_EQ(refused.results.front().status, kernel::OpResult::Status::k_Skipped);
    EXPECT_EQ(session.GetHeadRevision(), 0U);
    EXPECT_EQ(session.ComputeFingerprint(), atLoad);
}

TEST(SessionRefillTest, WhatIsRefusedChangesNothing)
{
    Session session(Board("unused-layers"), Options());
    const BoardFingerprint atLoad = session.ComputeFingerprint();
    kernel::Transaction dryRun = Move(session, "R1", k_mmNm);
    dryRun.checks.refillZones = true;
    dryRun.isDryRun = true;
    EXPECT_EQ(session.Apply(dryRun).transactionError.value_or(kernel::ErrorInfo{}).code,
              kernel::error_code::k_unsupportedCheck);
    kernel::Transaction rejected = RefillAlone();
    rejected.ops.push_back(
        {.opId = "nope",
         .rationale = {},
         .sources = {},
         .kind = kernel::Flip{.item = {.kind = kernel::ItemRef::Kind::k_Refdes, .value = "NO_SUCH_PART"}}});
    const ApplyResult afterRejected = session.Apply(rejected); // its only op refused: no refill either
    EXPECT_FALSE(afterRejected.isCommitted);
    EXPECT_FALSE(afterRejected.refill.has_value());
    kernel::Transaction stale = RefillAlone();
    stale.expectRevision = 5;
    EXPECT_EQ(session.Apply(stale).transactionError.value_or(kernel::ErrorInfo{}).code,
              kernel::error_code::k_staleRevision);
    ASSERT_TRUE(session.Apply(Move(session, "R1", k_mmNm)).isCommitted);
    kernel::CheckPolicy refill;
    refill.refillZones = true;
    EXPECT_EQ(session.Undo(0, "test", refill).transactionError.value_or(kernel::ErrorInfo{}).code,
              kernel::error_code::k_unsupportedCheck);
    EXPECT_EQ(session.GetHeadRevision(), 1U);
    static_cast<void>(session.Undo(0, "test: back"));
    EXPECT_EQ(session.ComputeFingerprint(), atLoad);
}

// The review's call: with allow_partial, a refill asked for is made even when every op was refused, as a
// refill alone (its entry keeps the caller's expected revision).
TEST(SessionRefillTest, APartialTransactionWhoseOpsWereAllRefusedStillRefills)
{
    Session session(Board("unused-layers"), Options());
    kernel::Transaction partial = RefillAlone();
    partial.isAtomic = false;
    partial.expectRevision = 0;
    partial.ops.push_back(
        {.opId = "nope",
         .rationale = {},
         .sources = {},
         .kind = kernel::Flip{.item = {.kind = kernel::ItemRef::Kind::k_Refdes, .value = "NO_SUCH_PART"}}});
    const ApplyResult result = RefillUnderDeadline(session, partial);
    ASSERT_TRUE(result.isCommitted);
    ASSERT_EQ(result.results.size(), 1U);
    EXPECT_EQ(result.results.front().status, kernel::OpResult::Status::k_Rejected);
    EXPECT_EQ(result.newRevision, 1U);
    EXPECT_EQ(Have(result.refill, "the refill's report").revision, 1U);
    const std::vector<JournalEntry>& entries = session.GetJournalConst().GetEntriesConst();
    ASSERT_EQ(entries.size(), 1U);
    EXPECT_EQ(entries[0].kind, JournalEntry::Kind::k_Refill);
    EXPECT_EQ(entries[0].expectRevision, std::optional<std::uint64_t>(0));
}

// The review's must-fix: a refill that fails inside KiCad breaks the session (the board matches no revision);
// a refusal before anything changed (k_Conflict) does not. The test hook throws where the refill would start.
TEST(SessionRefillTest, ARefillThatFailsBreaksTheSessionButARefusalDoesNot)
{
    kernel::SessionOptions options = Options();
    core::ErrorCode code = core::ErrorCode::k_Conflict;
    options.testFault = [&code](const std::string_view step) {
        if (step == "refill") {
            throw core::EngineException(code, "a test's failure");
        }
    };
    Session session(Board("unused-layers"), options);
    EXPECT_THROW(static_cast<void>(session.Apply(RefillAlone())), core::EngineException);
    EXPECT_EQ(session.GetHeadRevision(), 0U);
    EXPECT_TRUE(session.Apply(Move(session, "R1", k_mmNm)).isCommitted); // still usable
    code = core::ErrorCode::k_Internal;
    EXPECT_THROW(static_cast<void>(session.Apply(RefillAlone())), core::EngineException);
    EXPECT_THROW(static_cast<void>(session.Apply(Move(session, "R2", k_mmNm))),
                 core::EngineException); // broken
}

// B477 with two real saves of one zone merged: Z1 moved twice in a row, then undo to the load, redo to 2,
// undo to 1, each fingerprint checked (the oldest save is the filled one, the second the empty one).
TEST(SessionRefillTest, TwoMovesOfAPartWithAFilledZoneUndoAndRedoExactly)
{
    Session session(Board("unused-layers"), Options());
    const BoardFingerprint atLoad = session.ComputeFingerprint();
    ASSERT_TRUE(session.Apply(Move(session, "Z1", k_mmNm)).isCommitted); // rev 1
    const BoardFingerprint atOne = session.ComputeFingerprint();
    ASSERT_TRUE(session.Apply(Move(session, "Z1", k_mmNm)).isCommitted); // rev 2
    const BoardFingerprint atTwo = session.ComputeFingerprint();
    EXPECT_TRUE(session.Undo(0, "test: the load").isCommitted); // rev 3
    EXPECT_EQ(session.ComputeFingerprint(), atLoad);
    EXPECT_TRUE(session.Undo(2, "test: redo to 2").isCommitted); // rev 4
    EXPECT_EQ(session.ComputeFingerprint(), atTwo);
    EXPECT_TRUE(session.Undo(1, "test: back to 1").isCommitted); // rev 5
    EXPECT_EQ(session.ComputeFingerprint(), atOne);
    EXPECT_TRUE(session.Undo(0, "test: the load again").isCommitted);
    EXPECT_EQ(session.ComputeFingerprint(), atLoad);
}

// B601: tied pours are refused before KiCad's fill is called (it would wait forever), naming both pours.
TEST(SessionRefillTest, ARefillOfTiedPoursIsRefusedAndCantHang)
{
    Session session(ZoneTwinsBoard(), Options());
    kicad::CopyZoneIdForTest(session.GetBoardForTests(), 0, 1);
    const BoardFingerprint before = session.ComputeFingerprint();
    const ApplyResult tied = RefillUnderDeadline(session, RefillAlone());
    EXPECT_FALSE(tied.isCommitted);
    const kernel::ErrorInfo error = tied.transactionError.value_or(kernel::ErrorInfo{});
    EXPECT_EQ(error.code, kernel::error_code::k_zonesTied);
    EXPECT_NE(error.message.find("F.Cu"), std::string::npos) << error.message;
    EXPECT_EQ(error.involved.size(), 2U);
    EXPECT_EQ(session.GetHeadRevision(), 0U);
    EXPECT_EQ(session.ComputeFingerprint(), before);
}

// What the same edits leave, as a run below asks for them: R1 moved, Z1 moved, each followed by a refill (or
// not), each refill undone and redone (or not); KiCad's pool set to `poolBefore` threads first.
struct EditsRun
{
    std::string journal;
    std::string nextId; // the next KiCad ID the board thread draws
};

enum class Refills : std::uint8_t { k_None, k_Alone, k_UndoneAndRedone };

EditsRun RunEdits(const Refills refills, const std::size_t poolBefore)
{
    Session session(Board("unused-layers"), Options());
    kicad::SizeKicadThreadPool(poolBefore);
    const auto refill = [&session, refills] {
        if (refills == Refills::k_None) {
            return;
        }
        const std::uint64_t before = session.GetHeadRevision();
        EXPECT_TRUE(RefillUnderDeadline(session, RefillAlone()).isCommitted);
        if (refills == Refills::k_UndoneAndRedone) {
            const std::uint64_t filled = session.GetHeadRevision();
            EXPECT_TRUE(session.Undo(before, "test: the refill back").isCommitted);
            EXPECT_TRUE(session.Undo(filled, "test: the refill again").isCommitted);
        }
    };
    EXPECT_TRUE(session.Apply(Move(session, "R1", k_mmNm)).isCommitted);
    refill();
    EXPECT_TRUE(session.Apply(Move(session, "Z1", 2 * k_mmNm)).isCommitted);
    refill();
    EditsRun run;
    run.nextId = kicad::DrawKicadItemId();
    run.journal = LeftBy(session).journalLine;
    return run;
}

// The refills don't depend on the pool's size before them (each asks for all of KiCad's threads).
TEST(SessionRefillTest, TheSameRefillsGiveTheSameJournalAtAnyPoolSize)
{
    const EditsRun oneThread = RunEdits(Refills::k_UndoneAndRedone, 1);
    const EditsRun all = RunEdits(Refills::k_UndoneAndRedone, kicad::CountAllKicadThreads());
    EXPECT_EQ(oneThread.journal, all.journal);
    EXPECT_NE(all.journal.find(R"("kind":"REFILL")"), std::string::npos);
}

// A refill moves no later KiCad ID: after the same edits with refills the board thread draws the ID it draws
// with none. (Its undo and redo are commits that copy a part, as every placement commit does, and so draw
// IDs: nothing of ours puts a drawn ID on the board, B447.)
TEST(SessionRefillTest, ARefillDrawsNoId)
{
    const EditsRun none = RunEdits(Refills::k_None, kicad::CountAllKicadThreads());
    const EditsRun refilled = RunEdits(Refills::k_Alone, kicad::CountAllKicadThreads());
    EXPECT_EQ(refilled.nextId, none.nextId);
    EXPECT_NE(refilled.journal, none.journal);
}

// Exit check 12: 20 cycles of a seeded edit, a refill, its undo and its redo, every fingerprint exact (the
// fills, every pad and via override), then back to the board as loaded and a replay of the journal.
class SessionRefillCycles : public ::testing::TestWithParam<std::string>
{
};

TEST_P(SessionRefillCycles, TwentyRefillCyclesAreExactAndReplay)
{
    Left left;
    {
        Session session(Board(GetParam()), Options());
        const BoardFingerprint atLoad = session.ComputeFingerprint();
        EditMaker maker(7);
        std::vector<double> refillMs;
        std::size_t savedBytes = 0;
        std::int64_t changed = 0;
        for (int cycle = 0; cycle < k_cycles; ++cycle) {
            static_cast<void>(ApplyEdit(session, maker.Next(session)));
            const std::uint64_t edited = session.GetHeadRevision();
            const BoardFingerprint atEdit = session.ComputeFingerprint();
            const ApplyResult refilled = RefillUnderDeadline(session, RefillAlone());
            ASSERT_TRUE(refilled.isCommitted) << "cycle " << cycle;
            const kernel::RefillReport& report = Have(refilled.refill, "the refill's report");
            refillMs.push_back(report.refillMs);
            changed += report.zoneLayersChanged;
            const auto& step = std::get<kernel::RoutingStep>(
                session.GetJournalConst().GetEntriesConst().back().undo.front());
            savedBytes = std::max(savedBytes, step.record.value_or(kicad::RoutingRecord{}).fillsBeforeBytes);
            const std::uint64_t filled = session.GetHeadRevision();
            const BoardFingerprint atFill = session.ComputeFingerprint();
            const ApplyResult undone = session.Undo(edited, "test: the refill back");
            EXPECT_EQ(undone.routingMismatches + undone.netsNotRestored, 0) << "cycle " << cycle;
            EXPECT_EQ(session.ComputeFingerprint(), atEdit) << "cycle " << cycle;
            const ApplyResult redone = session.Undo(filled, "test: the refill again");
            EXPECT_EQ(redone.routingMismatches + redone.netsNotRestored, 0) << "cycle " << cycle;
            EXPECT_EQ(session.ComputeFingerprint(), atFill) << "cycle " << cycle;
            EXPECT_EQ(redone.pours, Fresh(filled)) << "cycle " << cycle;
        }
        const ApplyResult toLoad = session.Undo(0, "test: the board as loaded");
        EXPECT_EQ(toLoad.routingMismatches + toLoad.netsNotRestored, 0);
        EXPECT_EQ(session.ComputeFingerprint(), atLoad);
        std::ranges::sort(refillMs);
        std::cout << "[ refill ] " << GetParam() << ": " << refillMs.size() << " refills, median "
                  << refillMs[refillMs.size() / 2] << " ms, max " << refillMs.back() << " ms; " << changed
                  << " zone layers changed in all; the largest saved fills " << savedBytes
                  << " bytes; journal " << session.GetJournalConst().GetBytes() << " bytes in "
                  << session.GetHeadRevision() << " entries\n";
        left = LeftBy(session);
    }
    ExpectReplays(Board(GetParam()), left);
}

INSTANTIATE_TEST_SUITE_P(Boards, SessionRefillCycles,
                         ::testing::Values("One-Air-Max", "CM5_MINIMA_3", "tinytapeout-demo",
                                           "unused-layers"),
                         [](const ::testing::TestParamInfo<std::string>& board) {
                             std::string name;
                             std::ranges::copy_if(board.param, std::back_inserter(name),
                                                  [](const char c) { return std::isalnum(c) != 0; });
                             return name;
                         });

} // namespace
} // namespace perfboard::oracle
