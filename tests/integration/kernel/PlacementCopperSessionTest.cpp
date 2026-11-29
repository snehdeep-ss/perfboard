// L1-P1: the copper check in Session::OptimizePlacement.
//
// - A placement whose winner is clean leaves the session exactly as the engine before L1-P1 left it: the same
//   next KiCad ID on the board thread, the same journal and the same fingerprint as with the check off (the
//   row's "done when"; the check off is the engine before L1-P1: the search and the commit are unchanged).
// - On tests/boards/placement-blind-copper, a job that moves R1 to R5 never commits a new copper finding with
//   them (a full DRC, by items, against the board as given): it commits a clean try or refuses with the
//   reason copper, nothing changed.
// - A cancel while the check runs leaves nothing changed and answers as a cancelled search does.
//
// License: GPL-3.0-or-later (links KiCad).

#include "TestBoards.hpp"
#include "perfboard/kernel/JsonCodec.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/solvers/SearchControl.hpp"

#include <atomic>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <gtest/gtest.h>
#include <iostream>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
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

std::filesystem::path BlindCopperBoard()
{
    return std::filesystem::path(PERFBOARD_REPO_ROOT) /
           "tests/boards/placement-blind-copper/placement-blind-copper.kicad_pcb";
}

// multichannel's stage-1 job (the count sheet's: tests/integration/requests/multichannel-finish.jsonl with
// D1c's 1 mm gap between parts): 19 parts, seed 1, 8 seeds. Stage 1 found no copper finding on its placement
// (docs/research/shorts-on-our-placement.md), so its winner is clean.
PlacementRequest MultichannelRequest(const bool isCopperChecked)
{
    PlacementRequest request;
    request.intent = "place the 19 parts the job moves";
    request.seed = 1;
    request.seeds = 8;
    for (const std::string refdes : {"R16", "R23", "C20", "R22", "C21", "R18", "C19", "R17", "C15", "R21",
                                     "R25", "C18", "C16", "R20", "C17", "IC3", "R15", "R24", "R19"}) {
        request.movable.push_back({ItemRef::Kind::k_Refdes, refdes});
    }
    request.gapNm = core::Nm(1'000'000);
    request.isCopperChecked = isCopperChecked;
    return request;
}

struct After
{
    std::string nextId;
    std::string journal;
    BoardFingerprint fingerprint;
    std::optional<PlacementReport> report;
};

After PlaceMultichannel(const bool isCopperChecked)
{
    Session session(FindTestBoard("multichannel_mixer-unrouted").path, Options());
    const OptimizeResult result = session.OptimizePlacement(MultichannelRequest(isCopperChecked));
    EXPECT_TRUE(result.apply.isCommitted) << result.apply.transactionError.value_or(ErrorInfo{}).message;
    After after;
    after.nextId = kicad::DrawKicadItemId(); // first: nothing below may draw before it
    after.fingerprint = session.ComputeFingerprint();
    after.journal = JournalLine(session.GetHeaderConst(), session.GetJournalConst(), after.fingerprint);
    after.report = result.report;
    return after;
}

TEST(PlacementCopperSessionTest, ACleanWinnerLeavesTheSessionAsTheEngineBeforeTheCheck)
{
    const After off = PlaceMultichannel(false);
    const After on = PlaceMultichannel(true);
    ASSERT_TRUE(on.report.has_value());
    ASSERT_TRUE(off.report.has_value());
    const PlacementReport onReport = on.report.value_or(PlacementReport{});
    EXPECT_EQ(onReport.copper.outcome, CopperCheckReport::Outcome::k_CleanFirst)
        << "findings on the winner: " << onReport.copper.findingsTotal;
    EXPECT_EQ(off.report.value_or(PlacementReport{}).copper.outcome, CopperCheckReport::Outcome::k_NotRun);
    EXPECT_EQ(on.nextId, off.nextId);
    EXPECT_EQ(on.journal, off.journal);
    EXPECT_EQ(on.fingerprint, off.fingerprint);
    std::cout << "multichannel: copper check " << onReport.copper.checkMs << " ms\n";
}

PlacementRequest BlindCopperRequest(const bool isCopperChecked)
{
    PlacementRequest request;
    request.intent = "place the five";
    request.seed = 1;
    request.seeds = 8;
    request.isCopperChecked = isCopperChecked;
    for (const std::string refdes : {"R1", "R2", "R3", "R4", "R5"}) {
        request.movable.push_back({ItemRef::Kind::k_Refdes, refdes});
    }
    return request;
}

// The copper findings (type and item IDs) of a full DRC that name one of R1 to R5.
std::set<std::pair<std::string, std::vector<std::string>>> CopperOfTheFive(Session& session)
{
    std::set<std::pair<std::string, std::vector<std::string>>> found;
    for (const kicad::BoardInspector::DrcViolation& finding : session.RunDrc().violations) {
        if (finding.isExcluded || (finding.type != "clearance" && finding.type != "shorting_items" &&
                                   finding.type != "hole_clearance")) {
            continue;
        }
        std::vector<std::string> ids;
        bool isOfTheFive = false;
        for (const kicad::BoardInspector::ViolationItem& item : finding.items) {
            ids.push_back(item.id);
            isOfTheFive = isOfTheFive || (item.refdes.size() == 2 && item.refdes[0] == 'R');
        }
        if (isOfTheFive) {
            found.insert({finding.type, ids});
        }
    }
    return found;
}

TEST(PlacementCopperSessionTest, TheFiveShapesAreNeverCommitted)
{
    JournalHeader header;
    Journal journal;
    std::optional<BoardFingerprint> placed;
    {
        Session session(BlindCopperBoard(), Options());
        const auto asGiven = CopperOfTheFive(session);
        // The board as given breaks the five shapes (PlacementBlindCopperTest), some of them pad by pad.
        ASSERT_GE(asGiven.size(), 5U);
        const BoardFingerprint before = session.ComputeFingerprint();
        const OptimizeResult result = session.OptimizePlacement(BlindCopperRequest(true));
        ASSERT_TRUE(result.report.has_value());
        const PlacementReport report = result.report.value_or(PlacementReport{});
        std::cout << "blind copper: outcome " << static_cast<int>(report.copper.outcome) << ", checked "
                  << report.copper.seedsChecked << " of " << report.copper.legalSeeds
                  << ", the winner's findings " << report.copper.findingsTotal << "\n";
        if (result.apply.isCommitted) {
            for (const auto& finding : CopperOfTheFive(session)) {
                EXPECT_TRUE(asGiven.contains(finding)) << "a new " << finding.first << " was committed";
            }
            EXPECT_TRUE(report.copper.outcome == CopperCheckReport::Outcome::k_CleanFirst ||
                        report.copper.outcome == CopperCheckReport::Outcome::k_CleanLater);
            header = session.GetHeaderConst();
            journal = session.GetJournalConst();
            placed = session.ComputeFingerprint();
        } else {
            ASSERT_TRUE(result.apply.transactionError.has_value());
            const ErrorInfo error = result.apply.transactionError.value_or(ErrorInfo{});
            EXPECT_EQ(error.code, error_code::k_placementNotLegal);
            EXPECT_EQ(report.notLegalReason, NotLegalReason::k_Copper);
            EXPECT_NE(error.message.find("not legal: copper"), std::string::npos);
            EXPECT_FALSE(error.involved.empty());
            EXPECT_EQ(session.ComputeFingerprint(), before);
            EXPECT_EQ(session.GetHeadRevision(), 0U);
        }
    }
    if (placed) {
        // The placement (a later seed today) replays in a fresh session to the same board: replay applies the
        // journal's poses, it never searches or checks.
        const ReplayResult replay = Session::Replay(BlindCopperBoard(), header, journal);
        EXPECT_FALSE(replay.error.has_value()) << replay.error.value_or(ErrorInfo{}).message;
        EXPECT_EQ(replay.fingerprint, placed);
    }
}

TEST(PlacementCopperSessionTest, ACancelDuringTheCheckChangesNothing)
{
    Session session(FindTestBoard("multichannel_mixer-unrouted").path, Options());
    const BoardFingerprint before = session.ComputeFingerprint();
    solvers::SearchControl control;
    std::atomic<bool> isDone{false};
    // Cancel 20 ms after every seed is done: the search has ended by then (it only picks its winner), and the
    // check (a save and a load of the board: about 60 ms each on multichannel) is running.
    std::thread canceller([&control, &isDone] {
        while (!isDone.load()) {
            const solvers::SearchProgress progress = control.GetProgress();
            if (progress.seeds > 0 && progress.seedsDone == progress.seeds) {
                std::this_thread::sleep_for(std::chrono::milliseconds(20));
                control.Cancel();
                return;
            }
            std::this_thread::yield();
        }
    });
    const OptimizeResult result = session.OptimizePlacement(MultichannelRequest(true), &control);
    isDone.store(true);
    canceller.join();
    EXPECT_FALSE(result.apply.isCommitted);
    ASSERT_TRUE(result.apply.transactionError.has_value());
    EXPECT_EQ(result.apply.transactionError.value_or(ErrorInfo{}).code, error_code::k_jobCancelled);
    // The cancel came after the search: it ran to its end (a search a cancel stops is not repeatable), so the
    // check is what the cancel stopped.
    ASSERT_TRUE(result.report.has_value());
    EXPECT_TRUE(result.report.value_or(PlacementReport{}).isRepeatable);
    EXPECT_TRUE(result.report.value_or(PlacementReport{}).isLegal);
    EXPECT_EQ(session.ComputeFingerprint(), before);
    EXPECT_EQ(session.GetHeadRevision(), 0U);
}

} // namespace
