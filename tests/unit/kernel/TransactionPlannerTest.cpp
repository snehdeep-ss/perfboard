// Tests for PlanTransaction (perfboard/kernel/TransactionPlanner.hpp): one test per rule, atomic and
// non-atomic transactions, and ops that see the ops before them. A hand-made board model (the planner reads
// the model since M4-T14; the footprint rows below are turned into one), no KiCad.

#include "perfboard/kernel/TransactionPlanner.hpp"

#include "perfboard/model/BoardBuilder.hpp"

#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using perfboard::core::Ddeg;
using perfboard::core::k_nmPerMm;
using perfboard::core::Nm;
using perfboard::kicad::FootprintInfo;
using perfboard::kicad::PointNm;
using namespace perfboard::kernel;
namespace code = perfboard::kernel::error_code;

FootprintInfo Footprint(const std::string& id, const std::string& refdes, const bool isLocked = false)
{
    FootprintInfo footprint;
    footprint.id = id;
    footprint.refdes = refdes;
    footprint.placement.anchor = PointNm{Nm(10 * k_nmPerMm), Nm(20 * k_nmPerMm)};
    footprint.placement.isLocked = isLocked;
    footprint.reach = Nm(2 * k_nmPerMm);
    return footprint;
}

// The footprint rows as our board model, as kicad::BuildModel would make it from such a board.
perfboard::model::Board ModelOf(const std::vector<FootprintInfo>& footprints)
{
    perfboard::model::BoardBuilder builder({});
    for (const FootprintInfo& f : footprints) {
        static_cast<void>(builder.AddPart({f.id,
                                           f.refdes,
                                           {{f.placement.anchor.x, f.placement.anchor.y},
                                            static_cast<double>(f.placement.angle.GetValue()) / 10.0,
                                            1.0,
                                            1.0},
                                           f.placement.isOnBottom,
                                           f.placement.isLocked,
                                           std::nullopt,
                                           f.isLockedByGroup,
                                           f.reach}));
    }
    return builder.Build();
}

// R1 (free), U1 (locked), and two parts that both say "J1" (added out of ID order: the planner must still
// list them in ID order).
perfboard::model::Board Board()
{
    return ModelOf({Footprint("id-r1", "R1"), Footprint("id-u1", "U1", true), Footprint("id-j1b", "J1"),
                    Footprint("id-j1a", "J1")});
}

ItemRef Refdes(const std::string& refdes)
{
    return {ItemRef::Kind::k_Refdes, refdes};
}

Op MakeOp(const std::string& id, OpKind kind)
{
    return {id, "because", {}, std::move(kind)};
}

PointNm Mm(const std::int64_t x, const std::int64_t y)
{
    return {Nm(x * k_nmPerMm), Nm(y * k_nmPerMm)};
}

Transaction With(std::vector<Op> ops, const bool isAtomic = true)
{
    Transaction transaction;
    transaction.ops = std::move(ops);
    transaction.isAtomic = isAtomic;
    return transaction;
}

// The op's error, or an empty one if it was accepted.
ErrorInfo ErrorOf(const OpResult& result)
{
    return result.error.value_or(ErrorInfo{});
}

// The error code of the only op, or "" if it was accepted.
std::string OpError(const Op& op)
{
    const Plan plan = PlanTransaction(With({op}), Board(), 0);
    EXPECT_FALSE(plan.transactionError.has_value());
    return ErrorOf(plan.results.at(0)).code;
}

std::string TransactionError(const Transaction& transaction, const std::uint64_t headRevision = 0)
{
    const Plan plan = PlanTransaction(transaction, Board(), headRevision);
    return plan.transactionError ? plan.transactionError->code : "";
}

// ── Valid ops become changes ──

TEST(TransactionPlannerTest, PlaceAtBecomesAnAbsoluteChange)
{
    const Plan plan = PlanTransaction(
        With({MakeOp("a", PlaceAt{Refdes("R1"), Mm(30, 40), Ddeg(900), Side::k_Bottom})}), Board(), 0);
    ASSERT_EQ(plan.changes.size(), 1U);
    const auto& change = plan.changes.front();
    EXPECT_EQ(change.footprintId, "id-r1");
    EXPECT_EQ(change.anchor, Mm(30, 40));
    EXPECT_EQ(change.angle, Ddeg(900));
    EXPECT_EQ(change.isOnBottom, true);
    EXPECT_FALSE(change.rotateBy.has_value());
    EXPECT_EQ(plan.results.front().status, OpResult::Status::k_Ok);
}

TEST(TransactionPlannerTest, PlaceAtWithoutASideKeepsTheSide)
{
    const Plan plan = PlanTransaction(
        With({MakeOp("a", PlaceAt{Refdes("R1"), Mm(30, 40), Ddeg(0), Side::k_Unspecified})}), Board(), 0);
    ASSERT_EQ(plan.changes.size(), 1U);
    EXPECT_FALSE(plan.changes.front().isOnBottom.has_value());
}

TEST(TransactionPlannerTest, RotateTurnsByTheAngle)
{
    const Plan plan = PlanTransaction(With({MakeOp("a", Rotate{Refdes("R1"), Ddeg(-450)})}), Board(), 0);
    ASSERT_EQ(plan.changes.size(), 1U);
    EXPECT_EQ(plan.changes.front().rotateBy, Ddeg(-450));
    EXPECT_FALSE(plan.changes.front().angle.has_value());
}

TEST(TransactionPlannerTest, UuidRefWorks)
{
    EXPECT_EQ(OpError(MakeOp("a", Lock{{ItemRef::Kind::k_Uuid, "id-j1b"}, true})), "");
}

// ── Ops see the ops before them ──

TEST(TransactionPlannerTest, UnlockThenMoveWorks)
{
    const Plan plan = PlanTransaction(With({MakeOp("unlock", Lock{Refdes("U1"), false}),
                                            MakeOp("move", PlaceAt{Refdes("U1"), Mm(5, 5), Ddeg(0)})}),
                                      Board(), 0);
    ASSERT_EQ(plan.changes.size(), 2U);
    EXPECT_EQ(plan.changes[0].isLocked, false);
    EXPECT_EQ(plan.changes[1].anchor, Mm(5, 5));
}

TEST(TransactionPlannerTest, UnlockingAPartOfALockedGroupIsRejected)
{
    FootprintInfo grouped = Footprint("id-g1", "G1", true);
    grouped.isLockedByGroup = true;
    const Plan plan =
        PlanTransaction(With({MakeOp("unlock", Lock{Refdes("G1"), false})}), ModelOf({grouped}), 0);
    EXPECT_EQ(ErrorOf(plan.results[0]).code, code::k_lockedByGroup);
    EXPECT_TRUE(plan.changes.empty());

    // Moving it says LOCKED, with a hint about the group (not "unlock it first", which can't work).
    const Plan move =
        PlanTransaction(With({MakeOp("move", Rotate{Refdes("G1"), Ddeg(900)})}), ModelOf({grouped}), 0);
    EXPECT_EQ(ErrorOf(move.results[0]).code, code::k_locked);
    EXPECT_NE(ErrorOf(move.results[0]).hint.find("group"), std::string::npos);

    // Locking it again is harmless (it is already locked).
    const Plan relock =
        PlanTransaction(With({MakeOp("lock", Lock{Refdes("G1"), true})}), ModelOf({grouped}), 0);
    EXPECT_EQ(relock.changes.size(), 1U);
}

TEST(TransactionPlannerTest, LockThenMoveIsRejected)
{
    const Plan plan = PlanTransaction(
        With({MakeOp("lock", Lock{Refdes("R1"), true}), MakeOp("move", Rotate{Refdes("R1"), Ddeg(900)})},
             false),
        Board(), 0);
    EXPECT_EQ(ErrorOf(plan.results[1]).code, code::k_locked);
}

TEST(TransactionPlannerTest, TwoFlipsGoBackToTheStartSide)
{
    const Plan plan =
        PlanTransaction(With({MakeOp("a", Flip{Refdes("R1")}), MakeOp("b", Flip{Refdes("R1")})}), Board(), 0);
    ASSERT_EQ(plan.changes.size(), 2U);
    EXPECT_EQ(plan.changes[0].isOnBottom, true);
    EXPECT_EQ(plan.changes[1].isOnBottom, false);
}

TEST(TransactionPlannerTest, ARejectedOpDoesNotChangeWhatLaterOpsSee)
{
    // "unlock" fails (wrong ref), so U1 is still locked for the next op.
    const Plan plan = PlanTransaction(
        With({MakeOp("unlock", Lock{Refdes("U9"), false}), MakeOp("move", Flip{Refdes("U1")})}, false),
        Board(), 0);
    EXPECT_EQ(ErrorOf(plan.results[0]).code, code::k_unknownRef);
    EXPECT_EQ(ErrorOf(plan.results[1]).code, code::k_locked);
}

TEST(TransactionPlannerTest, ReachIsCheckedWhereThePartWillBe)
{
    // Moving far is fine if it stays in range; the part's own reach (2 mm) counts.
    EXPECT_EQ(OpError(MakeOp("a", PlaceAt{Refdes("R1"), Mm(1'998, -1'998), Ddeg(0)})), "");
    EXPECT_EQ(OpError(MakeOp("a", PlaceAt{Refdes("R1"), Mm(1'999, 0), Ddeg(0)})), code::k_outOfRange);
}

// ── Atomic and non-atomic ──

TEST(TransactionPlannerTest, AtomicIsAllOrNothing)
{
    const Plan plan =
        PlanTransaction(With({MakeOp("good", Flip{Refdes("R1")}), MakeOp("bad", Flip{Refdes("U1")}),
                              MakeOp("good2", Flip{Refdes("R1")})}),
                        Board(), 0);
    EXPECT_TRUE(plan.changes.empty());
    EXPECT_FALSE(plan.HasChanges());
    EXPECT_EQ(plan.results[0].status, OpResult::Status::k_Skipped);
    EXPECT_EQ(plan.results[1].status, OpResult::Status::k_Rejected);
    EXPECT_EQ(plan.results[2].status, OpResult::Status::k_Skipped);
}

TEST(TransactionPlannerTest, AtomicReportsEveryProblem)
{
    const Plan plan =
        PlanTransaction(With({MakeOp("a", Flip{Refdes("U1")}), MakeOp("b", Flip{Refdes("U9")})}), Board(), 0);
    EXPECT_EQ(ErrorOf(plan.results[0]).code, code::k_locked);
    EXPECT_EQ(ErrorOf(plan.results[1]).code, code::k_unknownRef);
}

TEST(TransactionPlannerTest, NonAtomicAppliesTheValidOps)
{
    const Plan plan =
        PlanTransaction(With({MakeOp("good", Flip{Refdes("R1")}), MakeOp("bad", Flip{Refdes("U1")}),
                              MakeOp("good2", Lock{Refdes("R1"), true})},
                             false),
                        Board(), 0);
    ASSERT_EQ(plan.changes.size(), 2U);
    EXPECT_EQ(plan.results[0].status, OpResult::Status::k_Ok);
    EXPECT_EQ(plan.results[1].status, OpResult::Status::k_Rejected);
    EXPECT_EQ(plan.results[2].status, OpResult::Status::k_Ok);
}

// ── One test per op rule ──

TEST(TransactionPlannerRuleTest, UnknownRef)
{
    EXPECT_EQ(OpError(MakeOp("a", Flip{Refdes("NOPE")})), code::k_unknownRef);
    EXPECT_EQ(OpError(MakeOp("a", Flip{{ItemRef::Kind::k_Uuid, "no-such-id"}})), code::k_unknownRef);
}

TEST(TransactionPlannerRuleTest, AmbiguousRefdesListsTheCandidates)
{
    const Plan plan = PlanTransaction(With({MakeOp("a", Flip{Refdes("J1")})}), Board(), 0);
    const ErrorInfo error = ErrorOf(plan.results.front());
    EXPECT_EQ(error.code, code::k_ambiguousRef);
    const std::vector<ItemRef> expected{{ItemRef::Kind::k_Uuid, "id-j1a"}, {ItemRef::Kind::k_Uuid, "id-j1b"}};
    EXPECT_EQ(error.involved, expected);
    EXPECT_FALSE(error.hint.empty());
}

// D1-T17d (the harness's item 16): a part's unique name, as the views give it, names one part of a shared
// refdes.
TEST(TransactionPlannerRuleTest, AUniqueNameNamesOnePartOfASharedRefdes)
{
    const perfboard::model::Board board = Board();
    for (const std::string id : {"id-j1a", "id-j1b"}) {
        const std::optional<perfboard::model::PartIndex> part = board.FindPart(id);
        if (!part) {
            FAIL() << "no part " << id;
        }
        const std::string& name = board.GetDesignConst().partNames[part->value];
        ASSERT_NE(name, "J1"); // shared, so the name carries the id's digits
        const Plan plan = PlanTransaction(With({MakeOp("a", Flip{Refdes(name)})}), board, 0);
        ASSERT_EQ(plan.changes.size(), 1U) << name;
        EXPECT_EQ(plan.changes.front().footprintId, id);
    }
    EXPECT_EQ(OpError(MakeOp("a", Flip{Refdes("J1@nothing")})), code::k_unknownRef);
}

TEST(TransactionPlannerRuleTest, RefKindNotAllowed)
{
    for (const auto kind : {ItemRef::Kind::k_Net, ItemRef::Kind::k_Group, ItemRef::Kind::k_Region}) {
        EXPECT_EQ(OpError(MakeOp("a", Flip{{kind, "GND"}})), code::k_refKindNotAllowed);
    }
}

TEST(TransactionPlannerRuleTest, Locked)
{
    EXPECT_EQ(OpError(MakeOp("a", PlaceAt{Refdes("U1"), Mm(1, 1), Ddeg(0)})), code::k_locked);
    EXPECT_EQ(OpError(MakeOp("a", Rotate{Refdes("U1"), Ddeg(900)})), code::k_locked);
    EXPECT_EQ(OpError(MakeOp("a", Flip{Refdes("U1")})), code::k_locked);
    EXPECT_EQ(OpError(MakeOp("a", Lock{Refdes("U1"), true})), ""); // locking a locked part is fine
}

TEST(TransactionPlannerRuleTest, OutOfRange)
{
    EXPECT_EQ(OpError(MakeOp("a", PlaceAt{Refdes("R1"), Mm(0, -2'000), Ddeg(0)})), code::k_outOfRange);
    EXPECT_EQ(OpError(MakeOp("a", PlaceAt{Refdes("R1"), {Nm(INT64_MIN), Nm(0)}, Ddeg(0)})),
              code::k_outOfRange);
}

TEST(TransactionPlannerRuleTest, APartAlreadyOutOfRangeCanOnlyBePlacedBack)
{
    // KiCad files allow parts up to ±2,147 mm; BoardEditor checks the reach of every change, so the
    // planner must reject every op on such a part except a PlaceAt that brings it back.
    FootprintInfo far = Footprint("id-far", "FAR");
    far.placement.anchor = PointNm{Nm(2'100 * k_nmPerMm), Nm(0)};
    const perfboard::model::Board table = ModelOf({far});
    const auto codeOf = [&table](OpKind kind) {
        return ErrorOf(PlanTransaction(With({MakeOp("a", std::move(kind))}), table, 0).results.at(0)).code;
    };
    EXPECT_EQ(codeOf(Rotate{Refdes("FAR"), Ddeg(900)}), code::k_outOfRange);
    EXPECT_EQ(codeOf(Flip{Refdes("FAR")}), code::k_outOfRange);
    EXPECT_EQ(codeOf(Lock{Refdes("FAR"), true}), code::k_outOfRange);
    EXPECT_EQ(codeOf(PlaceAt{Refdes("FAR"), Mm(0, 0), Ddeg(0)}), "");
}

TEST(TransactionPlannerRuleTest, RotationOutOfRange)
{
    EXPECT_EQ(OpError(MakeOp("a", Rotate{Refdes("R1"), Ddeg(3'600)})), "");
    EXPECT_EQ(OpError(MakeOp("a", Rotate{Refdes("R1"), Ddeg(3'601)})), code::k_rotationOutOfRange);
    EXPECT_EQ(OpError(MakeOp("a", PlaceAt{Refdes("R1"), Mm(1, 1), Ddeg(-3'601)})),
              code::k_rotationOutOfRange);
}

TEST(TransactionPlannerRuleTest, UnsupportedOp)
{
    EXPECT_EQ(OpError(MakeOp("a", UnsupportedOp{"place_relative"})), code::k_unsupportedOp);
}

TEST(TransactionPlannerRuleTest, EmptyOpId)
{
    EXPECT_EQ(OpError(MakeOp("", Flip{Refdes("R1")})), code::k_emptyOpId);
}

TEST(TransactionPlannerRuleTest, DuplicateOpId)
{
    const Plan plan = PlanTransaction(
        With({MakeOp("a", Flip{Refdes("R1")}), MakeOp("a", Flip{Refdes("R1")})}, false), Board(), 0);
    EXPECT_EQ(plan.results[0].status, OpResult::Status::k_Ok);
    EXPECT_EQ(ErrorOf(plan.results[1]).code, code::k_duplicateOpId);
}

TEST(TransactionPlannerRuleTest, NamesTooLong)
{
    EXPECT_EQ(OpError(MakeOp("a", Flip{Refdes(std::string(k_maxNameBytes + 1, 'R'))})), code::k_textTooLong);
    Transaction transaction = With({MakeOp("a", Flip{Refdes("R1")})});
    transaction.branchId = std::string(k_maxNameBytes + 1, 'b');
    EXPECT_EQ(TransactionError(transaction), code::k_textTooLong);
}

TEST(TransactionPlannerRuleTest, LongCallerTextIsShortenedInResults)
{
    // A huge op_id must not come back in full (results and the journal stay small).
    const std::string hugeId(100'000, 'x');
    const Plan plan = PlanTransaction(With({MakeOp(hugeId, Flip{Refdes("R1")})}), Board(), 0);
    EXPECT_EQ(ErrorOf(plan.results.at(0)).code, code::k_textTooLong);
    EXPECT_LE(plan.results.at(0).opId.size(), k_maxOpIdBytes + 3); // + "..."
    // Never cut inside a UTF-8 character: "µ" is 2 bytes; 127 'x' + "µ" puts the cut in its middle.
    const Plan utf8 = PlanTransaction(
        With({MakeOp(std::string(127, 'x') + "\xC2\xB5" + "tail", Flip{Refdes("R1")})}), Board(), 0);
    EXPECT_EQ(utf8.results.at(0).opId, std::string(127, 'x') + "...");
}

TEST(TransactionPlannerRuleTest, OpTextTooLong)
{
    Op op = MakeOp(std::string(k_maxOpIdBytes + 1, 'x'), Flip{Refdes("R1")});
    EXPECT_EQ(OpError(op), code::k_textTooLong);
    op.opId = "a";
    op.rationale = std::string(k_maxTextBytes + 1, 'x');
    EXPECT_EQ(OpError(op), code::k_textTooLong);
    op.rationale = "ok";
    op.sources.resize(k_maxSources + 1);
    EXPECT_EQ(OpError(op), code::k_textTooLong);
    op.sources = {Source{"datasheet", "TPS54331", std::string(k_maxSourceFieldBytes + 1, 'x'), ""}};
    EXPECT_EQ(OpError(op), code::k_textTooLong);
    op.sources = {Source{"datasheet", "TPS54331", "p.12", "keep the loop small"}};
    EXPECT_EQ(OpError(op), "");
}

// ── One test per transaction rule (every op is then skipped) ──

TEST(TransactionPlannerRuleTest, UnknownBranch)
{
    Transaction transaction = With({MakeOp("a", Flip{Refdes("R1")})});
    transaction.branchId = "experiment";
    EXPECT_EQ(TransactionError(transaction), code::k_unknownBranch);
    transaction.branchId = "main";
    EXPECT_EQ(TransactionError(transaction), "");
}

TEST(TransactionPlannerRuleTest, StaleRevision)
{
    Transaction transaction = With({MakeOp("a", Flip{Refdes("R1")})});
    transaction.expectRevision = 3;
    EXPECT_EQ(TransactionError(transaction, 4), code::k_staleRevision);
    EXPECT_EQ(TransactionError(transaction, 3), "");
    transaction.expectRevision.reset(); // not checked
    EXPECT_EQ(TransactionError(transaction, 4), "");
}

TEST(TransactionPlannerRuleTest, NoOps)
{
    EXPECT_EQ(TransactionError(With({})), code::k_noOps);
}

// M5-T10: a refill alone needs no op; it is its own journal entry, so never a dry run.
TEST(TransactionPlannerRuleTest, ARefillMayHaveNoOpsButIsNoDryRun)
{
    Transaction alone = With({});
    alone.checks.refillZones = true;
    EXPECT_EQ(TransactionError(alone), "");
    const Plan plan = PlanTransaction(alone, Board(), 0);
    EXPECT_FALSE(plan.HasChanges());
    EXPECT_TRUE(plan.results.empty());
    Transaction withOps = With({MakeOp("a", Flip{Refdes("R1")})});
    withOps.checks.refillZones = true;
    EXPECT_EQ(TransactionError(withOps), "");
    for (Transaction* transaction : {&alone, &withOps}) {
        transaction->isDryRun = true;
        EXPECT_EQ(TransactionError(*transaction), code::k_unsupportedCheck);
    }
}

TEST(TransactionPlannerRuleTest, TooManyOps)
{
    std::vector<Op> ops;
    for (std::size_t i = 0; i <= k_maxOps; ++i) {
        ops.push_back(MakeOp(std::to_string(i), Flip{Refdes("R1")}));
    }
    EXPECT_EQ(TransactionError(With(std::move(ops))), code::k_tooManyOps);
}

TEST(TransactionPlannerRuleTest, UnsupportedCheck)
{
    Transaction transaction = With({MakeOp("a", Flip{Refdes("R1")})});
    transaction.checks.renderThumbnail = true;
    EXPECT_EQ(TransactionError(transaction), code::k_unsupportedCheck);
}

// M5-T9: the scoped DRC checks a committed edit; a dry run is taken back, so it can't be checked.
TEST(TransactionPlannerRuleTest, ScopedDrcIsTakenButNotOnADryRun)
{
    Transaction transaction = With({MakeOp("a", Flip{Refdes("R1")})});
    transaction.checks.scopedDrc = true;
    EXPECT_EQ(TransactionError(transaction), "");
    transaction.isDryRun = true;
    EXPECT_EQ(TransactionError(transaction), code::k_unsupportedCheck);
}

TEST(TransactionPlannerRuleTest, IntentTooLong)
{
    Transaction transaction = With({MakeOp("a", Flip{Refdes("R1")})});
    transaction.intent = std::string(k_maxTextBytes + 1, 'x');
    EXPECT_EQ(TransactionError(transaction), code::k_textTooLong);
}

TEST(TransactionPlannerRuleTest, ATransactionErrorSkipsEveryOp)
{
    Transaction transaction = With({MakeOp("a", Flip{Refdes("R1")}), MakeOp("b", Flip{Refdes("R1")})});
    transaction.branchId = "nope";
    const Plan plan = PlanTransaction(transaction, Board(), 0);
    EXPECT_TRUE(plan.changes.empty());
    ASSERT_EQ(plan.results.size(), 2U);
    for (const OpResult& result : plan.results) {
        EXPECT_EQ(result.status, OpResult::Status::k_Skipped);
        EXPECT_FALSE(result.error.has_value());
    }
}

} // namespace
