// M5-T10 (B7, B8, B477): the refill on request in kicad::BoardEditor, on tests/boards/unused-layers (its
// README): two inner pours saved unfilled, vias and through-hole pads with "remove unused layers", and a part
// (Z1) whose own copper zone is saved filled.
//
// 1. A refill (RefillAllZones) is a routing edit with no items: it fills both pours, sets the zone-layer
//    overrides, and RestoreRouting undoes it exactly (the fingerprint holds the fills and the overrides), its
//    redo record redoes it, and so on.
// 2. B601's guard holds through this path too: tied pours are refused before anything changes, naming them,
//    and the editor stays usable (the refusal comes before the commit). It can't hang: a deadline guards it.
// 3. A refill draws no KiCad ID on its thread (a placement commit does, through KiCad's copy of the part: the
//    test can see a draw).
// 4. B477: a part's own zone fill, emptied by KiCad when the part moves, comes back with the placement undo,
//    and only through the record's saved part fill.
//
// License: GPL-3.0-or-later (links KiCad).

#include "Deadline.hpp"
#include "TestBoards.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/Units.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardFingerprint.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/ZoneTies.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <gtest/gtest.h>
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace {

using perfboard::core::EngineException;
using perfboard::core::ErrorCode;
using perfboard::core::Nm;
using perfboard::kicad::BoardEditor;
using perfboard::kicad::BoardFingerprint;
using perfboard::kicad::BoardLoader;
using perfboard::kicad::CommitResult;
using perfboard::kicad::ComputeBoardFingerprint;
using perfboard::kicad::DrawKicadItemId;
using perfboard::kicad::FootprintInfo;
using perfboard::kicad::PlacementChange;
using perfboard::kicad::PointNm;
using perfboard::kicad::RoutingResult;
using perfboard::kicad::UndoRecord;
using perfboard::kicad::ZoneOverrideRecord;
using perfboard::test_time::Deadline;

// A refill of this board takes milliseconds; two minutes leave room for a busy machine.
constexpr std::chrono::seconds k_refillLimit{120};

std::filesystem::path Board(const std::string_view stem)
{
    return perfboard::test_boards::FindTestBoard(stem).path;
}

// tests/boards/zone-twins (B601): not a corpus board, read where it lies.
std::filesystem::path ZoneTwinsBoard()
{
    return std::filesystem::path(PERFBOARD_REPO_ROOT) / "tests/boards/zone-twins/zone-twins.kicad_pcb";
}

// The items with an override that isn't ZLO_NONE.
std::set<std::string> ItemsWithOverrides(const std::vector<ZoneOverrideRecord>& overrides)
{
    std::set<std::string> items;
    for (const ZoneOverrideRecord& entry : overrides) {
        if (entry.value != 0) {
            items.insert(entry.itemId);
        }
    }
    return items;
}

RoutingResult RefillUnderDeadline(BoardEditor& editor)
{
    const Deadline deadline(k_refillLimit, "BoardEditorRefillTest: the refill");
    return editor.RefillAllZones();
}

TEST(BoardEditorRefillTest, ARefillIsUndoneAndRedoneExactlyWithItsOverrides)
{
    BoardLoader loaded(Board("unused-layers"));
    BoardEditor editor(loaded.GetBoard());
    const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());

    const RoutingResult refilled = RefillUnderDeadline(editor);
    EXPECT_EQ(refilled.zonesRefilled, 2); // the two pours; Z1's own zone is a part's, which KiCad never fills
    EXPECT_TRUE(refilled.record.created.empty());
    EXPECT_TRUE(refilled.record.removed.empty());
    // Saved unfilled: each pour's layer is there with no polygon (its hash is the empty fill's).
    EXPECT_EQ(refilled.record.fillDigestsBefore.size(), 2U);
    EXPECT_EQ(refilled.record.fillDigestsAfter.size(), 2U); // GND on In1.Cu, +3V3 on In2.Cu
    EXPECT_NE(refilled.record.fillDigestsAfter, refilled.record.fillDigestsBefore);
    EXPECT_TRUE(ItemsWithOverrides(refilled.record.zoneOverridesBefore).empty()); // no fill has set any yet
    const BoardFingerprint filled = ComputeBoardFingerprint(loaded.GetBoard());
    EXPECT_NE(filled, atLoad) << "the refill changed nothing";

    const RoutingResult undone = editor.RestoreRouting(refilled.record);
    EXPECT_EQ(undone.netsNotRestored, 0);
    EXPECT_EQ(undone.overrideMismatches, 0);
    EXPECT_EQ(undone.fillDigestMismatches, 0);
    // The refill set overrides on the three vias and J1's two pads (the README), which the undo cleared.
    EXPECT_GE(ItemsWithOverrides(undone.record.zoneOverridesBefore).size(), 5U);
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad);

    const RoutingResult redone = editor.RestoreRouting(undone.record);
    EXPECT_EQ(redone.overrideMismatches, 0);
    EXPECT_EQ(redone.fillDigestMismatches, 0);
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), filled);
    static_cast<void>(editor.RestoreRouting(redone.record));
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad);

    // A second refill from the board as loaded gives the same fills (KiCad's fill is repeatable, D1-T2).
    EXPECT_EQ(RefillUnderDeadline(editor).record.fillDigestsAfter, refilled.record.fillDigestsAfter);
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), filled);
}

// B601: tied pours are refused before anything changes (k_Conflict, not k_Internal: the editor is not broken,
// a second ask gets the same refusal).
TEST(BoardEditorRefillTest, ARefillOfTiedPoursIsRefusedAndChangesNothing)
{
    BoardLoader loaded(ZoneTwinsBoard());
    perfboard::kicad::CopyZoneIdForTest(loaded.GetBoard(), 0, 1);
    ASSERT_EQ(perfboard::kicad::FindZoneTies(loaded.GetBoard()).size(), 1U);
    BoardEditor editor(loaded.GetBoard());
    const BoardFingerprint before = ComputeBoardFingerprint(loaded.GetBoard());
    for (int ask = 0; ask < 2; ++ask) {
        try {
            static_cast<void>(RefillUnderDeadline(editor));
            ADD_FAILURE() << "the refill of tied pours was not refused";
        } catch (const EngineException& error) {
            EXPECT_EQ(error.GetCode(), ErrorCode::k_Conflict) << error.what();
            EXPECT_NE(std::string(error.what()).find("zone fill refused"), std::string::npos) << error.what();
            EXPECT_NE(std::string(error.what()).find("F.Cu"), std::string::npos) << error.what();
        }
    }
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), before);
}

FootprintInfo PartNamed(const BoardEditor& editor, const std::string& refdes)
{
    const std::vector<std::string> ids = editor.FindFootprintsByReference(refdes);
    EXPECT_EQ(ids.size(), 1U) << refdes;
    return editor.GetFootprintInfo(ids.empty() ? std::string() : ids.front());
}

PlacementChange MoveBy(const FootprintInfo& part, const std::int64_t dxNm)
{
    return {part.id, PointNm{part.placement.anchor.x + Nm(dxNm), part.placement.anchor.y}, {}, {}, {}, {}};
}

// The next ID KiCad's generator of this thread draws after a load and `step` (BoardLoader seeds it at every
// load, B447).
template <typename TStep> std::string NextIdAfter(const TStep& step)
{
    BoardLoader loaded(Board("unused-layers"));
    step(loaded);
    return DrawKicadItemId();
}

TEST(BoardEditorRefillTest, ARefillDrawsNoKicadIdOnItsThread)
{
    const std::string plain = NextIdAfter([](BoardLoader&) {});
    const std::string refilled = NextIdAfter([](BoardLoader& loaded) {
        BoardEditor editor(loaded.GetBoard());
        static_cast<void>(RefillUnderDeadline(editor));
    });
    EXPECT_EQ(refilled, plain);
    // The test can see a draw: a placement commit makes some (KiCad's commit copies the part, and each copy
    // of a pad draws an ID before it takes the pad's).
    const std::string afterCommit = NextIdAfter([](BoardLoader& loaded) {
        BoardEditor editor(loaded.GetBoard());
        static_cast<void>(editor.ApplyPlacements({MoveBy(PartNamed(editor, "R1"), 500'000)}));
    });
    EXPECT_NE(afterCommit, plain);
}

// B477: Z1's own zone, saved filled, is emptied by KiCad when Z1 moves; the undo puts the fill back from the
// record. Without the record's saved part fill the board stays changed (the test can fail).
TEST(BoardEditorRefillTest, APartsOwnZoneFillComesBackWithItsUndo)
{
    BoardLoader loaded(Board("unused-layers"));
    BoardEditor editor(loaded.GetBoard());
    const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());
    const FootprintInfo z1 = PartNamed(editor, "Z1");

    const CommitResult moved = editor.ApplyPlacements({MoveBy(z1, 1'000'000)});
    ASSERT_EQ(moved.undo.partFills.size(), 1U);
    EXPECT_GT(moved.undo.partFillsBytes, 0U);
    const BoardFingerprint atMoved = ComputeBoardFingerprint(loaded.GetBoard());
    const CommitResult back = editor.RestorePlacements(moved.undo);
    EXPECT_EQ(back.netsNotRestored, 0);
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad);
    const CommitResult redone = editor.RestorePlacements(back.undo); // moved again: its zone empty again
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atMoved);
    static_cast<void>(editor.RestorePlacements(redone.undo));
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad);

    // A part with no copper zone saves nothing.
    EXPECT_TRUE(editor.ApplyPlacements({MoveBy(PartNamed(editor, "R1"), 500'000)}).undo.partFills.empty());

    // The same undo without the saved part fill: the part comes back, its zone stays empty (B477 as it was).
    const CommitResult movedAgain = editor.ApplyPlacements({MoveBy(z1, 2'000'000)});
    UndoRecord withoutFill = movedAgain.undo;
    withoutFill.partFills.clear();
    static_cast<void>(editor.RestorePlacements(withoutFill));
    EXPECT_NE(ComputeBoardFingerprint(loaded.GetBoard()), atLoad);
}

// A saved part fill of a zone that is in none of the record's parts is refused before anything changes.
TEST(BoardEditorRefillTest, APartFillOfAnotherPartIsRefused)
{
    BoardLoader loaded(Board("unused-layers"));
    BoardEditor editor(loaded.GetBoard());
    const CommitResult movedZ1 = editor.ApplyPlacements({MoveBy(PartNamed(editor, "Z1"), 1'000'000)});
    const CommitResult movedR1 = editor.ApplyPlacements({MoveBy(PartNamed(editor, "R1"), 1'000'000)});
    const BoardFingerprint before = ComputeBoardFingerprint(loaded.GetBoard());
    UndoRecord wrong = movedR1.undo;
    wrong.partFills = movedZ1.undo.partFills;
    try {
        static_cast<void>(editor.RestorePlacements(wrong));
        ADD_FAILURE() << "a part fill of another part was taken";
    } catch (const EngineException& error) {
        EXPECT_EQ(error.GetCode(), ErrorCode::k_InvalidArgument) << error.what();
    }
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), before);
}

} // namespace
