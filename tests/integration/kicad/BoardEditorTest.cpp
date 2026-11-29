// BoardEditor on real boards: changes are exact to undo (ADR-0012), bad input changes nothing, and
// memory stays flat over many commits (ADR-0011).
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/BoardEditor.hpp"

#include "TestBoards.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/BoardFingerprint.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/BoardLoader.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <gtest/gtest.h>
#include <limits>
#include <malloc.h>
#include <ranges>
#include <string>
#include <vector>

namespace {

using perfboard::core::Ddeg;
using perfboard::core::EngineException;
using perfboard::core::ErrorCode;
using perfboard::core::Nm;
using perfboard::kicad::BoardEditor;
using perfboard::kicad::BoardFingerprint;
using perfboard::kicad::BoardInspector;
using perfboard::kicad::BoardLoader;
using perfboard::kicad::CommitResult;
using perfboard::kicad::ComputeBoardFingerprint;
using perfboard::kicad::FootprintInfo;
using perfboard::kicad::NetChange;
using perfboard::kicad::PlacementChange;
using perfboard::kicad::PointNm;
using perfboard::kicad::UndoRecord;
using perfboard::test_boards::TestBoard;

// The lock a test sets: the other one, except for a part of a locked group, which can't be unlocked on
// its own (BoardEditor refuses it): it is "locked" again, which changes nothing.
bool OtherLock(const FootprintInfo& footprint)
{
    return footprint.isLockedByGroup || !footprint.placement.isLocked;
}

// A change that moves, turns (by an odd angle), flips and toggles the lock, all at once.
PlacementChange EverythingAtOnce(const FootprintInfo& footprint)
{
    const PointNm& at = footprint.placement.anchor;
    return {footprint.id,
            PointNm{at.x + Nm(1'234'567), at.y - Nm(2'345'678)},
            std::nullopt,
            Ddeg(333),
            !footprint.placement.isOnBottom,
            OtherLock(footprint)};
}

// The i-th edit of a stack: one kind at a time, in turn (move, absolute angle, turn, flip, lock).
PlacementChange OneKind(const FootprintInfo& footprint, const std::size_t i)
{
    PlacementChange change{footprint.id, {}, {}, {}, {}, {}};
    switch (i % 5) {
    case 0:
        change.anchor = PointNm{footprint.placement.anchor.x + Nm(500'000), footprint.placement.anchor.y};
        break;
    case 1:
        change.angle = Ddeg(-1234);
        break;
    case 2:
        change.rotateBy = Ddeg(900);
        break;
    case 3:
        change.isOnBottom = !footprint.placement.isOnBottom;
        break;
    default:
        change.isLocked = OtherLock(footprint);
        break;
    }
    return change;
}

ErrorCode CodeOf(BoardEditor& editor, const std::vector<PlacementChange>& changes)
{
    try {
        static_cast<void>(editor.ApplyPlacements(changes));
    } catch (const EngineException& error) {
        return error.GetCode();
    }
    return ErrorCode::k_Ok;
}

class BoardEditorTest : public ::testing::TestWithParam<TestBoard>
{
};

TEST_P(BoardEditorTest, EveryFootprintChangedAndRestoredGivesTheLoadedBoard)
{
    BoardLoader loaded(GetParam().path);
    BoardEditor editor(loaded.GetBoard());
    const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());
    const std::vector<FootprintInfo> footprints = editor.ListFootprints();
    std::int64_t mismatches = 0;
    std::int64_t netChanges = 0;
    std::vector<double> applyMs;
    for (std::size_t i = 0; i < footprints.size(); ++i) {
        const CommitResult edit = editor.ApplyPlacements({EverythingAtOnce(footprints[i])});
        applyMs.push_back(edit.durationMs);
        netChanges += static_cast<std::int64_t>(edit.undo.netChanges.size());
        if (i < 3) { // the edit must really change the board, or this test proves nothing
            EXPECT_NE(ComputeBoardFingerprint(loaded.GetBoard()), atLoad) << footprints[i].refdes;
        }
        EXPECT_EQ(editor.RestorePlacements(edit.undo).netsNotRestored, 0) << footprints[i].refdes;
        if (ComputeBoardFingerprint(loaded.GetBoard()) != atLoad) {
            ADD_FAILURE() << "not restored: " << footprints[i].refdes << " (" << footprints[i].id << ")";
            ++mismatches;
        }
    }
    EXPECT_EQ(mismatches, 0);
    // For the record (--gtest_output=json): one commit with all four changes, incl. metrics and stale zones.
    std::ranges::sort(applyMs);
    RecordProperty("apply_ms_median", std::to_string(applyMs[applyMs.size() / 2]));
    RecordProperty("apply_ms_max", std::to_string(applyMs.back()));
    RecordProperty("net_changes_by_kicad", std::to_string(netChanges));
}

TEST_P(BoardEditorTest, StackedEditsUndoNewestFirstAndRedo)
{
    BoardLoader loaded(GetParam().path);
    BoardEditor editor(loaded.GetBoard());
    const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());
    const std::vector<FootprintInfo> footprints = editor.ListFootprints();

    std::vector<UndoRecord> undos;
    for (std::size_t i = 0; i < 40; ++i) { // the same footprint comes back often on small boards
        const FootprintInfo footprint = editor.ListFootprints()[(i * 7) % footprints.size()];
        undos.push_back(editor.ApplyPlacements({OneKind(footprint, i)}).undo);
    }
    const BoardFingerprint edited = ComputeBoardFingerprint(loaded.GetBoard());
    std::vector<UndoRecord> redos;
    for (const UndoRecord& undo : std::views::reverse(undos)) {
        redos.push_back(editor.RestorePlacements(undo).undo);
    }
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad);
    for (const UndoRecord& redo : std::views::reverse(redos)) { // an undo can be undone
        static_cast<void>(editor.RestorePlacements(redo));
    }
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), edited);
}

TEST_P(BoardEditorTest, BadInputChangesNothing)
{
    BoardLoader loaded(GetParam().path);
    BoardEditor editor(loaded.GetBoard());
    const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());
    const std::vector<FootprintInfo> footprints = editor.ListFootprints();
    const FootprintInfo& first = footprints.front();
    const PlacementChange good = OneKind(first, 0);
    PlacementChange farAway{first.id, PointNm{BoardEditor::k_maxReachNm, Nm(0)}, {}, {}, {}, {}};
    const PlacementChange both{first.id, {}, Ddeg(900), Ddeg(900), {}, {}};
    const PlacementChange nothing{first.id, {}, {}, {}, {}, {}};
    PlacementChange unknown = good;
    unknown.footprintId = "00000000-0000-0000-0000-000000000000";

    EXPECT_EQ(CodeOf(editor, {}), ErrorCode::k_InvalidArgument);
    EXPECT_EQ(CodeOf(editor, {farAway}), ErrorCode::k_OutOfRange); // the limit + the part's own size
    PlacementChange downFar{first.id, PointNm{Nm(0), -BoardEditor::k_maxReachNm}, {}, {}, {}, {}};
    EXPECT_EQ(CodeOf(editor, {downFar}), ErrorCode::k_OutOfRange);
    downFar.anchor = PointNm{Nm(0), Nm(std::numeric_limits<std::int64_t>::min())}; // no overflow in the check
    EXPECT_EQ(CodeOf(editor, {downFar}), ErrorCode::k_OutOfRange);
    EXPECT_EQ(CodeOf(editor, {both}), ErrorCode::k_InvalidArgument);
    EXPECT_EQ(CodeOf(editor, {nothing}), ErrorCode::k_InvalidArgument);
    EXPECT_EQ(CodeOf(editor, {unknown}), ErrorCode::k_NotFound);
    if (footprints.size() > 1) { // all or nothing: a good change before a bad one is not applied
        farAway.footprintId = footprints[1].id;
        EXPECT_EQ(CodeOf(editor, {good, farAway}), ErrorCode::k_OutOfRange);
    }
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad);
    EXPECT_EQ(editor.ListFootprints().front().placement, first.placement);
}

INSTANTIATE_TEST_SUITE_P(Corpus, BoardEditorTest,
                         ::testing::ValuesIn(perfboard::test_boards::LoadTestBoards({"core", "edge"})),
                         [](const ::testing::TestParamInfo<TestBoard>& board) { return board.param.name; });

// The tests below need one small board only.
TestBoard Ecc83()
{
    return perfboard::test_boards::FindTestBoard("ecc83-pp");
}

std::int64_t HeapInUse()
{
    const struct mallinfo2 info = mallinfo2();
    return static_cast<std::int64_t>(info.uordblks + info.hblkhd);
}

TEST(BoardEditorMemoryTest, ThousandCommitsKeepTheHeapFlat)
{
    // ADR-0011: without SKIP_UNDO a commit leaks its undo copies (about 39 KB per commit on cm5), and
    // without draining, the tool event queue grows by about 240 bytes per commit (240 KB per 1,000).
    // The limit by M5-T13's rule v3: halfway between the largest growth with the drain and the smallest
    // without it, rounded down to whole KiB. B800 measured both on 2026-11-22 on the build machine. With the
    // drain: 36,752 to 62,896 bytes in 55 runs alone or beside a build, and 73,120 at most in a chain that
    // shared the machine (M2-T1's "about 6 KB" is long out of date). Without it (the drain left out on a
    // probe build, never merged): 279,920 to 301,024 bytes in 20 runs. (73,120 + 279,920) / 2 = 176,520,
    // rounded down: 172 KiB. Row B800 has every run.
    constexpr std::int64_t k_growthLimitBytes = std::int64_t{172} * 1024;
    BoardLoader loaded(Ecc83().path);
    BoardEditor editor(loaded.GetBoard());
    const std::vector<FootprintInfo> footprints = editor.ListFootprints();
    const auto roundTrip = [&](const std::size_t i) {
        const CommitResult edit = editor.ApplyPlacements({OneKind(footprints[i % footprints.size()], 0)});
        static_cast<void>(editor.RestorePlacements(edit.undo));
    };
    for (std::size_t i = 0; i < 100; ++i) { // warm-up: caches fill on the first pass over the footprints
        roundTrip(i);
    }
    const std::int64_t before = HeapInUse();
    for (std::size_t i = 0; i < 500; ++i) { // 1,000 commits
        roundTrip(i);
    }
    const std::int64_t growth = HeapInUse() - before;
    RecordProperty("heap_growth_bytes", std::to_string(growth));
    EXPECT_LT(growth, k_growthLimitBytes) << "heap growth over 1,000 commits: " << growth << " bytes";
}

TEST(BoardEditorQueryTest, FootprintsAreSortedAndFoundByReference)
{
    BoardLoader loaded(Ecc83().path);
    const BoardEditor editor(loaded.GetBoard());
    const std::vector<FootprintInfo> footprints = editor.ListFootprints();
    ASSERT_FALSE(footprints.empty());
    EXPECT_TRUE(std::ranges::is_sorted(footprints, {}, &FootprintInfo::id));
    for (const FootprintInfo& footprint : footprints) {
        const std::vector<std::string> ids = editor.FindFootprintsByReference(footprint.refdes);
        EXPECT_NE(std::ranges::find(ids, footprint.id), ids.end()) << footprint.refdes;
        EXPECT_LE(footprint.extentMin.x, Nm(0));
        EXPECT_GE(footprint.extentMax.x, Nm(0));
    }
    EXPECT_TRUE(editor.FindFootprintsByReference("NO_SUCH_PART").empty());
}

// KiCad reports a footprint inside a locked group as locked, whatever its own flag says (since KiCad
// master 240efade, M3-T1). R1 of this board is in a locked group, R2 isn't.
TEST(BoardEditorLockTest, PartOfALockedGroupIsLockedAndCanNotBeUnlockedAlone)
{
    BoardLoader loaded(perfboard::test_boards::FindTestBoard("locked-group").path);
    BoardEditor editor(loaded.GetBoard());
    const std::vector<std::string> r1 = editor.FindFootprintsByReference("R1");
    const std::vector<std::string> r2 = editor.FindFootprintsByReference("R2");
    ASSERT_EQ(r1.size(), 1U);
    ASSERT_EQ(r2.size(), 1U);
    const FootprintInfo grouped = editor.GetFootprintInfo(r1.front());
    EXPECT_TRUE(grouped.placement.isLocked);
    EXPECT_TRUE(grouped.isLockedByGroup);
    EXPECT_FALSE(editor.GetFootprintInfo(r2.front()).isLockedByGroup);

    const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());
    const PlacementChange unlock{grouped.id, {}, {}, {}, {}, false};
    EXPECT_EQ(CodeOf(editor, {unlock}), ErrorCode::k_Conflict);
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad);

    // Locking it again and moving it (BoardEditor leaves lock rules to the planner), then undoing,
    // gives the loaded board back; the lock stays as KiCad reports it.
    const PlacementChange relockAndMove{
        grouped.id, PointNm{grouped.placement.anchor.x + Nm(1'000'000), grouped.placement.anchor.y},
        {},         {},
        {},         true};
    const CommitResult edit = editor.ApplyPlacements({relockAndMove});
    EXPECT_TRUE(editor.GetFootprintInfo(grouped.id).placement.isLocked);
    // An undo record that says "unlocked" for it (hand-made, or from another board) is refused too.
    UndoRecord unlocking = edit.undo;
    unlocking.footprints.front().isLocked = false;
    EXPECT_THROW(static_cast<void>(editor.RestorePlacements(unlocking)), EngineException);
    static_cast<void>(editor.RestorePlacements(edit.undo));
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad);
    EXPECT_EQ(editor.GetFootprintInfo(grouped.id), grouped);
}

TEST(BoardEditorQueryTest, CommitReportsStaleZones)
{
    // ecc83 has one GND zone under its parts, so moving any part touches it.
    BoardLoader loaded(Ecc83().path);
    BoardEditor editor(loaded.GetBoard());
    const FootprintInfo footprint = editor.ListFootprints().front();
    const CommitResult edit = editor.ApplyPlacements({OneKind(footprint, 0)});
    EXPECT_FALSE(edit.staleZoneIds.empty());
    EXPECT_TRUE(std::ranges::is_sorted(edit.staleZoneIds));
    EXPECT_GE(edit.durationMs, 0.0);
    const CommitResult undo = editor.RestorePlacements(edit.undo);
    EXPECT_EQ(undo.staleZoneIds, edit.staleZoneIds);
}

// M5-T7a: each touched part's box from just before the commit, once per part, in the undo record's order: a
// part changed twice gives the box before its first change; an undo gives the boxes before it.
TEST(BoardEditorQueryTest, CommitReportsEachPartsBoxBeforeIt)
{
    BoardLoader loaded(Ecc83().path);
    BoardEditor editor(loaded.GetBoard());
    const std::vector<FootprintInfo> parts = editor.ListFootprints();
    ASSERT_GE(parts.size(), 2U);
    const FootprintInfo& first = parts[0];
    const FootprintInfo& second = parts[1];
    const auto boxOf = [](const FootprintInfo& part) {
        const PointNm anchor = part.placement.anchor;
        return perfboard::kicad::PartBox{
            .footprintId = part.id,
            .min = {.x = anchor.x + part.extentMin.x, .y = anchor.y + part.extentMin.y},
            .max = {.x = anchor.x + part.extentMax.x, .y = anchor.y + part.extentMax.y}};
    };
    const auto moved = [](const FootprintInfo& part, const std::int64_t byNm) {
        PlacementChange change{part.id, {}, {}, {}, {}, {}};
        change.anchor = PointNm{part.placement.anchor.x + Nm(byNm), part.placement.anchor.y};
        return change;
    };
    constexpr std::int64_t k_stepNm = 1'000'000;
    const CommitResult edit =
        editor.ApplyPlacements({moved(first, k_stepNm), moved(second, k_stepNm), moved(first, 3 * k_stepNm)});
    ASSERT_EQ(edit.boxesBefore.size(), 2U);
    EXPECT_EQ(edit.boxesBefore[0], boxOf(first));
    EXPECT_EQ(edit.boxesBefore[1], boxOf(second));

    const FootprintInfo firstMoved = editor.GetFootprintInfo(first.id);
    const CommitResult undo = editor.RestorePlacements(edit.undo);
    ASSERT_EQ(undo.boxesBefore.size(), 2U);
    EXPECT_EQ(undo.boxesBefore[0], boxOf(firstMoved));
    EXPECT_EQ(editor.GetFootprintInfo(first.id), first);
}

TEST(BoardEditorQueryTest, CommitReportsMetrics)
{
    // multichannel is unrouted (148 connections), so moving parts changes the airline length.
    BoardLoader loaded(perfboard::test_boards::FindTestBoard("multichannel_mixer-unrouted").path);
    BoardEditor editor(loaded.GetBoard());
    const perfboard::kicad::BoardMetrics atLoad = editor.ComputeMetrics();
    BoardInspector inspector(loaded.GetBoard());
    EXPECT_EQ(atLoad.unconnected, inspector.ComputeRatsnest().unroutedConnections);
    EXPECT_GT(atLoad.unconnected, 0);
    std::int64_t lengthChanged = 0; // not every move changes it (89 of 114 did when this was written)
    for (const FootprintInfo& footprint : editor.ListFootprints()) {
        const CommitResult edit = editor.ApplyPlacements({OneKind(footprint, 0)});
        lengthChanged += edit.metrics.ratsnestLength != atLoad.ratsnestLength ? 1 : 0;
        EXPECT_EQ(editor.RestorePlacements(edit.undo).metrics, atLoad) << footprint.refdes;
    }
    EXPECT_GT(lengthChanged, 0);
}

TEST(BoardEditorRangeTest, JustInsideTheLimitIsAcceptedOneMoreIsNot)
{
    BoardLoader loaded(Ecc83().path);
    BoardEditor editor(loaded.GetBoard());
    const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());
    const FootprintInfo first = editor.ListFootprints().front();
    // reach covers the box corners (checked independently of BoardEditor's own formula).
    for (const Nm x : {first.extentMin.x, first.extentMax.x}) {
        for (const Nm y : {first.extentMin.y, first.extentMax.y}) {
            EXPECT_GE(static_cast<double>(first.reach.GetValue()),
                      std::hypot(static_cast<double>(x.GetValue()), static_cast<double>(y.GetValue())));
        }
    }
    const Nm edge = BoardEditor::k_maxReachNm - first.reach;
    PlacementChange change{first.id, PointNm{-edge, Nm(0)}, {}, {}, {}, {}};
    const CommitResult edit = editor.ApplyPlacements({change});
    static_cast<void>(editor.RestorePlacements(edit.undo));
    change.anchor = PointNm{-edge - Nm(1), Nm(0)};
    EXPECT_EQ(CodeOf(editor, {change}), ErrorCode::k_OutOfRange);
    // With repeats, each change is checked where the earlier ones put the part: going to the edge is
    // fine, then 1 nm further in the same commit is not, and nothing is applied.
    const PlacementChange toEdge{first.id, PointNm{-edge, Nm(0)}, {}, {}, {}, {}};
    const PlacementChange turnThere{first.id, {}, {}, Ddeg(900), {}, {}};
    EXPECT_EQ(CodeOf(editor, {toEdge, turnThere, change}), ErrorCode::k_OutOfRange);
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad);
}

TEST(BoardEditorRestoreTest, SameFootprintSeveralTimesInOneCommit)
{
    // A transaction can lock a part, turn it, then unlock and move it: one commit, applied in order. The
    // undo record holds the footprint once, as it was before its first change.
    BoardLoader loaded(Ecc83().path);
    BoardEditor editor(loaded.GetBoard());
    const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());
    const FootprintInfo first = editor.ListFootprints().front();
    const PointNm moved{first.placement.anchor.x + Nm(700'000), first.placement.anchor.y};
    const CommitResult edit = editor.ApplyPlacements({{first.id, {}, {}, {}, {}, true},
                                                      {first.id, {}, {}, Ddeg(450), {}, {}},
                                                      {first.id, moved, {}, Ddeg(450), {}, false}});
    ASSERT_EQ(edit.undo.footprints.size(), 1U);
    EXPECT_EQ(edit.undo.footprints.front().isLocked, first.placement.isLocked);
    const FootprintInfo after = editor.ListFootprints().front(); // sorted by ID: the same footprint
    EXPECT_EQ(after.placement.anchor, moved);
    // Two turns of 45°; KiCad keeps angles within ±180°, so compare modulo 360°.
    EXPECT_EQ((after.placement.angle - first.placement.angle - Ddeg(900)).GetValue() % 3600, 0);
    EXPECT_FALSE(after.placement.isLocked);
    static_cast<void>(editor.RestorePlacements(edit.undo));
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad);
}

TEST(BoardEditorRestoreTest, BadUndoRecordChangesNothing)
{
    // Undo records come back from the journal: every field is checked before anything changes.
    BoardLoader loaded(Ecc83().path);
    BoardEditor editor(loaded.GetBoard());
    const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());
    const FootprintInfo first = editor.ListFootprints().front();
    const CommitResult edit = editor.ApplyPlacements({OneKind(first, 0)});
    const UndoRecord& good = edit.undo;
    ASSERT_FALSE(edit.staleZoneIds.empty()); // a zone: a real item that carries a net
    const BoardFingerprint edited = ComputeBoardFingerprint(loaded.GetBoard());
    ASSERT_FALSE(good.footprints.front().texts.empty());
    const auto codeOf = [&editor](const UndoRecord& record) {
        try {
            static_cast<void>(editor.RestorePlacements(record));
        } catch (const EngineException& error) {
            return error.GetCode();
        }
        return ErrorCode::k_Ok;
    };
    UndoRecord bad = good;
    bad.footprints.front().texts.front().id = "00000000-0000-0000-0000-000000000000";
    EXPECT_EQ(codeOf(bad), ErrorCode::k_NotFound);
    bad = good;
    bad.footprints.front().texts.front().horizontalAlign = 7;
    EXPECT_EQ(codeOf(bad), ErrorCode::k_InvalidArgument);
    bad = good;
    bad.footprints.front().angleDegrees = std::numeric_limits<double>::quiet_NaN();
    EXPECT_EQ(codeOf(bad), ErrorCode::k_InvalidArgument);
    bad = good;
    bad.footprints.front().anchor = PointNm{Nm(std::numeric_limits<std::int64_t>::max()), Nm(0)};
    EXPECT_EQ(codeOf(bad), ErrorCode::k_OutOfRange);
    bad = good;
    bad.netChanges.push_back(NetChange{first.id, 0}); // a footprint is not a connected item
    EXPECT_EQ(codeOf(bad), ErrorCode::k_NotFound);
    bad = good;
    bad.netChanges.push_back(NetChange{edit.staleZoneIds.front(), 999'999}); // a net the board doesn't have
    EXPECT_EQ(codeOf(bad), ErrorCode::k_NotFound);
    bad = good;
    bad.footprints.front().id = "00000000-0000-0000-0000-000000000000";
    EXPECT_EQ(codeOf(bad), ErrorCode::k_NotFound);
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), edited);
    static_cast<void>(editor.RestorePlacements(good)); // the editor is still usable, and still correct
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad);
}

TEST(BoardEditorRestoreTest, NetsKicadChangesAreUndoneAndRedoneExactly)
{
    // On multichannel, some moves make KiCad give a floating via the net of what it now touches
    // (ADR-0012). Find one such move, then undo and redo it.
    BoardLoader loaded(perfboard::test_boards::FindTestBoard("multichannel_mixer-unrouted").path);
    BoardEditor editor(loaded.GetBoard());
    const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());
    for (const FootprintInfo& footprint : editor.ListFootprints()) {
        for (const std::int64_t stepUm : {1'000, -1'000, 2'500, -2'500, 5'000, -5'000}) {
            const PointNm& at = footprint.placement.anchor;
            const CommitResult edit =
                editor.ApplyPlacements({{footprint.id,
                                         PointNm{at.x + Nm(stepUm * 1'000), at.y + Nm(stepUm * 500)},
                                         {},
                                         {},
                                         {},
                                         {}}});
            if (edit.undo.netChanges.empty()) {
                static_cast<void>(editor.RestorePlacements(edit.undo));
                continue;
            }
            const BoardFingerprint edited = ComputeBoardFingerprint(loaded.GetBoard());
            const CommitResult undo = editor.RestorePlacements(edit.undo);
            EXPECT_EQ(undo.netsNotRestored, 0);
            EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad);
            const CommitResult redo = editor.RestorePlacements(undo.undo);
            EXPECT_EQ(redo.netsNotRestored, 0);
            EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), edited);
            RecordProperty("footprint", footprint.refdes);
            RecordProperty("net_changes", std::to_string(edit.undo.netChanges.size()));
            return;
        }
    }
    FAIL() << "no move re-netted a via: this test proved nothing";
}

} // namespace
