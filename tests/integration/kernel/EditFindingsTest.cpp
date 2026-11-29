// M5-T9: findings after every edit. An Apply or Undo with scoped_drc carries its edit's check, and what it
// did to the findings kept since the last full DRC (kernel::FindingSet), judged by full DRCs made without
// renewing them (KeptFindingsJudge).
//
// 1. ecc83: C1 put on C2 gives a new courtyards_overlap that names both; the undo (checked) resolves it.
//    Every step judged (no drift, the sum, the lists).
// 2. cm5: its excluded courtyard overlap of J1 stays excluded and kept after an edit that touches it (the
//    other part locked), and is no new finding.
// 3. B447, the Apply half: 100 seeded edits on ecc83 with scoped_drc on and off give byte-identical journals
//    and the same next drawn KiCad ID.
// 4. The pours' age: an edit makes One-Air-Max's pours stale since its revision, a second keeps that one, an
//    undo back to revision 0 says fresh, and Apply, Undo, the check and every result say the same.
// 5. No full DRC yet, or an edit with no check since: the check runs, but nothing is new or resolved
//    (has_base false); a full DRC starts the kept findings again.
// 6. The paths that make the kept findings unknown (the review's): a check that fails after the commit (the
//    edit stays committed, the answer says why), a full DRC that stops early, a route, an undo over a route.
//
// License: GPL-3.0-or-later (links KiCad).

#include "KeptFindingsJudge.hpp"
#include "ScopedDrcJudge.hpp"
#include "ScopedDrcOracle.hpp"
#include "TestBoards.hpp"
#include "perfboard/core/Units.hpp"
#include "perfboard/kernel/FindingSet.hpp"
#include "perfboard/kernel/JsonCodec.hpp"
#include "perfboard/kernel/Op.hpp"
#include "perfboard/kernel/RouteRequest.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kernel/SessionTypes.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardLoader.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <gtest/gtest.h>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace perfboard::oracle {
namespace {

using kernel::Session;

// cm5's J1, the big connector whose courtyard the excluded overlaps share (as ScopedDrcTest).
constexpr std::string_view k_cm5J1Id = "11659109-eea0-488c-af3a-a134aa53be7b";
constexpr int k_idEdits = 100;

kernel::SessionOptions Options()
{
    return {.engineCommit = "test", .kicadCommit = "test", .shouldFingerprintEntries = false};
}

std::filesystem::path Board(const std::string_view stem)
{
    return test_boards::FindTestBoard(stem).path;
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

kernel::Transaction Checked(std::string intent, kernel::OpKind op)
{
    kernel::Transaction transaction;
    transaction.intent = std::move(intent);
    transaction.checks.scopedDrc = true;
    transaction.ops.push_back({.opId = "edit", .rationale = {}, .sources = {}, .kind = std::move(op)});
    return transaction;
}

// The edit's check; a test that reaches here without one fails.
const kernel::EditCheck& CheckIn(const kernel::ApplyResult& result)
{
    if (!result.check) {
        throw std::runtime_error("no check came with the edit");
    }
    return *result.check;
}

kernel::CheckPolicy ScopedDrc()
{
    kernel::CheckPolicy checks;
    checks.scopedDrc = true;
    return checks;
}

// The edit's check, judged against full DRCs before (`fullBefore`, updated) and after it.
void ExpectJudged(Session& session, const kernel::FindingSet& keptBefore, const kernel::ApplyResult& applied,
                  DrcResult& fullBefore)
{
    ASSERT_TRUE(applied.isCommitted);
    ASSERT_TRUE(applied.check.has_value());
    ASSERT_TRUE(CheckIn(applied).findings.hasBase);
    const DrcResult fullAfter = session.RunDrc(Session::FindingBase::k_Keep);
    const KeptJudgement judgement =
        JudgeKeptFindings(keptBefore, CheckIn(applied).findings, session.GetFindingsConst(), fullBefore,
                          fullAfter, session.GetPourIdsConst(), NotCheckedTypes(CheckIn(applied).scoped));
    for (const std::vector<std::string>* lines :
         {&judgement.drift, &judgement.netDrift, &judgement.sumProblems, &judgement.listProblems}) {
        for (const std::string& line : *lines) {
            ADD_FAILURE() << line;
        }
    }
    EXPECT_GT(judgement.keptCompared, 0);
    fullBefore = fullAfter;
}

bool NamesBoth(const Finding& finding, const std::string& first, const std::string& second)
{
    const auto names = [&finding](const std::string& refdes) {
        return std::ranges::any_of(finding.items,
                                   [&refdes](const auto& item) { return item.refdes == refdes; });
    };
    return names(first) && names(second);
}

TEST(EditFindingsTest, APartOnAnotherIsNewAndItsUndoResolvesIt)
{
    Session session(Board("ecc83-pp"), Options());
    DrcResult full = session.RunDrc(); // the base
    const kicad::FootprintInfo c1 = Part(session, "C1");
    kernel::PlaceAt place;
    place.item = {.kind = kernel::ItemRef::Kind::k_Uuid, .value = c1.id};
    place.position = Part(session, "C2").placement.anchor;
    place.rotation = c1.placement.angle;
    kernel::FindingSet kept = session.GetFindingsConst();
    const kernel::ApplyResult put = session.Apply(Checked("test: C1 on C2", place));
    ExpectJudged(session, kept, put, full);
    ASSERT_TRUE(put.check.has_value());
    const auto isOverlap = [](const Finding& finding) {
        return finding.type == "courtyards_overlap" && NamesBoth(finding, "C1", "C2");
    };
    EXPECT_EQ(std::ranges::count_if(CheckIn(put).findings.appeared, isOverlap), 1);
    EXPECT_EQ(CheckIn(put).findings.resolved.size(), 0U);

    kept = session.GetFindingsConst();
    const kernel::ApplyResult back = session.Undo(0, "test: back", ScopedDrc());
    ExpectJudged(session, kept, back, full);
    ASSERT_TRUE(back.check.has_value());
    EXPECT_EQ(std::ranges::count_if(CheckIn(back).findings.resolved, isOverlap), 1);
    EXPECT_EQ(std::ranges::count_if(CheckIn(back).findings.appeared, isOverlap), 0);
}

TEST(EditFindingsTest, Cm5ExcludedFindingStaysExcludedAndKept)
{
    Session session(Board("CM5_MINIMA_3"), Options());
    DrcResult full = session.RunDrc();
    const auto isJ1Excluded = [](const Finding& finding) {
        return finding.isExcluded && finding.type == "courtyards_overlap" &&
               std::ranges::any_of(finding.items, [](const auto& item) { return item.id == k_cm5J1Id; });
    };
    const auto excluded = std::ranges::find_if(full.violations, isJ1Excluded);
    ASSERT_NE(excluded, full.violations.end());
    const auto other =
        std::ranges::find_if(excluded->items, [](const auto& item) { return item.id != k_cm5J1Id; });
    ASSERT_NE(other, excluded->items.end());
    const std::vector<kicad::FootprintInfo> parts = session.ListFootprints();
    const auto part = std::ranges::find(parts, other->partId, &kicad::FootprintInfo::id);
    ASSERT_NE(part, parts.end());

    const kernel::FindingSet kept = session.GetFindingsConst();
    const kernel::ApplyResult locked =
        session.Apply(Checked("test: lock " + part->refdes,
                              kernel::Lock{.item = {.kind = kernel::ItemRef::Kind::k_Uuid, .value = part->id},
                                           .isLocked = !part->placement.isLocked}));
    ExpectJudged(session, kept, locked, full);
    ASSERT_TRUE(locked.check.has_value());
    // It was checked again (the part is in the edit) and came back as it was: excluded, not new.
    EXPECT_EQ(std::ranges::count_if(CheckIn(locked).scoped.drc.violations, isJ1Excluded), 1);
    for (const std::vector<Finding>* list :
         {&CheckIn(locked).findings.appeared, &CheckIn(locked).findings.changed,
          &CheckIn(locked).findings.resolved}) {
        EXPECT_EQ(std::ranges::count_if(*list, isJ1Excluded), 0);
    }
    const std::vector<Finding> now = session.GetFindingsConst().ListFindings();
    EXPECT_EQ(std::ranges::count_if(now, isJ1Excluded), 1);
}

// The journal (the fingerprint at its head) and the next drawn KiCad ID after k_idEdits seeded edits and
// undos, with or without scoped_drc on every Apply and Undo. No full DRC: it draws IDs itself (B447, B454).
struct AfterEdits
{
    std::string journal;
    std::string nextId;
};

AfterEdits RunEdits(const bool shouldCheck)
{
    Session session(Board("ecc83-pp"), Options());
    EditMaker maker(1);
    for (int i = 0; i < k_idEdits; ++i) {
        const kernel::ApplyResult applied = ApplyEdit(session, maker.Next(session), shouldCheck);
        EXPECT_EQ(applied.check.has_value(), shouldCheck);
    }
    AfterEdits after;
    after.nextId = kicad::DrawKicadItemId();
    after.journal = kernel::JournalLine(session.GetHeaderConst(), session.GetJournalConst(),
                                        session.ComputeFingerprint());
    return after;
}

TEST(EditFindingsTest, ChecksOnOrOffGiveTheSameJournalAndNextId)
{
    const AfterEdits off = RunEdits(false);
    const AfterEdits on = RunEdits(true);
    EXPECT_EQ(on.journal, off.journal);
    EXPECT_EQ(on.nextId, off.nextId);
    EXPECT_NE(off.journal.find("\"undo\""), std::string::npos) << "the edits had no undo";
}

// M5-T11's gate: a type the proof hasn't shown yet (kicad::NotShownYetTypes) is, for the kept findings, like
// every type an edit's check leaves out. One-Air-Max keeps 199 or more `drill_out_of_range` findings from its
// full DRC at load (vias below the board's smallest drill). A part moved onto the via of one, and the move
// undone, each step judged as every edit is. What this checks: the check lists the type not checked with
// k_NotShownYet and gives none of it; no `drill_out_of_range` is called new, changed or resolved; the kept
// findings of the type stay as many (fresh plus stale). The via's own finding names only the via, which no
// edit moves, so it isn't about the edit and stays kept as it was (FindingSet marks stale only findings
// about the edit).
TEST(EditFindingsTest, KeptFindingsOfATypeNotShownAreNeverResolved)
{
    Session session(Board("One-Air-Max"), Options());
    DrcResult full = session.RunDrc(); // the base
    const auto drills = [](const std::vector<Finding>& findings) {
        return std::ranges::count(findings, std::string("drill_out_of_range"), &Finding::type);
    };
    const std::int64_t atLoad = drills(full.violations);
    EXPECT_GE(atLoad, 199);
    EXPECT_EQ(drills(session.GetFindingsConst().ListFindings()), atLoad);
    const auto via = std::ranges::find_if(full.violations, [](const Finding& finding) {
        return finding.type == "drill_out_of_range" && finding.items.size() == 1 &&
               finding.items[0].refdes.empty();
    });
    ASSERT_NE(via, full.violations.end());
    const kicad::FootprintInfo part = MovableParts(session).front();
    kernel::PlaceAt place;
    place.item = {.kind = kernel::ItemRef::Kind::k_Uuid, .value = part.id};
    place.position = {.x = core::Nm{via->xNm}, .y = core::Nm{via->yNm}};
    place.rotation = part.placement.angle;
    const auto isDrill = [](const Finding& finding) { return finding.type == "drill_out_of_range"; };
    const auto expectNoDrill = [&](const kernel::ApplyResult& result) {
        const kernel::EditCheck& check = CheckIn(result);
        EXPECT_TRUE(std::ranges::any_of(check.scoped.typesNotChecked, [](const kicad::TypeNotChecked& type) {
            return type.type == "drill_out_of_range" && type.reason == kicad::NotCheckedReason::k_NotShownYet;
        }));
        EXPECT_EQ(std::ranges::count_if(check.scoped.drc.violations, isDrill), 0);
        for (const std::vector<Finding>* list :
             {&check.findings.appeared, &check.findings.changed, &check.findings.resolved}) {
            EXPECT_EQ(std::ranges::count_if(*list, isDrill), 0);
        }
        const kernel::FindingSet& kept = session.GetFindingsConst();
        EXPECT_EQ(drills(kept.ListFindings()) + drills(kept.ListStaleFindings()), atLoad);
    };
    kernel::FindingSet kept = session.GetFindingsConst();
    const kernel::ApplyResult put = session.Apply(Checked("test: a part onto a via", place));
    ExpectJudged(session, kept, put, full);
    expectNoDrill(put);
    kept = session.GetFindingsConst();
    const kernel::ApplyResult back = session.Undo(0, "test: back", ScopedDrc());
    ExpectJudged(session, kept, back, full);
    expectNoDrill(back);
}

TEST(EditFindingsTest, PoursAreStaleAfterAMoveAndFreshAfterAnUndoBack)
{
    Session session(Board("One-Air-Max"), Options());
    ASSERT_TRUE(session.GetPourAgeConst().hasPours);
    EXPECT_FALSE(session.GetPourAgeConst().IsStale());
    const kicad::FootprintInfo r = Part(session, "U5");
    const auto nudge = [&session, &r](const std::int64_t dxNm) {
        kernel::PlaceAt place;
        place.item = {.kind = kernel::ItemRef::Kind::k_Uuid, .value = r.id};
        place.position = {.x = r.placement.anchor.x + core::Nm(dxNm), .y = r.placement.anchor.y};
        place.rotation = r.placement.angle;
        return session.Apply(Checked("test: nudge U5", place));
    };
    const kernel::ApplyResult first = nudge(500'000);
    EXPECT_EQ(first.pours.staleSince, std::optional<std::uint64_t>(1));
    const kernel::ApplyResult second = nudge(1'000'000);
    EXPECT_EQ(second.pours.staleSince, std::optional<std::uint64_t>(1)); // since the first move
    EXPECT_EQ(session.GetPourAgeConst(), second.pours);
    const kernel::ApplyResult undoOne = session.Undo(1, "test: back to 1", ScopedDrc());
    EXPECT_TRUE(undoOne.pours.IsStale());
    const kernel::ApplyResult undoAll = session.Undo(0, "test: back to 0", ScopedDrc());
    EXPECT_FALSE(undoAll.pours.IsStale()); // B247: the fills are the load's again
    EXPECT_EQ(undoAll.pours.filledAtRevision, 0U);
    EXPECT_FALSE(session.GetPourAgeConst().IsStale());
}

TEST(EditFindingsTest, WithNoBaseNothingIsNewUntilAFullDrc)
{
    Session session(Board("ecc83-pp"), Options());
    EditMaker maker(2);
    const kernel::ApplyResult unbased = ApplyEdit(session, maker.Next(session), true);
    ASSERT_TRUE(unbased.check.has_value());
    EXPECT_FALSE(CheckIn(unbased).findings.hasBase);
    EXPECT_TRUE(CheckIn(unbased).findings.appeared.empty());

    DrcResult full = session.RunDrc();
    EXPECT_TRUE(session.GetFindingsConst().HasBase());
    static_cast<void>(ApplyEdit(session, maker.Next(session), false)); // an edit nobody checked
    EXPECT_FALSE(session.GetFindingsConst().HasBase());
    const kernel::ApplyResult after = ApplyEdit(session, maker.Next(session), true);
    ASSERT_TRUE(after.check.has_value());
    EXPECT_FALSE(CheckIn(after).findings.hasBase);
    full = session.RunDrc();
    const kernel::FindingSet kept = session.GetFindingsConst();
    const kernel::ApplyResult based = ApplyEdit(session, maker.Next(session), true);
    ExpectJudged(session, kept, based, full);
}

} // namespace
} // namespace perfboard::oracle

namespace perfboard::oracle {
namespace {

// The reviewer's paths that change the kept findings. A check that throws after the commit: the edit stays
// committed and journaled, nothing is known afterwards, and the answer says why.
TEST(EditFindingsTest, ACheckThatFailsLeavesTheEditCommittedAndNothingKnown)
{
    kernel::SessionOptions options = Options();
    bool shouldFail = false;
    options.testFault = [&shouldFail](const std::string_view step) {
        if (shouldFail && step == "edit_check") {
            throw std::runtime_error("a test's failure");
        }
    };
    Session session(Board("ecc83-pp"), options);
    static_cast<void>(session.RunDrc());
    ASSERT_TRUE(session.GetFindingsConst().HasBase());
    shouldFail = true;
    EditMaker maker(3);
    const kernel::ApplyResult applied = ApplyEdit(session, maker.Next(session), true);
    EXPECT_TRUE(applied.isCommitted);
    EXPECT_EQ(session.GetHeadRevision(), 1U);
    EXPECT_FALSE(applied.check.has_value());
    EXPECT_TRUE(applied.whyNotChecked.starts_with("the check failed: a test's failure"))
        << applied.whyNotChecked;
    EXPECT_FALSE(session.GetFindingsConst().HasBase());
    shouldFail = false;
    const kernel::ApplyResult next = ApplyEdit(session, maker.Next(session), true);
    ASSERT_TRUE(next.check.has_value());
    EXPECT_FALSE(CheckIn(next).findings.hasBase);
}

// A full DRC that stops early starts no base (FindingSet::Reset with a failure).
TEST(EditFindingsTest, AFailedFullDrcStartsNoBase)
{
    kernel::SessionOptions options = Options();
    options.testFault = [](const std::string_view step) {
        if (step == "full_drc") {
            throw std::runtime_error("stopped early");
        }
    };
    Session session(Board("ecc83-pp"), options);
    EXPECT_EQ(session.RunDrc().failure, "stopped early");
    EXPECT_FALSE(session.GetFindingsConst().HasBase());
}

// A route changes the copper, which a scoped check can't follow: the next checked edit has no base, and a
// checked undo back over the route is committed, not checked, and says why.
TEST(EditFindingsTest, ARouteLeavesNoBaseAndAnUndoOverItSaysWhyNotChecked)
{
    Session session(Board("ecc83-pp"), Options());
    static_cast<void>(session.RunDrc());
    kernel::RouteRequest route;
    route.intent = "test: route";
    route.clearExisting = true;
    route.timeBudgetMs = 600'000;
    ASSERT_TRUE(session.Route(route).apply.isCommitted);
    EXPECT_FALSE(session.GetFindingsConst().HasBase());
    EXPECT_FALSE(session.GetPourAgeConst().IsStale()); // a route refills every pour
    EditMaker maker(4);
    const kernel::ApplyResult edit = ApplyEdit(session, maker.Next(session), true);
    ASSERT_TRUE(edit.check.has_value());
    EXPECT_FALSE(CheckIn(edit).findings.hasBase);
    const kernel::ApplyResult undo = session.Undo(0, "test: back over the route", ScopedDrc());
    EXPECT_TRUE(undo.isCommitted);
    EXPECT_FALSE(undo.check.has_value());
    EXPECT_NE(undo.whyNotChecked.find("changed tracks"), std::string::npos) << undo.whyNotChecked;
}

} // namespace
} // namespace perfboard::oracle
