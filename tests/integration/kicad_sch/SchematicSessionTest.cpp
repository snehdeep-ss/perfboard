// M8b-T7: the schematic session (kicad_sch/SchematicSession.hpp): accepted transactions journaled, undo by
// replay back to any revision byte for byte, the refusals of undo and of an opened project, the journal read
// back to the same bytes, KiCad's clean-up caught (B533), and the worker's `run` and `replay` in two
// processes on a request file (tests/integration/requests/schematic/small-undo.jsonl).

#include "perfboard/kicad_sch/SchematicSession.hpp"

#include "DemoProject.hpp"
#include "DrawingSupport.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/schematic/Digest.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"
#include "perfboard/schematic/SchematicJournal.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <map>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace perfboard::test_schematics {
namespace {

namespace fs = std::filesystem;
using kicad_sch::SchematicSession;
using schematic::SchematicJournalEntry;

constexpr const char* k_scratchDemo = "ecc83";

kicad_sch::SessionStamp TestStamp()
{
    return {"test-engine", "test-kicad"};
}

// The session's schematic saved into `scratch` beside the demo copy, as bytes by file.
std::map<std::string, std::string> Saved(SchematicSession& session, const DemoProject& scratch,
                                         const std::string& name)
{
    static_cast<void>(session.SaveCopy(scratch.Beside(name)));
    return ReadFolder(scratch.Beside(name));
}

std::vector<std::string> SessionLines()
{
    std::vector<std::string> lines = {ConnectorFirst()};
    for (const std::string& line : SmallTransactions()) {
        lines.push_back(line);
    }
    return lines;
}

TEST(SchematicSessionTest, UndoBringsBackAnyRevisionByteForByte)
{
    const DemoProject scratch(k_scratchDemo);
    SchematicSession session(kicad_sch::MakeNewProjectHeader(TestStamp()));
    std::vector<std::map<std::string, std::string>> saves = {Saved(session, scratch, "r0")};
    std::vector<std::uint64_t> digests = {schematic::Digest(session.GetDesignConst())};
    const std::vector<std::string> lines = SessionLines();
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const schematic::TransactionReport report = session.Apply(Transaction(lines[index]));
        ASSERT_TRUE(report.isAccepted) << Describe(report);
        ASSERT_EQ(session.GetHeadRevision(), index + 1);
        saves.push_back(Saved(session, scratch, "r" + std::to_string(index + 1)));
        digests.push_back(schematic::Digest(session.GetDesignConst()));
    }
    const std::uint64_t head = session.GetHeadRevision(); // 6

    // Back to revision 2: the same bytes and digest, as a new revision.
    const schematic::UndoReport undo = session.UndoTo(2);
    ASSERT_TRUE(undo.isDone) << (undo.refusal ? undo.refusal->message : "");
    EXPECT_EQ(undo.revision, head + 1);
    EXPECT_EQ(Saved(session, scratch, "u2"), saves[2]);
    EXPECT_EQ(schematic::Digest(session.GetDesignConst()), digests[2]);

    // Revision 3's transaction again on revision 2's state: the same pushes, so the same IDs and bytes as
    // revision 3 (B530: the push count comes back with the replay).
    ASSERT_TRUE(session.Apply(Transaction(lines[2])).isAccepted);
    EXPECT_EQ(Saved(session, scratch, "again3"), saves[3]);

    // Back to the start, then to an undo entry's own revision (the plan follows it).
    ASSERT_TRUE(session.UndoTo(0).isDone);
    EXPECT_EQ(Saved(session, scratch, "u0"), saves[0]);
    ASSERT_TRUE(session.UndoTo(head + 1).isDone); // revision 7 is "undo to 2"
    EXPECT_EQ(Saved(session, scratch, "u7"), saves[2]);

    // Refusals make no entry.
    const std::uint64_t before = session.GetHeadRevision();
    const schematic::UndoReport nothing = session.UndoTo(before);
    EXPECT_FALSE(nothing.isDone);
    EXPECT_EQ(nothing.refusal.value_or(schematic::SchErrorInfo{}).code, "NOTHING_TO_UNDO");
    const schematic::UndoReport unknown = session.UndoTo(before + 1);
    EXPECT_EQ(unknown.refusal.value_or(schematic::SchErrorInfo{}).code, "UNKNOWN_REVISION");
    EXPECT_EQ(unknown.revision, before);
    EXPECT_EQ(session.GetHeadRevision(), before);

    // The journal reads back to the same bytes; undo entries carry their target's facts.
    const std::string text = schematic::ToJournalText(session.GetJournalConst());
    auto read = schematic::ReadJournalText(text);
    ASSERT_TRUE(std::holds_alternative<schematic::SchematicJournal>(read)) << std::get<std::string>(read);
    EXPECT_EQ(schematic::ToJournalText(std::get<schematic::SchematicJournal>(read)), text);
    const std::vector<SchematicJournalEntry>& entries = session.GetJournalConst().GetEntriesConst();
    EXPECT_EQ(entries[head].kind, SchematicJournalEntry::Kind::k_UndoTo);
    EXPECT_EQ(entries[head].after, entries[1].after);
}

// B516's note is for sheets read from an older KiCad's file. Sheets the session made itself are ours:
// M8b-T9's live run found "power.kicad_sch was written by KiCad file version 0" on a new schematic's two
// sheets.
TEST(SchematicSessionTest, ANewSchematicsOwnSheetsGetNoOlderFileNote)
{
    SchematicSession session(kicad_sch::MakeNewProjectHeader(TestStamp()));
    const schematic::TransactionReport report = session.Apply(Transaction(Line(
        {R"({"op_id":"a","add_sheet":{"name":"radio"}})", R"({"op_id":"b","add_sheet":{"name":"power"}})"})));
    ASSERT_TRUE(report.isAccepted) << Describe(report);
    std::vector<std::string> notes;
    const std::map<std::string, std::string> files = session.SaveCopyFiles(notes);
    EXPECT_TRUE(files.contains("radio.kicad_sch"));
    EXPECT_TRUE(files.contains("power.kicad_sch"));
    ASSERT_EQ(notes.size(), 1U); // the .kicad_prl note only
    EXPECT_NE(notes.front().find(".kicad_prl"), std::string::npos) << notes.front();
}

TEST(SchematicSessionTest, AnOpenedProjectIsReadOnly)
{
    const DemoProject demo(k_scratchDemo);
    const std::map<std::string, std::string> before = ReadFolder(demo.GetFolderConst());
    const fs::path root = demo.GetFolderConst() / "ecc83-pp.kicad_sch";
    SchematicSession session(kicad_sch::MakeOpenedProjectHeader(root, TestStamp()));
    EXPECT_TRUE(session.IsReadOnly());
    const schematic::TransactionReport report = session.Apply(Transaction(ConnectorFirst()));
    EXPECT_FALSE(report.isAccepted);
    EXPECT_EQ(report.refusal.value_or(schematic::SchErrorInfo{}).code, "READ_ONLY_PROJECT");
    ASSERT_EQ(report.results.size(), 3U);
    EXPECT_EQ(report.results[0].status, schematic::SchOpResult::Status::k_Skipped);
    EXPECT_EQ(session.UndoTo(0).refusal.value_or(schematic::SchErrorInfo{}).code, "READ_ONLY_PROJECT");
    EXPECT_EQ(session.GetHeadRevision(), 0U);
    const schematic::SchematicJournalHeader& header = session.GetJournalConst().GetHeaderConst();
    EXPECT_EQ(header.start.kind, schematic::JournalStart::Kind::k_Opened);
    EXPECT_TRUE(header.start.filesSha256.contains("ecc83-pp.kicad_sch"));
    EXPECT_NO_THROW(static_cast<void>(session.RunErc())); // ERC runs on an opened project
    EXPECT_TRUE(ChangedFiles(before, demo.GetFolderConst()).empty());
}

// B533: a drawing whose wire KiCad's clean-up takes (here a test hook adds a second copy of a stub: KiCad
// removes a wire given twice) is caught after the push and refused with k_Internal naming what changed; the
// session rebuilds its head from the journal, so its schematic is as before, byte for byte.
TEST(SchematicSessionTest, KicadsCleanUpTakingAnItemIsCaughtAndTheHeadRebuilt)
{
    const DemoProject scratch(k_scratchDemo);
    SchematicSession session(kicad_sch::MakeNewProjectHeader(TestStamp()));
    ASSERT_TRUE(session.Apply(Transaction(ConnectorFirst())).isAccepted);
    const std::map<std::string, std::string> before = Saved(session, scratch, "before");

    session.SetEditHookForTest([](std::vector<schematic::DrawEdit>& edits) {
        for (const schematic::DrawEdit& edit : edits) {
            if (edit.action == schematic::DrawEdit::Action::k_Add &&
                edit.item.kind == schematic::DrawnKind::k_Wire) {
                const schematic::DrawEdit copy = edit;
                edits.push_back(copy);
                return;
            }
        }
        ADD_FAILURE() << "the transaction draws no wire";
    });
    try {
        static_cast<void>(session.Apply(Transaction(SmallTransactions()[0])));
        ADD_FAILURE() << "KiCad's clean-up was not caught";
    } catch (const core::EngineException& error) {
        EXPECT_EQ(error.GetCode(), core::ErrorCode::k_Internal);
        EXPECT_NE(std::string(error.what()).find("KiCad's clean-up changed the drawing's push"),
                  std::string::npos)
            << error.what();
        EXPECT_NE(std::string(error.what()).find("SCH_LINE"), std::string::npos) << error.what();
    }
    EXPECT_EQ(session.GetHeadRevision(), 1U);
    EXPECT_EQ(Saved(session, scratch, "after"), before);

    session.SetEditHookForTest({});
    EXPECT_TRUE(session.Apply(Transaction(SmallTransactions()[0])).isAccepted);
}

// A save of the facts that fails after the push stayed (a full disk): the error goes on, and KiCad goes back
// to the journal's head with it, so the two never part.
TEST(SchematicSessionTest, AFailedSaveOfTheFactsLeavesKicadAtTheJournalsHead)
{
    const DemoProject scratch(k_scratchDemo);
    SchematicSession session(kicad_sch::MakeNewProjectHeader(TestStamp()));
    ASSERT_TRUE(session.Apply(Transaction(ConnectorFirst())).isAccepted);
    const std::map<std::string, std::string> before = Saved(session, scratch, "before");
    int saves = 0;
    session.SetSaveHookForTest([&saves] {
        if (saves++ == 0) {
            throw core::EngineException(core::ErrorCode::k_IoError, "the disk is full (a test)");
        }
    });
    EXPECT_THROW(static_cast<void>(session.Apply(Transaction(SmallTransactions()[0]))),
                 core::EngineException);
    EXPECT_FALSE(session.IsBroken());
    EXPECT_EQ(session.GetHeadRevision(), 1U);
    EXPECT_EQ(session.GetJournalConst().GetEntriesConst().size(), 1U);
    EXPECT_EQ(Saved(session, scratch, "after"), before);
    session.SetSaveHookForTest({});
    EXPECT_TRUE(session.Apply(Transaction(SmallTransactions()[0])).isAccepted);
    EXPECT_EQ(session.GetHeadRevision(), 2U);
}

// AnswerRequest (the core of `run`, and of M8b-T8's serve-pipe): a request's own error (here a symbol text
// KiCad can't read, planted by a test hook: found before anything is pushed) is its answer line, and the next
// request runs on the schematic as it was.
TEST(SchematicSessionTest, ARequestsOwnErrorIsItsAnswerAndTheNextOneRuns)
{
    const DemoProject scratch(k_scratchDemo);
    SchematicSession session(kicad_sch::MakeNewProjectHeader(TestStamp()));
    ASSERT_TRUE(session.Apply(Transaction(ConnectorFirst())).isAccepted);
    const std::map<std::string, std::string> before = Saved(session, scratch, "before");
    session.SetEditHookForTest([](std::vector<schematic::DrawEdit>& edits) {
        for (schematic::DrawEdit& edit : edits) {
            if (!edit.symbolText.empty()) {
                edit.symbolText = "(not a symbol";
                return;
            }
        }
    });
    const std::string answer = kicad_sch::AnswerRequest(
        session, 1, schematic::SchematicRequest(Transaction(SmallTransactions()[0])));
    EXPECT_NE(answer.find(R"("accepted":false)"), std::string::npos) << answer;
    EXPECT_NE(answer.find(R"("code":"invalid_argument")"), std::string::npos) << answer;
    EXPECT_NE(answer.find("KiCad can't read a symbol text"), std::string::npos) << answer;
    EXPECT_NE(answer.find(R"("revision":1)"), std::string::npos) << answer;
    EXPECT_FALSE(session.IsBroken());
    EXPECT_EQ(session.GetHeadRevision(), 1U);
    EXPECT_EQ(Saved(session, scratch, "after"), before);

    session.SetEditHookForTest({});
    const std::string next = kicad_sch::AnswerRequest(
        session, 2, schematic::SchematicRequest(Transaction(SmallTransactions()[0])));
    EXPECT_NE(next.find(R"("accepted":true)"), std::string::npos) << next;
    const std::string undo = kicad_sch::AnswerRequest(session, 3, schematic::UndoToRequest{1});
    EXPECT_EQ(undo, R"({"done":true,"request":3,"revision":3,"undo_to":1})");
}

// The worker's `run` on the request file, then `replay` of its journal in a third process: the same journal,
// byte for byte, and the same saved files.
TEST(SchematicSessionTest, RunAndReplayInTwoProcessesGiveTheSameJournalAndBytes)
{
    const DemoProject scratch(k_scratchDemo);
    const fs::path requests =
        fs::path(PERFBOARD_REPO_ROOT) / "tests/integration/requests/schematic/small-undo.jsonl";
    const fs::path journal = scratch.Beside("run.journal");
    ASSERT_EQ(RunWorker({"run", "new", requests.string(), "--journal", journal.string(), "--save-copy",
                         scratch.Beside("A").string()},
                        scratch.Beside("data-run"), scratch.Beside("run.out")),
              0)
        << ReadFile(scratch.Beside("run.out"));
    const std::string out = ReadFile(scratch.Beside("run.out"));
    // 2 refusals: a rename of a net that is not there any more, and an undo past the head.
    EXPECT_NE(out.find(R"("code":"UNKNOWN_NET")"), std::string::npos) << out;
    EXPECT_NE(out.find(R"("code":"UNKNOWN_REVISION")"), std::string::npos) << out;

    auto read = schematic::ReadJournalText(ReadFile(journal));
    ASSERT_TRUE(std::holds_alternative<schematic::SchematicJournal>(read)) << std::get<std::string>(read);
    const schematic::SchematicJournal& made = std::get<schematic::SchematicJournal>(read);
    ASSERT_EQ(made.GetHeadRevision(), 9U) << out;
    // Revision 7 (the connector again, after the undo to 0) is revision 1 again, IDs and bytes too.
    EXPECT_EQ(made.FindFactsPtrConst(7)->sheetsSha256, made.FindFactsPtrConst(1)->sheetsSha256);

    const fs::path again = scratch.Beside("replay.journal");
    ASSERT_EQ(RunWorker({"replay", journal.string(), "--journal", again.string(), "--save-copy",
                         scratch.Beside("B").string()},
                        scratch.Beside("data-replay"), scratch.Beside("replay.out")),
              0)
        << ReadFile(scratch.Beside("replay.out"));
    EXPECT_NE(ReadFile(scratch.Beside("replay.out")).find("replayed: 9 of 9 entries, the same journal"),
              std::string::npos)
        << ReadFile(scratch.Beside("replay.out"));
    EXPECT_EQ(ReadFile(again), ReadFile(journal));
    EXPECT_TRUE(ReadFolder(scratch.Beside("A")) == ReadFolder(scratch.Beside("B")));
}

// A journal changed by hand (one revision's push count) is refused by `replay` with REPLAY_DIFFERS naming
// that revision.
TEST(SchematicSessionTest, ReplayOfAChangedJournalNamesTheFirstRevisionThatDiffers)
{
    const DemoProject scratch(k_scratchDemo);
    SchematicSession session(kicad_sch::MakeNewProjectHeader(TestStamp()));
    for (const std::string& line : SessionLines()) {
        ASSERT_TRUE(session.Apply(Transaction(line)).isAccepted);
    }
    schematic::SchematicJournal changed(session.GetJournalConst().GetHeaderConst());
    for (SchematicJournalEntry entry : session.GetJournalConst().GetEntriesConst()) {
        if (entry.revision == 3) {
            entry.after.pushCount += 1;
        }
        changed.Append(std::move(entry));
    }
    const fs::path journal = scratch.Beside("changed.journal");
    {
        std::ofstream out(journal, std::ios::binary);
        out << schematic::ToJournalText(changed);
    }
    EXPECT_EQ(RunWorker({"replay", journal.string()}, scratch.Beside("data"), scratch.Beside("replay.out")),
              1);
    const std::string out = ReadFile(scratch.Beside("replay.out"));
    EXPECT_NE(
        out.find("error (REPLAY_DIFFERS): revision 3: the push count differs: 4 in the journal, 3 after "
                 "the replay"),
        std::string::npos)
        << out;
    // The journal names another build than this one: a note first, and the refusal names both.
    EXPECT_NE(
        out.find("note: the journal was made by engine test-engine with KiCad test-kicad; this build is"),
        std::string::npos)
        << out;
    EXPECT_NE(out.find("the replay (the journal was made by engine test-engine"), std::string::npos) << out;
}

} // namespace
} // namespace perfboard::test_schematics
