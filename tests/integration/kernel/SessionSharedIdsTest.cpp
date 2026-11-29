// L1-F3 (B612): on a board loaded with parts, tracks or vias whose ID is not their own, the Session refuses
// every call that would change the board (SHARED_ITEM_IDS), before anything changes; reading the board still
// works. A board where two parts share an ID doesn't load (our model keeps parts by ID).
// tests/boards/shared-ids (its README): on shared-ids R1 and the track on N1 have the all-zero ID and the two
// vias share one; on shared-parts R1 and R2 share an ID.
//
// Why the Session refuses and not only the MCP adapter: the harness and `perfboard-engine run` drive the
// Session too, and BoardEditor, the model, the undo snapshots, the routing record and the findings all find
// items by their ID, so an edit on such a board could land on, or be undone onto, another item.
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/ErrorCode.hpp"
#include "perfboard/core/Units.hpp"
#include "perfboard/kernel/Op.hpp"
#include "perfboard/kernel/PlacementRequest.hpp"
#include "perfboard/kernel/RouteRequest.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kernel/SessionTypes.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/kicad/BoardFingerprint.hpp"
#include "perfboard/kicad/OpenFacts.hpp"
#include "perfboard/kicad/SpecctraRouter.hpp"
#include "perfboard/kicad/TrackData.hpp"

#include <cstdint>
#include <filesystem>
#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <vector>

namespace {

using namespace perfboard;
using namespace perfboard::kernel;

SessionOptions Options()
{
    return {.engineCommit = "test", .kicadCommit = "test", .shouldFingerprintEntries = false};
}

// Not a corpus board: every corpus test that changes a board would be refused on it, on purpose.
std::filesystem::path SharedIdsBoard(const std::string& stem = "shared-ids")
{
    return std::filesystem::path(PERFBOARD_REPO_ROOT) / "tests/boards/shared-ids" / (stem + ".kicad_pcb");
}

std::string CodeOf(const ApplyResult& result)
{
    return result.transactionError.value_or(ErrorInfo{}).code;
}

// R1 turned a quarter, as one transaction (by refdes: its ID is the all-zero one, which KiCad reads as "no
// item", so the model could not follow the commit).
Transaction TurnR1(const bool isDryRun)
{
    Transaction transaction;
    transaction.intent = "test: turn R1";
    transaction.isDryRun = isDryRun;
    transaction.ops.push_back({.opId = "turn",
                               .rationale = {},
                               .sources = {},
                               .kind = Rotate{{ItemRef::Kind::k_Refdes, "R1"}, core::Ddeg(900)}});
    return transaction;
}

Transaction RefillAlone()
{
    Transaction transaction;
    transaction.intent = "test: refill";
    transaction.checks.refillZones = true;
    return transaction;
}

// The refusal every changing call gives: nothing changed, the items named, KiCad's repair in the hint.
void ExpectRefused(const ApplyResult& result, Session& session, const std::uint64_t fingerprintAtLoad)
{
    EXPECT_EQ(CodeOf(result), error_code::k_sharedItemIds);
    EXPECT_FALSE(result.isCommitted);
    EXPECT_EQ(result.newRevision, 0U);
    const ErrorInfo error = result.transactionError.value_or(ErrorInfo{});
    EXPECT_NE(
        error.message.find("part R1 (all-zero ID), track on N1 (all-zero ID), via on +5V (shared ID), via on "
                           "GND (shared ID)"),
        std::string::npos)
        << error.message;
    EXPECT_EQ(error.hint, kicad::k_sharedIdsFix);
    EXPECT_EQ(error.message.rfind("nothing changed: ", 0), 0U) << error.message;
    EXPECT_EQ(session.GetHeadRevision(), 0U);
    EXPECT_EQ(session.ComputeFingerprint().hash, fingerprintAtLoad);
}

TEST(SessionSharedIdsTest, EveryCallThatWouldChangeTheBoardIsRefusedFirst)
{
    Session session(SharedIdsBoard(), Options());
    const std::uint64_t atLoad = session.ComputeFingerprint().hash;
    {
        SCOPED_TRACE("an edit");
        ExpectRefused(session.Apply(TurnR1(false)), session, atLoad);
    }
    {
        SCOPED_TRACE("a dry run: it is taken back by ID");
        ExpectRefused(session.Apply(TurnR1(true)), session, atLoad);
    }
    {
        SCOPED_TRACE("a refill");
        ExpectRefused(session.Apply(RefillAlone()), session, atLoad);
    }
    {
        SCOPED_TRACE("a placement job, and its dry run");
        PlacementRequest request;
        request.intent = "test: place";
        ExpectRefused(session.OptimizePlacement(request).apply, session, atLoad);
        request.isDryRun = true;
        ExpectRefused(session.OptimizePlacement(request).apply, session, atLoad);
    }
    {
        SCOPED_TRACE("a Loom route");
        RouteRequest request;
        request.intent = "test: route";
        request.clearExisting = true;
        ExpectRefused(session.Route(request).apply, session, atLoad);
    }
    {
        SCOPED_TRACE("the two route imports a replay makes");
        kicad::RouterRun run;
        run.router = k_loomName;
        ExpectRefused(
            session.ImportTracksRoute(run, std::vector<kicad::TrackData>{}, "test", std::nullopt).apply,
            session, atLoad);
        ExpectRefused(session.ImportRoute(run, "", "test", std::nullopt).apply, session, atLoad);
    }
    EXPECT_EQ(session.GetJournalConst().GetHeadRevision(), 0U);
}

// What only reads still works: the views, a full DRC, the footprints; and undo has nothing to undo.
TEST(SessionSharedIdsTest, ReadingTheBoardStillWorks)
{
    Session session(SharedIdsBoard(), Options());
    const std::uint64_t atLoad = session.ComputeFingerprint().hash;
    EXPECT_EQ(session.ViewFootprints().size(), 2U);
    EXPECT_EQ(session.ListFootprints().size(), 2U);
    EXPECT_EQ(session.RunDrc().failure, "");
    EXPECT_EQ(CodeOf(session.Undo(0, "test: undo")), error_code::k_nothingToUndo);
    EXPECT_EQ(session.ComputeFingerprint().hash, atLoad);
}

// Two parts with one ID can't be modelled (our model keeps parts by ID) and no ID is changed: the load is
// refused, naming both (EngineService answers SHARED_ITEM_IDS).
TEST(SessionSharedIdsTest, ABoardWhereTwoPartsShareAnIdDoesNotLoad)
{
    try {
        const Session session(SharedIdsBoard("shared-parts"), Options());
        ADD_FAILURE() << "the board loaded";
    } catch (const kicad::SharedPartIdsError& error) { // its own type: the API answers it as shared IDs
        EXPECT_EQ(error.GetCode(), core::ErrorCode::k_Conflict);
        const std::string what = error.what();
        EXPECT_NE(what.find("not opened: two or more parts share one ID ("), std::string::npos) << what;
        EXPECT_NE(what.find("part R1 (shared ID)"), std::string::npos) << what;
        EXPECT_NE(what.find("part R2 (shared ID)"), std::string::npos) << what;
    }
}

} // namespace
