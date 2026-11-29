// L1-T3: an export for an older KiCad leaves the live session as it was. KiCad's downgrade reads boards and a
// project of its own, which draws KiCad IDs and sets KiCad's version-control context on the thread that runs
// it; the Session runs it on a thread of its own, from the exported files. So after it the board's
// fingerprint, the journal and the next KiCad ID this thread draws are those of the same session without
// the export (the check of LibraryChecksTest.ADrcMovesTheIdGeneratorOfItsThread).
//
// License: GPL-3.0-or-later (links KiCad).

#include "TestBoards.hpp"
#include "perfboard/core/Units.hpp"
#include "perfboard/kernel/JsonCodec.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kicad/BoardLoader.hpp"

#include <cstdint>
#include <gtest/gtest.h>
#include <string>

namespace {

using namespace perfboard::kernel;
using perfboard::kicad::DowngradeOutcome;

SessionOptions Options()
{
    return {"test", "test", false};
}

enum class Export : std::uint8_t { k_None, k_Newest, k_ForKicad9 };

// What a session on `board` leaves after one turn of its first part and then `export`: the next KiCad ID this
// thread draws, and the journal with the board's fingerprint at its head.
struct After
{
    std::string nextId;
    std::string journal;
};

After TurnThenExport(const std::string& board, const Export what)
{
    Session session(perfboard::test_boards::FindTestBoard(board).path, Options());
    Transaction turn;
    turn.intent = "turn the first part";
    const ItemRef first{ItemRef::Kind::k_Uuid, session.ListFootprints().front().id};
    turn.ops.push_back({"turn", "a quarter turn", {}, Rotate{first, perfboard::core::Ddeg(900)}});
    EXPECT_TRUE(session.Apply(turn).isCommitted);
    const perfboard::kicad::BoardFingerprint before = session.ComputeFingerprint();
    if (what == Export::k_Newest) {
        EXPECT_FALSE(session.ExportKicadFiles().empty());
    } else if (what == Export::k_ForKicad9) {
        const Session::KicadExport exported = session.ExportKicadFilesFor({"9.0", false});
        EXPECT_EQ(exported.downgrade.outcome, DowngradeOutcome::k_Written) << exported.downgrade.reason;
        EXPECT_FALSE(exported.downgrade.files.empty());
        EXPECT_FALSE(exported.files.empty());
    }
    After after;
    after.nextId = perfboard::kicad::DrawKicadItemId(); // first: nothing below may draw before it
    EXPECT_EQ(session.ComputeFingerprint(), before);
    after.journal =
        JournalLine(session.GetHeaderConst(), session.GetJournalConst(), session.ComputeFingerprint());
    return after;
}

// ecc83 has no via; multichannel-unrouted's 19 floating vias come from a KiCad 9 file, so its export for
// KiCad 9.0 takes B487's path (their protection "off" not counted as a loss) on the private copy.
TEST(SessionExportTest, AnExportForAnOlderKicadLeavesTheSessionAsItWas)
{
    for (const std::string board : {"ecc83-pp", "multichannel_mixer-unrouted"}) {
        SCOPED_TRACE(board);
        const After plain = TurnThenExport(board, Export::k_None);
        for (const Export what : {Export::k_Newest, Export::k_ForKicad9}) {
            SCOPED_TRACE(what == Export::k_Newest ? "newest" : "for KiCad 9.0");
            const After exported = TurnThenExport(board, what);
            EXPECT_EQ(exported.nextId, plain.nextId);
            EXPECT_EQ(exported.journal, plain.journal);
        }
    }
}

TEST(SessionExportTest, OnlyTheTargetsKicadKnows)
{
    EXPECT_TRUE(Session::IsKicadTarget("KiCad 10.0"));
    EXPECT_TRUE(Session::IsKicadTarget("9.0"));
    EXPECT_FALSE(Session::IsKicadTarget("10.99"));
    EXPECT_FALSE(Session::IsKicadTarget(""));
}

} // namespace
