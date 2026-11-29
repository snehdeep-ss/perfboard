// M8b2-T8, the re-layout op in the worker's session (SchematicSession::Layout; the lead's rules: T2.11 T8 of
// docs/plan/milestones/M8b2-readable-drawing.md) on the beacon-like design: a real transaction of the
// drawing. One `layout` entry whose push went through both guards and the proof; the design's digest the
// same; one undo gives back the exact saved bytes of before and routes nothing (T7's rule 8), an undo to it
// the tidy bytes; a replay of the journal lays it out again to the same bytes, in this process and, from a
// `run` file with a layout request, in a second one. A sheet not named stays byte for byte. Its refusals
// change nothing: UNKNOWN_SHEET, READ_ONLY_PROJECT, a planted wrong name (PROOF_FAILED), and KiCad's clean-up
// caught after the push (INTERNAL: the head rebuilt from the journal, B886). A replay of a tampered `layout`
// entry (its layout text, or its sheets) is REPLAY_DIFFERS at its revision. And the time of one tidy (shown,
// B879).

#include "DemoProject.hpp"
#include "DrawingSupport.hpp"
#include "TidyDrawingSupport.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad_sch/SchematicSession.hpp"
#include "perfboard/schematic/Digest.hpp"
#include "perfboard/schematic/SchematicJournal.hpp"
#include "perfboard/schematic/TransactionReport.hpp"
#include "perfboard/schematic/WireRouter.hpp"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <gtest/gtest.h>
#include <iostream>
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

// A new session with the beacon-like design drawn by its own transactions (11, all accepted).
class BeaconSession
{
public:
    explicit BeaconSession(const DemoProject& scratch)
        : m_scratch(scratch), m_session(kicad_sch::MakeNewProjectHeader({"test-engine", "test-kicad"}))
    {
        for (const std::string& line : TransactionLines(BeaconFolder())) {
            const schematic::TransactionReport report = m_session.Apply(Transaction(line));
            EXPECT_TRUE(report.isAccepted) << Describe(report);
        }
    }

    SchematicSession& Get() { return m_session; }

    // The schematic as it is, saved: every file's bytes by name.
    std::map<std::string, std::string> Saved()
    {
        const fs::path folder = m_scratch.Beside(std::format("save-{}", ++m_saves));
        static_cast<void>(m_session.SaveCopy(folder));
        std::map<std::string, std::string> files = ReadFolder(folder);
        fs::remove_all(folder);
        return files;
    }

private:
    const DemoProject& m_scratch;
    SchematicSession m_session;
    std::uint64_t m_saves = 0;
};

TEST(SessionRelayoutTest, AReLayoutIsOneProvedJournalEntryAndOneUndoGivesBackTheExactBytes)
{
    const DemoProject scratch(k_scratchDemo);
    BeaconSession beacon(scratch);
    SchematicSession& session = beacon.Get();
    const std::uint64_t head = session.GetHeadRevision();
    const std::map<std::string, std::string> before = beacon.Saved();
    const std::uint64_t digest = schematic::Digest(session.GetDesignConst());

    const auto start = std::chrono::steady_clock::now();
    const schematic::TransactionReport tidy = session.Layout({});
    const double ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    ASSERT_TRUE(tidy.isAccepted) << Describe(tidy);
    std::cout << std::format("M8b2-T8: one tidy of the beacon-like design (every page; the layout, the push, "
                             "both guards, the proof and the facts' save): {:.1f} ms\n",
                             ms);
    EXPECT_EQ(tidy.revision, head + 1);
    ASSERT_EQ(tidy.results.size(), 1U);
    EXPECT_EQ(tidy.results.front().opId, "layout");
    EXPECT_EQ(tidy.results.front().status, schematic::SchOpResult::Status::k_Ok);
    const SchematicJournalEntry& entry = session.GetJournalConst().GetEntriesConst().back();
    EXPECT_EQ(entry.kind, SchematicJournalEntry::Kind::k_Layout);
    EXPECT_TRUE(entry.sheets.empty());
    EXPECT_EQ(schematic::Digest(session.GetDesignConst()), digest) << "a re-layout changed the design";
    EXPECT_EQ(entry.after.designDigest, session.GetJournalConst().FindFactsPtrConst(head)->designDigest);
    EXPECT_EQ(entry.after.pushCount, session.GetJournalConst().FindFactsPtrConst(head)->pushCount + 1)
        << "a re-layout is one push";
    const std::map<std::string, std::string> tidied = beacon.Saved();
    EXPECT_TRUE(tidied != before) << "the re-layout moved nothing";

    // One undo across it: the exact bytes of before, nothing routed again; an undo to it: the tidy bytes.
    const std::uint64_t routed = schematic::CountRoutedNets();
    ASSERT_TRUE(session.UndoTo(head).isDone);
    EXPECT_EQ(schematic::CountRoutedNets(), routed) << "the undo routed again";
    EXPECT_TRUE(beacon.Saved() == before) << "the undo did not give back the saved bytes of before";
    ASSERT_TRUE(session.UndoTo(head + 1).isDone);
    EXPECT_EQ(schematic::CountRoutedNets(), routed) << "the undo to the re-layout laid it out again";
    EXPECT_TRUE(beacon.Saved() == tidied);
}

TEST(SessionRelayoutTest, ASheetNotNamedStaysByteForByte)
{
    const DemoProject scratch(k_scratchDemo);
    BeaconSession beacon(scratch);
    const std::map<std::string, std::string> before = beacon.Saved();
    const schematic::TransactionReport tidy = beacon.Get().Layout({"radio", "radio"});
    ASSERT_TRUE(tidy.isAccepted) << Describe(tidy);
    EXPECT_EQ(beacon.Get().GetJournalConst().GetEntriesConst().back().sheets,
              std::vector<std::string>{"radio"});
    const std::map<std::string, std::string> after = beacon.Saved();
    ASSERT_EQ(after.size(), before.size());
    bool isRadioChanged = false;
    for (const auto& [name, bytes] : before) {
        if (name == "radio.kicad_sch") {
            isRadioChanged = after.at(name) != bytes;
            continue;
        }
        EXPECT_TRUE(after.at(name) == bytes) << name << " changed, but only sheet radio was named";
    }
    EXPECT_TRUE(isRadioChanged) << "the named sheet did not change";
}

TEST(SessionRelayoutTest, ARefusedReLayoutChangesNothing)
{
    const DemoProject scratch(k_scratchDemo);
    BeaconSession beacon(scratch);
    SchematicSession& session = beacon.Get();
    const std::uint64_t head = session.GetHeadRevision();
    const std::map<std::string, std::string> before = beacon.Saved();

    const schematic::TransactionReport unknown = session.Layout({"no_such_sheet"});
    EXPECT_FALSE(unknown.isAccepted);
    EXPECT_EQ(unknown.refusal.value_or(schematic::SchErrorInfo{}).code, "UNKNOWN_SHEET");
    EXPECT_NE(unknown.refusal.value_or(schematic::SchErrorInfo{}).hint.find(R"("radio")"), std::string::npos);

    // T2.10 rule 3's planted wrong name on the re-layout's push: the proof refuses it, KiCad takes it back.
    std::string net;
    session.SetEditHookForTest([&](std::vector<schematic::DrawEdit>& edits) {
        PlantWrongLocalName(edits, session.GetDesignConst(), net);
    });
    const schematic::TransactionReport wrong = session.Layout({});
    session.SetEditHookForTest({});
    EXPECT_FALSE(wrong.isAccepted);
    EXPECT_EQ(wrong.refusal.value_or(schematic::SchErrorInfo{}).code, schematic::k_proofFailedCode)
        << Describe(wrong);
    EXPECT_FALSE(net.empty());

    EXPECT_EQ(session.GetHeadRevision(), head);
    EXPECT_EQ(session.GetJournalConst().GetEntriesConst().size(), head);
    EXPECT_TRUE(beacon.Saved() == before) << "a refused re-layout changed the schematic";
    EXPECT_TRUE(session.Layout({}).isAccepted); // the same with no mistake is drawn
}

// An opened project takes no re-layout (a session of its own: KiCad holds one project at a time).
TEST(SessionRelayoutTest, AnOpenedProjectTakesNoReLayout)
{
    const DemoProject demo(k_scratchDemo);
    SchematicSession opened(kicad_sch::MakeOpenedProjectHeader(demo.GetFolderConst() / "ecc83-pp.kicad_sch",
                                                               {"test-engine", "test-kicad"}));
    const schematic::TransactionReport readOnly = opened.Layout({});
    EXPECT_FALSE(readOnly.isAccepted);
    EXPECT_EQ(readOnly.refusal.value_or(schematic::SchErrorInfo{}).code, "READ_ONLY_PROJECT");
    ASSERT_EQ(readOnly.results.size(), 1U);
    EXPECT_EQ(readOnly.results.front().status, schematic::SchOpResult::Status::k_Skipped);
    EXPECT_EQ(opened.GetHeadRevision(), 0U);
}

// B886's rest: K8's guard (KiCad's clean-up merging two nets' wires) throws INTERNAL after the push, with
// KiCad's schematic changed; the session rebuilds its head from the journal, so the schematic is as before,
// byte for byte, the session not broken, and the same re-layout with no mistake is drawn.
TEST(SessionRelayoutTest, KicadsCleanUpCaughtAfterTheReLayoutsPushRebuildsTheHead)
{
    const DemoProject scratch(k_scratchDemo);
    BeaconSession beacon(scratch);
    SchematicSession& session = beacon.Get();
    const std::uint64_t head = session.GetHeadRevision();
    const std::map<std::string, std::string> before = beacon.Saved();
    std::vector<std::string> nets;
    session.SetEditHookForTest([&](std::vector<schematic::DrawEdit>& edits) {
        PlantWiresAlongEachOther(edits, session.GetDesignConst(), nets);
    });
    try {
        static_cast<void>(session.Layout({}));
        ADD_FAILURE() << "KiCad's clean-up merged two nets' wires and nothing was said";
    } catch (const core::EngineException& error) {
        EXPECT_EQ(error.GetCode(), core::ErrorCode::k_Internal) << error.what();
    }
    session.SetEditHookForTest({});
    EXPECT_FALSE(session.IsBroken());
    EXPECT_EQ(session.GetHeadRevision(), head);
    EXPECT_TRUE(beacon.Saved() == before) << "the head was not rebuilt";
    EXPECT_TRUE(session.Layout({}).isAccepted);
}

// The worker's `run` with a layout request in its file, then `replay` of its journal in a third process: the
// same journal, byte for byte, and the same saved files.
TEST(SessionRelayoutTest, RunWithALayoutRequestAndItsReplayInASecondProcessGiveTheSameBytes)
{
    const DemoProject scratch(k_scratchDemo);
    const fs::path requests = scratch.Beside("requests.jsonl");
    {
        std::ofstream out(requests, std::ios::binary);
        for (const std::string& line : TransactionLines(BeaconFolder())) {
            out << line << "\n";
        }
        out << R"({"layout": {"sheets": ["radio", "/"]}})" << "\n"
            << R"({"layout": {"sheets": ["nope"]}})" << "\n"
            << R"({"undo_to": 11})" << "\n"
            << R"({"layout": {}})" << "\n";
    }
    const fs::path journal = scratch.Beside("run.journal");
    ASSERT_EQ(RunWorker({"run", "new", requests.string(), "--journal", journal.string(), "--save-copy",
                         scratch.Beside("A").string()},
                        scratch.Beside("data-run"), scratch.Beside("run.out")),
              0)
        << ReadFile(scratch.Beside("run.out"));
    const std::string out = ReadFile(scratch.Beside("run.out"));
    EXPECT_NE(out.find(R"("op_id":"layout")"), std::string::npos) << out;
    EXPECT_NE(out.find(R"("code":"UNKNOWN_SHEET")"), std::string::npos) << out;
    const fs::path again = scratch.Beside("replay.journal");
    ASSERT_EQ(RunWorker({"replay", journal.string(), "--journal", again.string(), "--save-copy",
                         scratch.Beside("B").string()},
                        scratch.Beside("data-replay"), scratch.Beside("replay.out")),
              0)
        << ReadFile(scratch.Beside("replay.out"));
    EXPECT_NE(ReadFile(scratch.Beside("replay.out")).find("replayed: 14 of 14 entries, the same journal"),
              std::string::npos)
        << ReadFile(scratch.Beside("replay.out"));
    EXPECT_EQ(ReadFile(again), ReadFile(journal));
    EXPECT_TRUE(ReadFolder(scratch.Beside("A")) == ReadFolder(scratch.Beside("B")));
}

// A journal's text with its last entry (the re-layout) changed by `change`, each other line as it was.
std::string WithLastEntryChanged(const schematic::SchematicJournal& journal,
                                 const std::function<void(SchematicJournalEntry&)>& change)
{
    schematic::SchematicJournal tampered(journal.GetHeaderConst());
    for (SchematicJournalEntry entry : journal.GetEntriesConst()) {
        if (entry.revision == journal.GetHeadRevision()) {
            change(entry);
        }
        tampered.Append(std::move(entry));
    }
    return schematic::ToJournalText(tampered);
}

// A replay of a tampered `layout` entry fails loudly, REPLAY_DIFFERS naming its revision: its layout text
// taken from the entry before it (a real drawing that reads, but not this re-layout's), or its sheets swapped
// for another real sheet. Each replay in a process of its own (KiCad holds one project at a time).
TEST(SessionRelayoutTest, AReplayOfATamperedLayoutEntryDiffersAtItsRevision)
{
    const DemoProject scratch(k_scratchDemo);
    const fs::path requests = scratch.Beside("requests.jsonl");
    {
        std::ofstream out(requests, std::ios::binary);
        for (const std::string& line : TransactionLines(BeaconFolder())) {
            out << line << "\n";
        }
        out << R"({"layout": {"sheets": ["radio"]}})" << "\n";
    }
    const fs::path made = scratch.Beside("run.journal");
    ASSERT_EQ(RunWorker({"run", "new", requests.string(), "--journal", made.string()},
                        scratch.Beside("data-run"), scratch.Beside("run.out")),
              0)
        << ReadFile(scratch.Beside("run.out"));
    schematic::JournalRead read = schematic::ReadJournalText(ReadFile(made));
    const auto* journal = std::get_if<schematic::SchematicJournal>(&read);
    ASSERT_NE(journal, nullptr) << "the run's journal does not read";
    const std::uint64_t head = journal->GetHeadRevision();
    ASSERT_GE(head, 2U);
    ASSERT_EQ(journal->GetEntriesConst().back().kind, SchematicJournalEntry::Kind::k_Layout);
    const std::string layoutBefore = journal->GetEntriesConst()[head - 2].after.layoutText;

    const std::vector<std::pair<std::string, std::string>> cases{
        {"layout",
         WithLastEntryChanged(*journal,
                              [&](SchematicJournalEntry& entry) { entry.after.layoutText = layoutBefore; })},
        {"sheets",
         WithLastEntryChanged(*journal, [](SchematicJournalEntry& entry) { entry.sheets = {"power"}; })},
    };
    for (const auto& [name, text] : cases) {
        const fs::path tampered = scratch.Beside(name + ".journal");
        {
            std::ofstream out(tampered, std::ios::binary);
            out << text;
        }
        const fs::path output = scratch.Beside(name + ".out");
        EXPECT_EQ(RunWorker({"replay", tampered.string()}, scratch.Beside("data-" + name), output), 1)
            << name << ": " << ReadFile(output);
        EXPECT_NE(ReadFile(output).find(std::format("error (REPLAY_DIFFERS): revision {}:", head)),
                  std::string::npos)
            << name << ": " << ReadFile(output);
    }
}

} // namespace
} // namespace perfboard::test_schematics
