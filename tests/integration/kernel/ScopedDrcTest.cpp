// M5-T7a (B5): the scoped DRC in the engine (Session::RunScopedDrc, kicad::ScopedDrc), judged by a full DRC.
//
// 1. Seeded one-op edits (the oracle's EditMaker, seed 1): the scoped findings equal the full DRC's findings
//    about the edit (the oracle's AboutEdit), every field, severity and exclusion included, less the types
//    the scoped answer lists as not checked and the findings that name a pour; the scoped findings outside
//    the edit are in the full DRC too; unconnected items per touched net (the every-net check and the
//    answer's own claims are judged in perfboard-scoped-drc-check, ScopedDrcTally).
// 2. A scoped check before any full DRC equals the same check after one (B285).
// 3. cm5: an excluded finding in the scoped view comes back excluded, with its comment (B443).
// 4. No KiCad ID is drawn on the board thread by 20 scoped checks (B447), while a full DRC draws some.
// 5. A check changes neither the fingerprint nor the footprints nor the ratsnest (inside case 1).
// 6. Two sessions on the same board and edits give byte-equal answers.
// Also: the same edits with scoped checks on and off give the same journal and the same full DRC after them;
// two parts in one edit, one moved twice; and silk across the board edge before any full DRC (the board
// outline; since M5-T8a on custom-rules' slot, B457). M5-T7b: a part that carries a board edge leaves the
// outline types not checked (tinytapeout's J15). M5-T8a's rule cases: ScopedDrcRulesTest.cpp.
//
// About 600 lines, over STRUCTURE.md's ~400: one file per behaviour under test (the scoped DRC against the
// full DRC), its cases sharing the judging helpers above them.
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/ScopedDrc.hpp"

#include "ScopedDrcJudge.hpp"
#include "ScopedDrcOracle.hpp"
#include "TestBoards.hpp"
#include "perfboard/core/Units.hpp"
#include "perfboard/kernel/JsonCodec.hpp"
#include "perfboard/kernel/Op.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kernel/SessionTypes.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/BoardLoader.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <format>
#include <gtest/gtest.h>
#include <iostream>
#include <iterator>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <variant>
#include <vector>

namespace perfboard::oracle {
namespace {

using kernel::ScopedDrcAnswer;
using kernel::Session;

constexpr std::uint64_t k_seed = 1;
constexpr int k_edits = 10;
constexpr int k_idEdits = 20;
constexpr std::size_t k_shownDifferences = 8;
// cm5's J1, the big connector whose courtyard the excluded overlaps share ("Intentional Overlap").
constexpr std::string_view k_cm5J1Id = "11659109-eea0-488c-af3a-a134aa53be7b";

kernel::SessionOptions Options()
{
    return {.engineCommit = "test", .kicadCommit = "test", .shouldFingerprintEntries = false};
}

std::filesystem::path Board(const std::string_view stem)
{
    return test_boards::FindTestBoard(stem).path;
}

std::vector<std::string> Lines(const std::vector<Finding>& findings)
{
    std::vector<std::string> lines;
    std::ranges::transform(findings, std::back_inserter(lines), FindingLine);
    std::ranges::sort(lines);
    return lines;
}

// How one scoped check compares with the full DRC after the same edit (ScopedDrcJudge), as lines to show.
struct Judged
{
    std::int64_t compared = 0; // the full DRC's findings about the edit
    std::vector<std::string> differences;
};

// `session` is the one the full DRC ran in; the scoped answer may come from another session with the same
// edits.
Judged Judge(const Session& session, const std::set<std::string>& parts, const kicad::ScopedDrcResult& scoped,
             const DrcResult& full)
{
    const Judgement judgement = JudgeScoped(session, ScopeOf(session, parts, scoped), scoped, full);
    Judged judged;
    for (const auto& [type, count] : judgement.comparedByType) {
        judged.compared += count;
    }
    for (const LineDifference& difference : judgement.differences) {
        judged.differences.push_back((difference.isInFullOnly ? "full DRC only: " : "scoped only: ") +
                                     difference.line);
    }
    for (const std::string& line : judgement.outsideNotInFull) {
        judged.differences.push_back("scoped only, outside the edit: " + line);
    }
    if (!judgement.isUnconnectedEqual) {
        judged.differences.emplace_back("unconnected items per touched net differ");
    }
    return judged;
}

// What a check must leave as it was (case 5).
struct Untouched
{
    kicad::BoardFingerprint fingerprint;
    std::vector<kicad::FootprintInfo> footprints;
    std::vector<kicad::UnroutedConnection> unrouted;

    bool operator==(const Untouched&) const = default;
};

Untouched Look(Session& session)
{
    return {session.ComputeFingerprint(), session.ListFootprints(), session.ViewUnrouted()};
}

// Case 1 and 5 on one board.
void ExpectSameAsFullDrc(const std::string_view stem)
{
    Session session(Board(stem), Options());
    EditMaker maker(k_seed);
    std::int64_t compared = 0;
    std::vector<std::string> differences;
    for (int i = 0; i < k_edits; ++i) {
        const Edit edit = maker.Next(session);
        static_cast<void>(ApplyEdit(session, edit));
        const Untouched before = Look(session);
        const ScopedDrcAnswer answer = session.RunScopedDrc();
        ASSERT_FALSE(answer.error.has_value()) << answer.error.value_or(kernel::ErrorInfo{}).message;
        ASSERT_TRUE(answer.check.drc.failure.empty()) << answer.check.drc.failure;
        EXPECT_TRUE(Look(session) == before) << "a scoped check changed the board, edit " << i;
        const DrcResult full = session.RunDrc();
        ASSERT_TRUE(full.failure.empty()) << full.failure;

        const Judged judged = Judge(session, RefdesOf(edit), answer.check, full);
        compared += judged.compared;
        for (const std::string& difference : judged.differences) {
            differences.push_back(std::format("edit {} ({}): {}", i, Describe(edit), difference));
        }
    }
    EXPECT_GT(compared, 0) << "nothing compared: the test would pass on any answer";
    EXPECT_EQ(differences.size(), 0U) << "the first ones follow";
    for (std::size_t i = 0; i < std::min(differences.size(), k_shownDifferences); ++i) {
        ADD_FAILURE() << differences[i];
    }
    std::cout << std::format("[ scoped DRC ] {}: {} edits, {} findings about them compared, {} differences\n",
                             stem, k_edits, compared, differences.size());
}

TEST(ScopedDrcTest, Ecc83EqualsTheFullDrcAboutEachEdit)
{
    ExpectSameAsFullDrc("ecc83-pp");
}

TEST(ScopedDrcTest, MultichannelEqualsTheFullDrcAboutEachEdit)
{
    ExpectSameAsFullDrc("multichannel_mixer-unrouted");
}

// The answer as text, every field but the times (case 2 and 6).
std::string Text(const ScopedDrcAnswer& answer)
{
    const kicad::ScopedDrcResult& check = answer.check;
    std::string text = std::format("revision {} errors {} warnings {} pours left out {}\n", answer.revision,
                                   check.drc.errors, check.drc.warnings, check.pourFindingsLeftOut);
    for (const Finding& finding : check.drc.violations) { // already in IsDrcOrderBefore's order
        text += FindingLine(finding) + "\n";
    }
    for (const auto& [type, count] : check.drc.countByType) {
        text += std::format("count {} {}\n", type, count);
    }
    for (const auto& [type, count] : check.drc.excludedByType) {
        text += std::format("excluded {} {}\n", type, count);
    }
    for (const std::string& type : check.checkedTypes) {
        text += "checked " + type + "\n";
    }
    for (const kicad::TypeNotChecked& type : check.typesNotChecked) {
        text += std::format("not checked {} {}\n", type.type, static_cast<int>(type.reason));
    }
    for (const std::string& id : check.danglingScope) {
        text += "dangling " + id + "\n";
    }
    for (const std::string& net : check.touchedNets) {
        text += "net " + net + "\n";
    }
    return text;
}

// B285: KiCad's RunTests sets up what its providers read; a scoped check before any full DRC must do the
// same.
TEST(ScopedDrcTest, BeforeAnyFullDrcEqualsAfterOne)
{
    Session session(Board("ecc83-pp"), Options());
    EditMaker maker(k_seed);
    std::string before;
    for (int i = 0; i < 3; ++i) {
        static_cast<void>(ApplyEdit(session, maker.Next(session)));
        before = Text(session.RunScopedDrc());
    }
    ASSERT_TRUE(session.RunDrc().failure.empty());
    EXPECT_EQ(Text(session.RunScopedDrc()), before);
    EXPECT_FALSE(before.empty());
}

// M5-T11 (the deliberate break `08-net-tie-cache-not-built`): KiCad builds a part's net-tie cache only in a
// full DRC's cache step and in the zone filler, never at load (footprint.cpp, BuildNetTieCache's callers), so
// a scoped check before any full DRC must build it itself, else a net tie's own copper reads as a short
// between its two nets. tinytapeout's NT1 (KiCad's NetTie_2): nudged, checked before any full DRC, then
// judged by the full DRC after the same edit: no difference. The proof's judged runs start with a full DRC,
// so only this case sees the line.
TEST(ScopedDrcTest, ANetTieMovedBeforeAnyFullDrcIsNoShort)
{
    Session session(Board("tinytapeout-demo"), Options());
    const std::vector<kicad::FootprintInfo> parts = session.ListFootprints();
    const auto tie = std::ranges::find(parts, std::string("NT1"), &kicad::FootprintInfo::refdes);
    ASSERT_NE(tie, parts.end());
    kernel::PlaceAt nudge;
    nudge.item = {.kind = kernel::ItemRef::Kind::k_Uuid, .value = tie->id};
    nudge.position = {.x = tie->placement.anchor.x + core::Nm{core::k_nmPerMm / 10},
                      .y = tie->placement.anchor.y};
    nudge.rotation = tie->placement.angle;
    kernel::Transaction transaction;
    transaction.intent = "test: nudge NT1";
    transaction.ops.push_back({.opId = "nudge", .rationale = {}, .sources = {}, .kind = nudge});
    ASSERT_TRUE(session.Apply(transaction).isCommitted);
    const ScopedDrcAnswer answer = session.RunScopedDrc();
    ASSERT_FALSE(answer.error.has_value()) << answer.error.value_or(kernel::ErrorInfo{}).message;
    const Judged judged = Judge(session, {"NT1"}, answer.check, session.RunDrc());
    EXPECT_TRUE(judged.differences.empty()) << judged.differences.front();
}

// B443: cm5's project excludes a courtyard overlap of J1 with another part. Locking that part changes nothing
// on the board, so the overlap is in the scoped view, unmoved: it comes back excluded, with the same comment
// as from the full DRC, and is counted under excludedByType, never as an error or a warning.
TEST(ScopedDrcTest, Cm5ExcludedFindingComesBackExcluded)
{
    Session session(Board("CM5_MINIMA_3"), Options());
    const DrcResult full = session.RunDrc();
    const auto excluded = std::ranges::find_if(full.violations, [](const Finding& finding) {
        return finding.isExcluded && finding.type == "courtyards_overlap" &&
               std::ranges::any_of(finding.items, [](const auto& item) { return item.id == k_cm5J1Id; });
    });
    ASSERT_NE(excluded, full.violations.end());
    const auto other =
        std::ranges::find_if(excluded->items, [](const auto& item) { return item.id != k_cm5J1Id; });
    ASSERT_NE(other, excluded->items.end());
    const std::vector<kicad::FootprintInfo> parts = session.ListFootprints();
    const auto part = std::ranges::find(parts, other->id, &kicad::FootprintInfo::id);
    ASSERT_NE(part, parts.end());
    ASSERT_FALSE(part->isLockedByGroup);

    kernel::Transaction transaction;
    transaction.intent = "test: lock " + part->refdes;
    transaction.ops.push_back(
        {.opId = "lock",
         .rationale = {},
         .sources = {},
         .kind = kernel::Lock{.item = {.kind = kernel::ItemRef::Kind::k_Uuid, .value = part->id},
                              .isLocked = !part->placement.isLocked}});
    ASSERT_TRUE(session.Apply(transaction).isCommitted);
    const ScopedDrcAnswer answer = session.RunScopedDrc();
    ASSERT_FALSE(answer.error.has_value()) << answer.error.value_or(kernel::ErrorInfo{}).message;
    const std::vector<Finding>& scoped = answer.check.drc.violations;
    const auto found = std::ranges::find_if(scoped, [&excluded](const Finding& finding) {
        return finding.type == excluded->type && finding.items == excluded->items;
    });
    ASSERT_NE(found, scoped.end()) << "the excluded overlap should be in the scoped view";
    EXPECT_TRUE(found->isExcluded);
    EXPECT_EQ(found->exclusionComment, excluded->exclusionComment);
    EXPECT_FALSE(found->exclusionComment.empty());
    EXPECT_EQ(FindingLine(*found), FindingLine(*excluded));
    const std::int64_t excludedHere = std::ranges::count_if(scoped, [](const Finding& finding) {
        return finding.isExcluded && finding.type == "courtyards_overlap";
    });
    const std::int64_t countedHere = std::ranges::count_if(scoped, [](const Finding& finding) {
        return !finding.isExcluded && finding.type == "courtyards_overlap";
    });
    const auto countOf = [](const std::map<std::string, std::int64_t>& byType) {
        const auto it = byType.find("courtyards_overlap");
        return it == byType.end() ? std::int64_t{0} : it->second;
    };
    EXPECT_EQ(countOf(answer.check.drc.excludedByType), excludedHere);
    EXPECT_EQ(countOf(answer.check.drc.countByType), countedHere);
    std::int64_t notExcluded = 0;
    for (const Finding& finding : scoped) {
        notExcluded += finding.isExcluded ? 0 : 1;
    }
    EXPECT_EQ(answer.check.drc.errors + answer.check.drc.warnings, notExcluded);

    // The same finding from the full DRC after the lock: still excluded, as the scoped one.
    const Judged judged = Judge(session, {part->refdes}, answer.check, session.RunDrc());
    EXPECT_GT(judged.compared, 0);
    EXPECT_TRUE(judged.differences.empty()) << judged.differences.front();
}

enum class Check : std::uint8_t { k_None, k_Scoped, k_Full };

// What k_idEdits seeded edits on ecc83 leave, with a check after each: the next KiCad ID this thread draws
// (the form of LibraryChecksTest.ADrcMovesTheIdGeneratorOfItsThread), the journal (with the fingerprint at
// its head), and a full DRC at the end, as text.
struct AfterEdits
{
    std::string nextId;
    std::string journal;
    std::string fullDrc;
};

AfterEdits RunEdits(const Check check)
{
    Session session(Board("ecc83-pp"), Options());
    EditMaker maker(k_seed);
    for (int i = 0; i < k_idEdits; ++i) {
        static_cast<void>(ApplyEdit(session, maker.Next(session)));
        if (check == Check::k_Scoped) {
            const ScopedDrcAnswer answer = session.RunScopedDrc();
            EXPECT_FALSE(answer.error.has_value());
        } else if (check == Check::k_Full) {
            EXPECT_TRUE(session.RunDrc().failure.empty());
        }
    }
    AfterEdits after;
    after.nextId = kicad::DrawKicadItemId(); // first: the full DRC below draws IDs
    after.journal = kernel::JournalLine(session.GetHeaderConst(), session.GetJournalConst(),
                                        session.ComputeFingerprint());
    const DrcResult full = session.RunDrc();
    after.fullDrc = std::format("errors {} warnings {}\n", full.errors, full.warnings);
    for (const std::string& line : Lines(full.violations)) {
        after.fullDrc += line + "\n";
    }
    return after;
}

// B447: the scoped check runs no library comparison and makes its finding shapes with nil IDs, so it draws no
// KiCad ID on the board thread.
TEST(ScopedDrcTest, DrawsNoKicadIdOnTheBoardThread)
{
    const std::string plain = RunEdits(Check::k_None).nextId;
    EXPECT_EQ(RunEdits(Check::k_Scoped).nextId, plain);
    EXPECT_NE(RunEdits(Check::k_Full).nextId, plain)
        << "the test can't see a drawn ID (ecc83's DRC draws some)";
}

// The plan's determinism row: the same edits with scoped checks on and off give a byte-identical journal (the
// fingerprint at its head included), and a full DRC after them gives the same answer.
TEST(ScopedDrcTest, ChecksOnOrOffGiveTheSameJournalAndFullDrc)
{
    const AfterEdits off = RunEdits(Check::k_None);
    const AfterEdits on = RunEdits(Check::k_Scoped);
    EXPECT_EQ(on.journal, off.journal);
    EXPECT_EQ(on.fullDrc, off.fullDrc);
    EXPECT_FALSE(off.fullDrc.empty());
}

std::vector<std::string> AnswersOfASession()
{
    Session session(Board("ecc83-pp"), Options());
    EditMaker maker(k_seed);
    std::vector<std::string> answers;
    for (int i = 0; i < k_edits; ++i) {
        static_cast<void>(ApplyEdit(session, maker.Next(session)));
        answers.push_back(Text(session.RunScopedDrc()));
    }
    return answers;
}

TEST(ScopedDrcTest, TwoSessionsGiveTheSameAnswers)
{
    const std::vector<std::string> first = AnswersOfASession();
    EXPECT_EQ(AnswersOfASession(), first);
}

kernel::Op PlaceOp(const std::string& opId, const kicad::FootprintInfo& part, const kicad::PointNm at)
{
    kernel::PlaceAt place;
    place.item = {.kind = kernel::ItemRef::Kind::k_Uuid, .value = part.id};
    place.position = at;
    place.rotation = part.placement.angle;
    return {.opId = opId, .rationale = {}, .sources = {}, .kind = place};
}

// Many parts in one edit: two parts moved in one transaction, one of them twice (its box before is the one
// before its first op), checked against the full DRC.
TEST(ScopedDrcTest, TwoPartsInOneEditAndOnePartMovedTwice)
{
    Session session(Board("ecc83-pp"), Options());
    const std::vector<kicad::FootprintInfo> parts = session.ListFootprints();
    std::vector<kicad::FootprintInfo> movable;
    std::ranges::copy_if(parts, std::back_inserter(movable), [&parts](const kicad::FootprintInfo& part) {
        return !part.placement.isLocked && !part.refdes.empty() &&
               std::ranges::count(parts, part.refdes, &kicad::FootprintInfo::refdes) == 1;
    });
    ASSERT_GE(movable.size(), 3U);
    const kicad::FootprintInfo& first = movable[0];
    const kicad::FootprintInfo& second = movable[1];
    const kicad::FootprintInfo& target = movable[2]; // `first` ends on this part: something to find
    const core::Nm step(core::k_nmPerMm);
    kernel::Transaction transaction;
    transaction.intent = "test: two parts, one twice";
    transaction.ops.push_back(
        PlaceOp("a", first, {first.placement.anchor.x + step, first.placement.anchor.y}));
    transaction.ops.push_back(
        PlaceOp("b", second, {second.placement.anchor.x, second.placement.anchor.y + step}));
    transaction.ops.push_back(PlaceOp("c", first, target.placement.anchor));
    ASSERT_TRUE(session.Apply(transaction).isCommitted);
    const ScopedDrcAnswer answer = session.RunScopedDrc();
    ASSERT_FALSE(answer.error.has_value()) << answer.error.value_or(kernel::ErrorInfo{}).message;
    const Judged judged = Judge(session, {first.refdes, second.refdes}, answer.check, session.RunDrc());
    EXPECT_GT(judged.compared, 0);
    EXPECT_TRUE(judged.differences.empty())
        << judged.differences.size() << " differences, the first: " << judged.differences.front();
}

// B285's third point: KiCad builds the board outline only in a full DRC's cache step (or a commit that
// changes Edge.Cuts), never in a load; silk that crosses the board edge without touching it (the edge passes
// between a text's strokes) is found only through that outline (drc_test_provider_edge_clearance.cpp,
// resolveSilkDisposition: one stroke's centre off the board, another's on it). M5-T8a (B457): custom-rules'
// S1 carries only the silk text "I    I", and is swept across the board's 1 mm slot (x 40 to 41, y 8 to 14)
// in steps much finer than a stroke, so at some places one stroke sits inside the slot and the other on the
// board, none touching the edge. One session with scoped checks only, never a full DRC; another with one full
// DRC at load (which builds the outline) and then the same edits and checks. Every answer must be equal. (On
// ecc83, M5-T7a's board for this, every silk item that crossed the edge also touched it, so the test passed
// without the outline too.)
constexpr std::int64_t k_slotLeftNm = 40 * core::k_nmPerMm; // custom-rules.kicad_pcb, its README
constexpr std::int64_t k_slotRightNm = 41 * core::k_nmPerMm;
constexpr std::int64_t k_slotMiddleYNm = 11 * core::k_nmPerMm;

std::vector<kernel::Transaction> SlotSweep(const Session& session)
{
    const std::vector<kicad::FootprintInfo> parts = session.ListFootprints();
    const auto s1 = std::ranges::find(parts, std::string("S1"), &kicad::FootprintInfo::refdes);
    if (s1 == parts.end()) {
        throw std::runtime_error("custom-rules has no S1");
    }
    constexpr std::int64_t k_stepNm = 25'000; // much finer than a silk stroke (0.15 mm)
    constexpr std::int64_t k_marginNm = 300'000;
    const std::int64_t fromNm = k_slotLeftNm - s1->extentMax.x.GetValue() - k_marginNm;
    const std::int64_t toNm = k_slotRightNm - s1->extentMin.x.GetValue() + k_marginNm;
    std::vector<kernel::Transaction> edits;
    for (std::int64_t xNm = fromNm; xNm <= toNm; xNm += k_stepNm) {
        kernel::Transaction transaction;
        transaction.intent = "test: across the slot";
        transaction.ops.push_back(PlaceOp("slot", *s1, {core::Nm(xNm), core::Nm(k_slotMiddleYNm)}));
        edits.push_back(std::move(transaction));
    }
    return edits;
}

// The scoped answers after each slot-sweep edit, with or without one full DRC at load.
std::vector<std::string> SweepAnswers(const bool hasFullDrcFirst, std::int64_t& silkAcross)
{
    Session session(Board("custom-rules"), Options());
    if (hasFullDrcFirst) {
        EXPECT_TRUE(session.RunDrc().failure.empty());
    }
    std::vector<std::string> answers;
    for (const kernel::Transaction& edit : SlotSweep(session)) {
        EXPECT_TRUE(session.Apply(edit).isCommitted);
        const ScopedDrcAnswer answer = session.RunScopedDrc();
        EXPECT_FALSE(answer.error.has_value());
        silkAcross += std::ranges::count_if(answer.check.drc.violations, [](const Finding& finding) {
            return finding.type == "silk_edge_clearance" && InvolvesPart(finding, "S1");
        });
        answers.push_back(Text(answer));
    }
    return answers;
}

TEST(ScopedDrcTest, SilkAcrossTheBoardEdgeBeforeAnyFullDrc)
{
    std::int64_t silkBefore = 0;
    std::int64_t silkAfter = 0;
    const std::vector<std::string> before = SweepAnswers(false, silkBefore);
    const std::vector<std::string> after = SweepAnswers(true, silkAfter);
    ASSERT_EQ(before.size(), after.size());
    std::int64_t differences = 0;
    for (std::size_t i = 0; i < before.size(); ++i) {
        if (before[i] != after[i]) {
            ++differences;
            if (differences <= 3) {
                ADD_FAILURE() << "place " << i << " differs; before any full DRC:\n"
                              << before[i] << "after one:\n"
                              << after[i];
            }
        }
    }
    EXPECT_GT(silkAfter, 0) << "no silk of S1 met the slot: the sweep tests nothing";
    EXPECT_EQ(differences, 0);
    std::cout << std::format(
        "[ scoped DRC ] slot sweep of S1: {} places, silk findings at the edge {} before any "
        "full DRC and {} after one, {} places differ\n",
        before.size(), silkBefore, silkAfter, differences);
}

// M5-T7b: a part that carries a board edge. tinytapeout's J15 (a USB connector) has Edge.Cuts shapes, so
// moving it changes the board outline for every item, near or far: the six-board run found 28
// copper_edge_clearance findings of other copper and a far copper_outside_board that a scoped check of that
// edit missed. So the outline types are "not checked" for such an edit, with the reason, and the answer has
// none of them; every other type still equals the full DRC, and no change elsewhere is a miss. A part with no
// edge (R11) on the same board leaves the outline types checked. The undo of the J15 move moves the edge
// back: the same rule.
constexpr std::array<std::string_view, 6> k_outlineTypes = {"copper_edge_clearance", "copper_outside_board",
                                                            "silk_edge_clearance",   "invalid_outline",
                                                            "silk_overlap",          "silk_over_copper"};

// One edit's scoped answer against the full DRC before and after it.
struct EditJudged
{
    DrcResult after;
    ChangeSorting sorting;
};

// `isComparing`: the edit must leave findings of checked types to compare (else the case shows nothing).
EditJudged ExpectEqualAndNoMiss(Session& session, const std::string& refdes, const DrcResult& before,
                                const bool isComparing = true)
{
    const ScopedDrcAnswer answer = session.RunScopedDrc();
    EXPECT_FALSE(answer.error.has_value());
    EditJudged judgedEdit{.after = session.RunDrc(), .sorting = {}};
    const Judged judged = Judge(session, {refdes}, answer.check, judgedEdit.after);
    if (isComparing) {
        EXPECT_GT(judged.compared, 0) << refdes << ": nothing about the edit was compared";
    }
    EXPECT_TRUE(judged.differences.empty())
        << judged.differences.size() << " differences, the first: " << judged.differences.front();
    judgedEdit.sorting = SortChanges(before, judgedEdit.after, ScopeOf(session, {refdes}, answer.check),
                                     answer.check, session.GetPourIdsConst());
    EXPECT_TRUE(judgedEdit.sorting.misses.empty()) << FindingLine(judgedEdit.sorting.misses.front().finding);
    EXPECT_TRUE(judgedEdit.sorting.netsMissed.empty());
    return judgedEdit;
}

bool IsListedNotChecked(const kicad::ScopedDrcResult& check, const std::string_view type,
                        const kicad::NotCheckedReason reason)
{
    return std::ranges::any_of(check.typesNotChecked, [type, reason](const kicad::TypeNotChecked& listed) {
        return listed.type == type && listed.reason == reason;
    });
}

void ExpectOutlineTypesNotChecked(Session& session)
{
    const ScopedDrcAnswer answer = session.RunScopedDrc();
    ASSERT_FALSE(answer.error.has_value());
    EXPECT_TRUE(answer.check.isBoardEdgeMoved);
    for (const std::string_view type : k_outlineTypes) {
        EXPECT_TRUE(IsListedNotChecked(answer.check, type, kicad::NotCheckedReason::k_BoardEdgeMoved))
            << type;
        EXPECT_EQ(std::ranges::count(answer.check.checkedTypes, std::string(type)), 0) << type;
        EXPECT_EQ(std::ranges::count(answer.check.drc.violations, std::string(type), &Finding::type), 0)
            << type;
    }
}

TEST(ScopedDrcTest, MovingABoardEdgeLeavesTheOutlineTypesNotChecked)
{
    Session session(Board("tinytapeout-demo"), Options());
    const std::vector<kicad::FootprintInfo> parts = session.ListFootprints();
    const auto find = [&parts](const std::string& refdes) {
        const auto found = std::ranges::find(parts, refdes, &kicad::FootprintInfo::refdes);
        if (found == parts.end()) {
            throw std::runtime_error("tinytapeout has no " + refdes);
        }
        return *found;
    };
    const kicad::FootprintInfo j15 = find("J15");
    const kicad::FootprintInfo r11 = find("R11");
    ASSERT_TRUE(session.GetEdgePartIdsConst().contains(j15.id));
    ASSERT_FALSE(session.GetEdgePartIdsConst().contains(r11.id));
    const core::Nm step(core::k_nmPerMm);
    const auto move = [&session, step](const kicad::FootprintInfo& part) {
        kernel::Transaction transaction;
        transaction.intent = "test: move " + part.refdes;
        transaction.ops.push_back(
            PlaceOp("move", part, {part.placement.anchor.x + step, part.placement.anchor.y + step}));
        EXPECT_TRUE(session.Apply(transaction).isCommitted);
    };
    DrcResult last = session.RunDrc();

    move(r11); // no edge: the outline types are checked, as before (but one the proof hasn't shown, M5-T11)
    const ScopedDrcAnswer plain = session.RunScopedDrc();
    EXPECT_FALSE(plain.check.isBoardEdgeMoved);
    for (const std::string_view type : k_outlineTypes) {
        const bool isNotShown =
            std::ranges::find(kicad::NotShownYetTypes(), type) != kicad::NotShownYetTypes().end();
        EXPECT_EQ(std::ranges::count(plain.check.checkedTypes, std::string(type)), isNotShown ? 0 : 1)
            << type;
        EXPECT_EQ(IsListedNotChecked(plain.check, type, kicad::NotCheckedReason::k_NotShownYet), isNotShown)
            << type;
    }
    last = ExpectEqualAndNoMiss(session, "R11", last, false).after; // its role: the outline types checked

    const std::uint64_t beforeEdge = session.GetHeadRevision();
    move(j15);
    ExpectOutlineTypesNotChecked(session);
    const EditJudged edge = ExpectEqualAndNoMiss(session, "J15", last);
    // The rule matters here: the full DRC's outline findings changed with the edge (else the test is empty).
    std::int64_t outlineChanges = 0;
    for (const std::string_view type : k_outlineTypes) {
        const auto byType = edge.sorting.byType.find(std::string(type));
        if (byType != edge.sorting.byType.end()) {
            const auto notChecked = byType->second.find("not_checked");
            outlineChanges += notChecked == byType->second.end() ? 0 : notChecked->second;
        }
    }
    EXPECT_GT(outlineChanges, 0) << "moving J15 changed no outline finding: the test shows nothing";

    ASSERT_TRUE(session.Undo(beforeEdge, "test: the edge back").isCommitted);
    ExpectOutlineTypesNotChecked(session);
    static_cast<void>(ExpectEqualAndNoMiss(session, "J15", edge.after));
}

TEST(ScopedDrcTest, RefusesRevisionZero)
{
    Session session(Board("ecc83-pp"), Options());
    const ScopedDrcAnswer atLoad = session.RunScopedDrc();
    ASSERT_TRUE(atLoad.error.has_value());
    EXPECT_EQ(atLoad.error.value_or(kernel::ErrorInfo{}).code, kernel::error_code::k_unsupportedScope);
    EXPECT_TRUE(atLoad.check.drc.violations.empty());
}

// M5-T11's gate: the 29 types the proof didn't show (kicad::NotShownYetTypes) are never checked by a scoped
// check, each listed not checked with k_NotShownYet, no finding of one given; every other type it can check
// stays checked. On One-Air-Max, whose 199 kept `drill_out_of_range` findings at load are the largest group
// of such a type. Fails if a type of the list is still checked, or one more is left out.
TEST(ScopedDrcTest, TypesNotShownByTheProofAreLeftToTheFullDrc)
{
    Session session(Board("One-Air-Max"), Options());
    EditMaker maker(k_seed);
    static_cast<void>(ApplyEdit(session, maker.Next(session)));
    const ScopedDrcAnswer answer = session.RunScopedDrc();
    ASSERT_FALSE(answer.error.has_value());
    ASSERT_EQ(kicad::NotShownYetTypes().size(), 29U);
    for (const std::string_view type : kicad::NotShownYetTypes()) {
        EXPECT_TRUE(IsListedNotChecked(answer.check, type, kicad::NotCheckedReason::k_NotShownYet)) << type;
        EXPECT_EQ(std::ranges::count(answer.check.checkedTypes, std::string(type)), 0) << type;
        EXPECT_EQ(std::ranges::count(answer.check.drc.violations, std::string(type), &Finding::type), 0)
            << type;
    }
    const std::int64_t notShown = std::ranges::count_if(answer.check.typesNotChecked, [](const auto& type) {
        return type.reason == kicad::NotCheckedReason::k_NotShownYet;
    });
    EXPECT_EQ(notShown, 29);
    for (const std::string_view type :
         {"clearance", "courtyards_overlap", "hole_to_hole", "track_dangling"}) {
        EXPECT_EQ(std::ranges::count(answer.check.checkedTypes, std::string(type)), 1) << type;
    }
}

// M5-T13 (B625): the KiCad providers a scoped check runs, pinned. One put back that the answer doesn't need
// (the library check, break 04 in tests/integration/kicad/mutations/) changes no answer, only the time, so
// only this list sees it. Eight of the part-only ones give only types M5-T11's gate left to the full DRC;
// skipping them showed no gain (B627, the M5 plan's "M5-T13 notes"), so they stay. Fails if a provider is
// added or one is left out.
TEST(ScopedDrcTest, TheProvidersItRunsArePinned)
{
    const std::vector<std::string> expected = {
        "clearance",      "courtyard_clearance", "hole_to_hole_clearance",
        "silk_clearance", "solder_mask_issues",  "physical_clearance",
        "disallow",       "edge_clearance",      "footprint checks",
        "hole_size",      "miscellaneous",       "text_dimensions",
        "text_mirroring", "annular_width",       "width",
        "diameter",       "connectivity"};
    EXPECT_EQ(kicad::ScopedDrc::GetProvidersRun(), expected);
}

} // namespace
} // namespace perfboard::oracle
