// The oracle itself (M5-T3): if it can't see a change, nothing judged by it means anything. Also the judge's
// checks of a scoped answer's own claims (M5-T7b, AnswerClaims).
//
// License: GPL-3.0-or-later (links KiCad).

#include "ScopedDrcOracle.hpp"

#include "HostileEdits.hpp"
#include "ScopedDrcJudge.hpp"
#include "TestBoards.hpp"
#include "perfboard/kernel/Op.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kernel/SessionTypes.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/ScopedDrc.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace perfboard::oracle {
namespace {

constexpr std::uint64_t k_seed = 7;
constexpr int k_edits = 60;

// A finding naming R1's item `first` and, unless empty, R2's item `second` (IDs in order, as KiCad's are).
Finding MakeFinding(const std::string& first, const std::string& second)
{
    Finding finding;
    finding.type = "clearance";
    finding.message = "too close";
    finding.items.push_back({.id = first, .refdes = "R1", .net = ""});
    if (!second.empty()) {
        finding.items.push_back({.id = second, .refdes = "R2", .net = ""});
    }
    finding.xNm = 100;
    finding.yNm = 200;
    finding.layer = 0;
    return finding;
}

void ClearRefdes(Finding& finding)
{
    for (kicad::BoardInspector::ViolationItem& item : finding.items) {
        item.refdes.clear();
    }
}

kernel::SessionOptions Options()
{
    return {.engineCommit = "test", .kicadCommit = "test", .shouldFingerprintEntries = false};
}

TEST(ScopedDrcOracleDiff, SameFindingsInAnyOrderAreNoChange)
{
    const Finding first = MakeFinding("a", "b");
    const Finding second = MakeFinding("c", "d");
    EXPECT_TRUE(DiffFindings({first, second}, {second, first}).empty());
}

TEST(ScopedDrcOracleDiff, SeesWhatAppearedAndWhatWentAway)
{
    const Finding kept = MakeFinding("a", "b");
    const Finding gone = MakeFinding("c", "d");
    const Finding fresh = MakeFinding("e", "f");

    const std::vector<FindingChange> changes = DiffFindings({kept, gone}, {kept, fresh});

    ASSERT_EQ(changes.size(), 2U);
    EXPECT_EQ(changes[0].how, ChangeKind::k_Appeared);
    EXPECT_EQ(changes[0].finding.items[0].id, "e");
    EXPECT_EQ(changes[1].how, ChangeKind::k_Resolved);
    EXPECT_EQ(changes[1].finding.items[0].id, "c");
}

TEST(ScopedDrcOracleDiff, TellsAPlaceChangeFromATextChange)
{
    const Finding before = MakeFinding("a", "b");
    Finding moved = before;
    moved.xNm += 1;
    Finding closer = before;
    closer.message = "closer";

    const std::vector<FindingChange> placeChange = DiffFindings({before}, {moved});
    ASSERT_EQ(placeChange.size(), 1U);
    EXPECT_EQ(placeChange[0].how, ChangeKind::k_Changed);
    EXPECT_TRUE(placeChange[0].isSameText);

    const std::vector<FindingChange> textChange = DiffFindings({before}, {closer});
    ASSERT_EQ(textChange.size(), 1U);
    EXPECT_EQ(textChange[0].how, ChangeKind::k_Changed);
    EXPECT_FALSE(textChange[0].isSameText);
}

// M5-T5: a solder mask bridge names three items; one that bridges other copper is another finding.
TEST(ScopedDrcOracleDiff, TheKeyTakesEveryItem)
{
    Finding bridge = MakeFinding("a", "b");
    bridge.items.push_back({.id = "c", .refdes = "", .net = "GND"});
    Finding otherCopper = bridge;
    otherCopper.items[2].id = "d";

    const std::vector<FindingChange> changes = DiffFindings({bridge}, {otherCopper});

    ASSERT_EQ(changes.size(), 2U);
    EXPECT_EQ(changes[0].how, ChangeKind::k_Appeared);
    EXPECT_EQ(changes[1].how, ChangeKind::k_Resolved);
}

TEST(ScopedDrcOracleDiff, CountsASecondFindingOfTheSamePair)
{
    const Finding once = MakeFinding("a", "b");
    Finding second = once;
    second.xNm += 5;

    const std::vector<FindingChange> changes = DiffFindings({once}, {once, second});

    ASSERT_EQ(changes.size(), 1U);
    EXPECT_EQ(changes[0].how, ChangeKind::k_Appeared);
}

TEST(ScopedDrcOracleDiff, InvolvesPartLooksAtBothItems)
{
    const Finding finding = MakeFinding("a", "b");
    EXPECT_TRUE(InvolvesPart(finding, "R1"));
    EXPECT_TRUE(InvolvesPart(finding, "R2"));
    EXPECT_FALSE(InvolvesPart(finding, "R3"));
}

TEST(ScopedDrcOracleEdits, TheSameSeedGivesTheSameEditsAndEveryKind)
{
    const test_boards::TestBoard board = test_boards::FindTestBoard("ecc83-pp");
    std::vector<std::string> firstRun;
    std::set<EditKind> kinds;
    {
        kernel::Session session(board.path, Options());
        EditMaker maker(k_seed);
        for (int i = 0; i < k_edits; ++i) {
            const Edit edit = maker.Next(session);
            (void)ApplyEdit(session, edit);
            firstRun.push_back(Describe(edit));
            kinds.insert(edit.kind);
        }
    }
    EXPECT_EQ(kinds.size(), 5U) << "some kind of edit never came up in " << k_edits << " edits";

    kernel::Session session(board.path, Options());
    EditMaker maker(k_seed);
    for (int i = 0; i < k_edits; ++i) {
        const Edit edit = maker.Next(session);
        (void)ApplyEdit(session, edit);
        EXPECT_EQ(Describe(edit), firstRun[static_cast<std::size_t>(i)]);
    }
}

// M5-T7b: five different parts in one transaction, one op each; the same seed gives the same edits, and a
// later Next may undo all five.
TEST(ScopedDrcOracleEdits, AFivePartEditMovesFiveDifferentPartsInOneApply)
{
    const test_boards::TestBoard board = test_boards::FindTestBoard("ecc83-pp");
    std::vector<std::string> firstRun;
    for (int run = 0; run < 2; ++run) {
        kernel::Session session(board.path, Options());
        EditMaker maker(k_seed);
        constexpr int k_fivePartEdits = 4;
        for (int i = 0; i < k_fivePartEdits; ++i) {
            const Edit edit = maker.NextFiveParts(session);
            EXPECT_EQ(edit.kind, EditKind::k_FiveParts);
            EXPECT_EQ(edit.parts.size(), 5U);
            EXPECT_EQ(RefdesOf(edit).size(), 5U) << Describe(edit);
            EXPECT_EQ(edit.transaction.ops.size(), 5U);
            const std::uint64_t before = session.GetHeadRevision();
            (void)ApplyEdit(session, edit);
            EXPECT_EQ(session.GetHeadRevision(), before + 1) << "five ops, one journal entry";
            if (run == 0) {
                firstRun.push_back(Describe(edit));
            } else {
                EXPECT_EQ(Describe(edit), firstRun[static_cast<std::size_t>(i)]);
            }
        }
    }
}

TEST(ScopedDrcOracleEdits, EditsShowInTheFullDrc)
{
    const test_boards::TestBoard board = test_boards::FindTestBoard("ecc83-pp");
    kernel::Session session(board.path, Options());
    const kicad::BoardInspector::DrcResult before = session.RunDrc();
    EditMaker maker(k_seed);

    constexpr int k_editsWithFullDrc = 15;
    std::int64_t changesNamingThePart = 0;
    std::vector<Finding> last = before.violations;
    for (int i = 0; i < k_editsWithFullDrc; ++i) {
        const Edit edit = maker.Next(session);
        (void)ApplyEdit(session, edit);
        const kicad::BoardInspector::DrcResult after = session.RunDrc();
        const std::vector<FindingChange> changes = DiffFindings(last, after.violations);
        changesNamingThePart += std::ranges::count_if(changes, [&edit](const FindingChange& change) {
            return InvolvesPart(change.finding, edit.parts.front().refdes);
        });
        last = after.violations;
    }
    EXPECT_GT(changesNamingThePart, 0) << "edits moved parts about, and the oracle saw nothing";
}

TEST(ScopedDrcOracleEdits, AnUndoBringsTheFindingsBack)
{
    const test_boards::TestBoard board = test_boards::FindTestBoard("ecc83-pp");
    kernel::Session session(board.path, Options());
    const kicad::BoardInspector::DrcResult before = session.RunDrc();
    const std::uint64_t start = session.GetHeadRevision();
    EditMaker maker(k_seed);

    (void)ApplyEdit(session, maker.Next(session)); // the first edit can't be an undo: there's nothing to undo
    ASSERT_TRUE(session.Undo(start, "test: back").isCommitted);

    EXPECT_TRUE(DiffFindings(before.violations, session.RunDrc().violations).empty());
}

// A known result: one resistor put exactly on top of another must show in the full DRC, naming both, and go
// away after.
TEST(ScopedDrcOracleEdits, APartPutOnAnotherShowsInTheFullDrcNamingBoth)
{
    const test_boards::TestBoard board = test_boards::FindTestBoard("ecc83-pp");
    kernel::Session session(board.path, Options());
    const std::vector<kicad::FootprintInfo> parts = session.ListFootprints();
    const auto find = [&parts](const std::string& refdes) {
        return *std::ranges::find_if(
            parts, [&refdes](const kicad::FootprintInfo& part) { return part.refdes == refdes; });
    };
    const kicad::FootprintInfo moved = find("R1");
    const kicad::FootprintInfo target = find("R2");
    const kicad::BoardInspector::DrcResult before = session.RunDrc();

    kernel::PlaceAt place;
    place.item = {.kind = kernel::ItemRef::Kind::k_Uuid, .value = moved.id};
    place.position = target.placement.anchor;
    place.rotation = target.placement.angle;
    kernel::Transaction transaction;
    transaction.intent = "test: on top";
    transaction.ops.push_back({.opId = "edit", .rationale = {}, .sources = {}, .kind = place});
    const std::uint64_t start = session.GetHeadRevision();
    ASSERT_TRUE(session.Apply(transaction).isCommitted);

    const std::vector<FindingChange> changes = DiffFindings(before.violations, session.RunDrc().violations);
    const auto namesBoth = [](const FindingChange& change) {
        return change.how == ChangeKind::k_Appeared && InvolvesPart(change.finding, "R1") &&
               InvolvesPart(change.finding, "R2");
    };
    const auto isType = [](const std::string& type) {
        return [type](const FindingChange& change) { return change.finding.type == type; };
    };
    EXPECT_GT(std::ranges::count_if(changes, namesBoth), 0);
    EXPECT_GT(std::ranges::count_if(changes, isType("courtyards_overlap")), 0);

    ASSERT_TRUE(session.Undo(start, "test: back").isCommitted);
    EXPECT_TRUE(DiffFindings(before.violations, session.RunDrc().violations).empty());
}

TEST(ScopedDrcOracleEdits, ReNettedByLastEditFindsWhatKicadReNetted)
{
    const test_boards::TestBoard board = test_boards::FindTestBoard("ecc83-pp");
    kernel::Session session(board.path, Options());
    EXPECT_TRUE(ReNettedByLastEdit(session).empty()) << "no edit yet";

    EditMaker maker(k_seed);
    constexpr int k_tries = 300;
    std::vector<kicad::NetChange> found;
    for (int i = 0; i < k_tries && found.empty(); ++i) {
        (void)ApplyEdit(session, maker.Next(session));
        found = ReNettedByLastEdit(session);
    }
    ASSERT_FALSE(found.empty()) << "no edit in " << k_tries << " made KiCad re-net anything";
    for (const kicad::NetChange& change : found) {
        EXPECT_FALSE(change.itemId.empty());
    }
}

TEST(ScopedDrcOracleEdits, OnlyMovesPartsWithAUniqueRefdes)
{
    const test_boards::TestBoard board = test_boards::FindTestBoard("tinytapeout-demo");
    kernel::Session session(board.path, Options());
    std::map<std::string, int> uses;
    for (const kicad::FootprintInfo& part : session.ListFootprints()) {
        ++uses[part.refdes];
    }
    ASSERT_GT(uses["REF**"], 1) << "this board was picked for its repeated refdes";

    EditMaker maker(k_seed);
    constexpr int k_moves = 60;
    for (int i = 0; i < k_moves; ++i) {
        const Edit edit = maker.Next(session);
        (void)ApplyEdit(session, edit);
        for (const EditedPart& part : edit.parts) {
            EXPECT_EQ(uses[part.refdes], 1) << part.refdes;
        }
    }
}

TEST(ScopedDrcOracleScope, AboutEditKeepsWhatTheEditTouched)
{
    const Finding namesPart = MakeFinding("a", "b"); // R1 and R2
    Finding reNetted = MakeFinding("c", "d");
    ClearRefdes(reNetted);
    Finding farAway = MakeFinding("e", "f");
    farAway.items[0].refdes = "U1";
    farAway.items[1].refdes = "U2";
    Finding danglingInScope = MakeFinding("g", "");
    danglingInScope.type = "track_dangling";
    ClearRefdes(danglingInScope);
    Finding danglingOutOfScope = danglingInScope;
    danglingOutOfScope.items[0].id = "h";
    Finding unconnected = namesPart;
    unconnected.type = "unconnected_items";
    Finding capped = namesPart;
    capped.type = "shorting_items";
    Finding inPlace = MakeFinding("k", ""); // M5-T8a: an unmoved item under a moved keepout
    inPlace.type = "items_not_allowed";
    ClearRefdes(inPlace);

    const EditScope scope{.parts = {"R1"}, .reNetted = {"d"}, .dangling = {"g"}, .place = {"k"}};
    const std::vector<Finding> kept = AboutEdit(
        {namesPart, reNetted, farAway, danglingInScope, danglingOutOfScope, unconnected, capped, inPlace},
        scope, {"shorting_items"});

    ASSERT_EQ(kept.size(), 4U);
    EXPECT_EQ(kept[0].items[0].id, "a");
    EXPECT_EQ(kept[1].items[0].id, "c");
    EXPECT_EQ(kept[2].items[0].id, "g");
    EXPECT_EQ(kept[3].items[0].id, "k");
}

TEST(ScopedDrcOracleScope, CountPerNetCountsOneTypeByMainItem)
{
    Finding first = MakeFinding("a", "b");
    first.type = "unconnected_items";
    Finding second = first;
    second.items[1].id = "c";
    Finding other = MakeFinding("x", "y");
    other.type = "unconnected_items";
    Finding noNet = MakeFinding("n", "y");
    noNet.type = "unconnected_items";
    const Finding otherType = MakeFinding("a", "b");

    const auto netOf = [](const std::string& itemId) -> std::string {
        if (itemId == "a") {
            return "GND";
        }
        return itemId == "x" ? "VCC" : "";
    };
    const std::map<std::string, std::int64_t> counts =
        CountPerNet({first, second, other, noNet, otherType}, "unconnected_items", netOf);

    const std::map<std::string, std::int64_t> expected{{"GND", 2}, {"VCC", 1}};
    EXPECT_EQ(counts, expected);
}

// M5-T7b: the judge leaves out what an answer lists as not checked, so the answer's own claims are checked
// apart (AnswerClaims). Hand-made answers: a right plain one and a right edge one pass; a plain edit that
// claims an edge move, an extra type left out, and a finding of a type listed as not checked are each
// flagged.
kicad::ScopedDrcResult PlainAnswer()
{
    kicad::ScopedDrcResult answer;
    answer.typesNotChecked = {
        {.type = "isolated_copper", .reason = kicad::NotCheckedReason::k_PendingRefill},
        {.type = "solder_mask_bridge", .reason = kicad::NotCheckedReason::k_FullDrcOnly}};
    answer.drc.violations.push_back(MakeFinding("a", "b")); // a clearance finding
    return answer;
}

kicad::ScopedDrcResult EdgeAnswer()
{
    kicad::ScopedDrcResult answer = PlainAnswer();
    answer.isBoardEdgeMoved = true;
    for (const std::string& type : OutlineTypes()) {
        answer.typesNotChecked.push_back({.type = type, .reason = kicad::NotCheckedReason::k_BoardEdgeMoved});
    }
    std::ranges::sort(answer.typesNotChecked, {}, &kicad::TypeNotChecked::type);
    return answer;
}

TEST(ScopedDrcJudgeClaims, RightAnswersPass)
{
    AnswerClaims claims;
    EXPECT_TRUE(claims.Check(PlainAnswer(), false).empty());
    EXPECT_TRUE(claims.Check(EdgeAnswer(), true).empty());
    EXPECT_TRUE(claims.Check(PlainAnswer(), false).empty());
}

TEST(ScopedDrcJudgeClaims, AnEdgeClaimedOnAPlainEditIsFlagged)
{
    AnswerClaims claims;
    ASSERT_TRUE(claims.Check(PlainAnswer(), false).empty());
    EXPECT_FALSE(claims.Check(EdgeAnswer(), false).empty());
    EXPECT_FALSE(claims.Check(PlainAnswer(), true).empty()) << "an edge edit that kept the outline types";
}

TEST(ScopedDrcJudgeClaims, AnExtraTypeLeftOutIsFlagged)
{
    AnswerClaims claims;
    ASSERT_TRUE(claims.Check(PlainAnswer(), false).empty());
    kicad::ScopedDrcResult extra = PlainAnswer();
    extra.typesNotChecked.push_back(
        {.type = "courtyards_overlap", .reason = kicad::NotCheckedReason::k_FullDrcOnly});
    EXPECT_FALSE(claims.Check(extra, false).empty());
    kicad::ScopedDrcResult oneOutlineType = PlainAnswer();
    oneOutlineType.typesNotChecked.push_back(
        {.type = "copper_edge_clearance", .reason = kicad::NotCheckedReason::k_BoardEdgeMoved});
    EXPECT_FALSE(claims.Check(oneOutlineType, false).empty()) << "an outline type on a plain edit";
}

// M5-T8a: on a board whose fromTo() rule leaves every type to the full DRC, a plain edit lists the outline
// types too, for that reason; an edge edit lists them for the edge. Both are right; a plain answer that drops
// one isn't.
TEST(ScopedDrcJudgeClaims, OutlineTypesLeftOutByTheBoardsRulesPass)
{
    kicad::ScopedDrcResult plain = PlainAnswer();
    for (const std::string& type : OutlineTypes()) {
        plain.typesNotChecked.push_back({.type = type, .reason = kicad::NotCheckedReason::k_FromToRule});
    }
    std::ranges::sort(plain.typesNotChecked, {}, &kicad::TypeNotChecked::type);
    AnswerClaims claims;
    EXPECT_TRUE(claims.Check(EdgeAnswer(), true).empty());
    EXPECT_TRUE(claims.Check(plain, false).empty());
    EXPECT_TRUE(claims.Check(EdgeAnswer(), true).empty());
    EXPECT_TRUE(claims.Check(plain, false).empty());
    EXPECT_FALSE(claims.Check(PlainAnswer(), false).empty()) << "the outline types no longer listed";

    // Left out as "full DRC only" on a plain edit, on every edit alike: still wrong (M5-T8a's review).
    kicad::ScopedDrcResult fullOnly = PlainAnswer();
    for (const std::string& type : OutlineTypes()) {
        fullOnly.typesNotChecked.push_back({.type = type, .reason = kicad::NotCheckedReason::k_FullDrcOnly});
    }
    std::ranges::sort(fullOnly.typesNotChecked, {}, &kicad::TypeNotChecked::type);
    AnswerClaims fresh;
    EXPECT_FALSE(fresh.Check(fullOnly, false).empty()) << "the first answer";
    EXPECT_FALSE(fresh.Check(fullOnly, false).empty()) << "the same list again";
}

TEST(ScopedDrcJudgeClaims, AFindingOfATypeNotCheckedIsFlagged)
{
    AnswerClaims claims;
    kicad::ScopedDrcResult answer = PlainAnswer();
    Finding bridge = MakeFinding("c", "d");
    bridge.type = "solder_mask_bridge";
    answer.drc.violations.push_back(bridge);
    EXPECT_FALSE(claims.Check(answer, false).empty());
}

TEST(ScopedDrcJudgeClaims, AnEdgeEditIsOneThatMovesAnEdgePart)
{
    Edit edit;
    edit.parts = {{.footprintId = "p1", .refdes = "R1"}, {.footprintId = "p2", .refdes = "J15"}};
    EXPECT_TRUE(IsEdgeEdit(edit, {"p2"}));
    EXPECT_FALSE(IsEdgeEdit(edit, {"p3"}));
}

// M5-T11's gate: the judge's own list of the types the proof hasn't shown (NotShownTypes). An answer that
// checks one is flagged; one that leaves out another type for that reason is flagged; a plain edit that lists
// `invalid_outline` (an outline type and one of the 29) as not shown passes.
TEST(ScopedDrcJudgeClaims, TheTypesNotShownAreJudgedByTheJudgesOwnList)
{
    kicad::ScopedDrcResult checksOne = PlainAnswer();
    checksOne.checkedTypes = {"clearance", "track_width"};
    EXPECT_FALSE(AnswerClaims().Check(checksOne, false).empty()) << "an answer that checks track_width";

    kicad::ScopedDrcResult leavesOutAnother = PlainAnswer();
    leavesOutAnother.typesNotChecked.push_back(
        {.type = "courtyards_overlap", .reason = kicad::NotCheckedReason::k_NotShownYet});
    std::ranges::sort(leavesOutAnother.typesNotChecked, {}, &kicad::TypeNotChecked::type);
    EXPECT_FALSE(AnswerClaims().Check(leavesOutAnother, false).empty()) << "courtyards_overlap was shown";

    kicad::ScopedDrcResult outline = PlainAnswer();
    outline.typesNotChecked.push_back(
        {.type = "invalid_outline", .reason = kicad::NotCheckedReason::k_NotShownYet});
    std::ranges::sort(outline.typesNotChecked, {}, &kicad::TypeNotChecked::type);
    AnswerClaims claims;
    EXPECT_TRUE(claims.Check(outline, false).empty());
    EXPECT_TRUE(claims.Check(outline, false).empty()) << "the same list again";
}

// M5-T11: the hostile edits. On cm5 (a board keepout, vias, no net-tie part) every kind but the net tie is
// made within two rounds of the kinds, each is accepted by the session and moves the part it names, the net
// tie is counted as passed over, and the same seed gives the same edits. Fails if a kind is never made (a
// board feature it can't find) or an edit is refused.
TEST(ScopedDrcOracleEdits, HostileEditsMakeEveryKindTheBoardCanHave)
{
    const test_boards::TestBoard board = test_boards::FindTestBoard("CM5_MINIMA_3");
    constexpr int k_hostile = 14; // two rounds of the seven kinds this board can have
    std::vector<std::string> firstRun;
    for (int run = 0; run < 2; ++run) {
        kernel::Session session(board.path, Options());
        EditMaker maker(k_seed);
        HostileMaker hostile(session, k_seed);
        for (int i = 0; i < k_hostile; ++i) {
            const std::optional<Edit> next = hostile.Next(session, maker);
            if (!next.has_value()) {
                ADD_FAILURE() << "no hostile edit could be made at " << i;
                break;
            }
            const Edit& edit = *next;
            EXPECT_EQ(edit.kind, EditKind::k_Hostile);
            const std::uint64_t before = session.GetHeadRevision();
            static_cast<void>(ApplyEdit(session, edit));
            EXPECT_EQ(session.GetHeadRevision(), before + 1) << Describe(edit);
            if (run == 0) {
                firstRun.push_back(Describe(edit));
            } else {
                EXPECT_EQ(Describe(edit), firstRun[static_cast<std::size_t>(i)]);
            }
        }
        for (const HostileKind kind : k_hostileKinds) {
            const std::string name(HostileKindName(kind));
            const bool isMade = hostile.GetMadeConst().contains(name);
            EXPECT_EQ(isMade, kind != HostileKind::k_NetTie) << name;
        }
        EXPECT_TRUE(hostile.GetSkippedConst().contains("net_tie"));
        const Edit undo = maker.UndoLast(); // a hostile edit is remembered, so it can be taken back
        EXPECT_EQ(undo.kind, EditKind::k_Undo);
        static_cast<void>(ApplyEdit(session, undo));
    }
}

} // namespace
} // namespace perfboard::oracle
