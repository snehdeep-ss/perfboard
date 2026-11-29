// M8b-T7: the M8b plan's exit check 5 and exit check 7's undo bar, on the beacon-like design
// (tests/schematics/beacon-like/).
//
// Exit check 5: the design drawn from nothing by its own transactions, then seeded transactions made by a
// deterministic generator (adds of resistors and capacitors with the design's own symbol texts, removes,
// connects, renames, no-connect marks; the planner refuses some, and only accepted ones count) with an undo
// to a seeded revision after every 4th: after each undo, the design digest and the saved files' bytes equal
// that revision's first save. Then the journal is replayed in a second process (`perfboard-schematic
// replay`): the same journal, byte for byte, and the same saved files. The full size (200 transactions, 50
// undos) is a long test; the normal run has 30 and 7.
//
// Exit check 7's undo bar and B518 (shown, not judged; a long test): the time of one undo step back from
// revision 200 (a replay of 199 transactions), median of 5, and the heap's growth over 50 undos (mallinfo2).

#include "../../unit/schematic/TransactionGenerator.hpp"
#include "DemoProject.hpp"
#include "DrawingSupport.hpp"
#include "perfboard/kicad_sch/SchematicSession.hpp"
#include "perfboard/schematic/Digest.hpp"
#include "perfboard/schematic/SchematicJournal.hpp"
#include "perfboard/schematic/WireRouter.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <gtest/gtest.h>
#include <iostream>
#include <malloc.h>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace perfboard::test_schematics {
namespace {

namespace fs = std::filesystem;
using kicad_sch::SchematicSession;
using Clock = std::chrono::steady_clock;

constexpr const char* k_scratchDemo = "ecc83";
constexpr std::uint64_t k_seed = 20261120;
constexpr std::uint64_t k_undoEvery = 4; // an undo after every 4th accepted transaction

fs::path BeaconFolder()
{
    return fs::path(PERFBOARD_REPO_ROOT) / "tests/schematics/beacon-like";
}

std::vector<std::string> BeaconLines()
{
    std::ifstream in(BeaconFolder() / "transactions.jsonl", std::ios::binary);
    std::vector<std::string> lines;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.front() != '#') {
            lines.push_back(line);
        }
    }
    return lines;
}

// The first symbol text the beacon's transactions give a part with this prefix ("R", "C").
std::string BeaconSymbolText(const std::vector<std::string>& lines, const std::string& prefix)
{
    for (const std::string& line : lines) {
        for (const schematic::SchOp& op : Transaction(line).ops) {
            const auto* add = std::get_if<schematic::AddSymbol>(&op.kind);
            if (add != nullptr && add->refdesPrefix == prefix && !add->symbolText.empty()) {
                return add->symbolText;
            }
        }
    }
    ADD_FAILURE() << "the beacon-like design has no " << prefix << " symbol text";
    return {};
}

// Seeded transactions on the design as it is: M8b-1's exit check 5 generator, shared with the KiCad-free
// step-by-step test (M8b2-T7).
using Generator = schematic::test_generator::Generator;

// What a revision looked like when it was first made.
struct FirstSave
{
    std::uint64_t digest = 0;
    std::map<std::string, std::string> files;
};

// The heap in use now: malloc's arenas and its mmap'd blocks (glibc).
std::int64_t HeapInUse()
{
    const struct mallinfo2 info = mallinfo2();
    return static_cast<std::int64_t>(info.uordblks + info.hblkhd);
}

double MsSince(const Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

class SessionRun
{
public:
    explicit SessionRun(const DemoProject& scratch)
        : m_scratch(scratch), m_lines(BeaconLines()),
          m_session(kicad_sch::MakeNewProjectHeader({"test-engine", "test-kicad"})),
          m_generator(k_seed, BeaconSymbolText(m_lines, "R"), BeaconSymbolText(m_lines, "C"))
    {
        Record();
    }

    SchematicSession& GetSession() { return m_session; }
    Generator& GetGenerator() { return m_generator; }

    // The beacon-like design from nothing: every transaction accepted.
    void DrawBeacon()
    {
        for (std::size_t index = 0; index < m_lines.size(); ++index) {
            const schematic::TransactionReport report = m_session.Apply(Transaction(m_lines[index]));
            ASSERT_TRUE(report.isAccepted) << "beacon transaction " << index + 1 << ": " << Describe(report);
            Record();
        }
    }

    // One generated transaction (one op alone if `isSingleOp`); whether it was accepted with a change (a new
    // revision).
    bool ApplyGenerated(const bool isSingleOp = false)
    {
        ++m_generated;
        const std::uint64_t head = m_session.GetHeadRevision();
        const schematic::Design& design = m_session.GetDesignConst();
        const std::string line = isSingleOp ? m_generator.NextSingleOp(design) : m_generator.Next(design);
        const schematic::TransactionReport report = m_session.Apply(Transaction(line));
        // M8b2-T7: a change the planner accepts is refused by the drawing only for want of room (SHEET_FULL),
        // never by our own bug.
        const std::string code = report.refusal ? report.refusal->code : std::string();
        EXPECT_TRUE(code != "INTERNAL" && code != schematic::k_drawingWouldJoinCode &&
                    code != schematic::k_proofFailedCode)
            << code << ": " << (report.refusal ? report.refusal->message : std::string()) << "\n"
            << line;
        m_sheetFull += code == "SHEET_FULL" ? 1U : 0U;
        if (!report.isAccepted || m_session.GetHeadRevision() == head) {
            return false;
        }
        ++m_accepted;
        Record();
        return true;
    }

    // An undo to a seeded revision below the head, checked against that revision's first save.
    void UndoChecked()
    {
        const std::uint64_t target = m_generator.Pick(m_session.GetHeadRevision());
        const std::int64_t heapBefore = HeapInUse();
        const Clock::time_point start = Clock::now();
        const std::uint64_t routedBefore = schematic::CountRoutedNets();
        const schematic::UndoReport undo = m_session.UndoTo(target);
        m_slowestUndoMs = std::max(m_slowestUndoMs, MsSince(start));
        // M8b2-T7 (T2.11 T7 rule 8): an undo takes each step's layout from the journal: it routes nothing.
        EXPECT_EQ(schematic::CountRoutedNets(), routedBefore) << "undo to " << target << " routed again";
        m_undoHeapGrowth += HeapInUse() - heapBefore;
        ASSERT_TRUE(undo.isDone) << "undo to " << target << ": "
                                 << (undo.refusal ? undo.refusal->message : std::string());
        ++m_undos;
        const FirstSave& first = m_saves.at(target);
        EXPECT_EQ(schematic::Digest(m_session.GetDesignConst()), first.digest) << "undo to " << target;
        const FirstSave now = Save();
        EXPECT_TRUE(now.files == first.files) << "undo to " << target << ": the saved files differ";
        m_saves.emplace(m_session.GetHeadRevision(), now);
    }

    // Generated transactions until `accepted` are accepted, an undo after every k_undoEvery-th while fewer
    // than `undos` were made.
    void Generate(const std::uint64_t accepted, const std::uint64_t undos)
    {
        while (m_accepted < accepted && m_generated < accepted * 10) {
            if (!ApplyGenerated()) {
                continue;
            }
            if (m_accepted % k_undoEvery == 0 && m_undos < undos) {
                UndoChecked();
            }
        }
        ASSERT_EQ(m_accepted, accepted) << "the generator made too few transactions the planner accepts";
        ASSERT_EQ(m_undos, undos);
        std::cout << std::format(
            "exit check 5: {} generated transactions, {} accepted (with a change), {} refused SHEET_FULL by "
            "the "
            "drawing, {} undos to seeded revisions, each the same digest and bytes as the revision's first "
            "save, none routing again; the slowest undo {:.0f} ms; heap growth over the undo calls {} bytes; "
            "head revision {}\n",
            m_generated, m_accepted, m_sheetFull, m_undos, m_slowestUndoMs, m_undoHeapGrowth,
            m_session.GetHeadRevision());
    }

    // The journal replayed in a second process: the same journal and saved files.
    void ExpectReplayInASecondProcessIsTheSame()
    {
        const fs::path journal = m_scratch.Beside("session.journal");
        {
            std::ofstream out(journal, std::ios::binary);
            out << schematic::ToJournalText(m_session.GetJournalConst());
        }
        static_cast<void>(m_session.SaveCopy(m_scratch.Beside("A")));
        const fs::path again = m_scratch.Beside("replay.journal");
        ASSERT_EQ(RunWorker({"replay", journal.string(), "--journal", again.string(), "--save-copy",
                             m_scratch.Beside("B").string()},
                            m_scratch.Beside("data-replay"), m_scratch.Beside("replay.out")),
                  0)
            << ReadFile(m_scratch.Beside("replay.out"));
        std::cout << "replay in a second process: " << ReadFile(m_scratch.Beside("replay.out"));
        EXPECT_TRUE(ReadFile(again) == ReadFile(journal)) << "the replay's journal differs";
        EXPECT_TRUE(ReadFolder(m_scratch.Beside("A")) == ReadFolder(m_scratch.Beside("B")));
    }

private:
    FirstSave Save()
    {
        const fs::path folder = m_scratch.Beside(std::format("save-{}", ++m_saveCount));
        static_cast<void>(m_session.SaveCopy(folder));
        FirstSave save{schematic::Digest(m_session.GetDesignConst()), ReadFolder(folder)};
        fs::remove_all(folder);
        return save;
    }

    void Record() { m_saves.emplace(m_session.GetHeadRevision(), Save()); }

    const DemoProject& m_scratch;
    std::vector<std::string> m_lines;
    SchematicSession m_session;
    Generator m_generator;
    std::map<std::uint64_t, FirstSave> m_saves; // by revision
    std::uint64_t m_saveCount = 0;
    std::uint64_t m_generated = 0;
    std::uint64_t m_accepted = 0;
    std::uint64_t m_undos = 0;
    std::uint64_t m_sheetFull = 0;
    double m_slowestUndoMs = 0;
    std::int64_t m_undoHeapGrowth = 0;
};

void ExpectExitCheck5(const std::uint64_t transactions, const std::uint64_t undos)
{
    const DemoProject scratch(k_scratchDemo);
    SessionRun run(scratch);
    run.DrawBeacon();
    run.Generate(transactions, undos);
    run.ExpectReplayInASecondProcessIsTheSame();
}

TEST(UndoReplayTest, ThirtySeededTransactionsSevenUndosAndAReplay)
{
    ExpectExitCheck5(30, 7);
}

// The M8b plan's exit check 5 at its full size (a long test).
TEST(UndoReplayTest, LongTwoHundredSeededTransactionsFiftyUndosAndAReplay)
{
    ExpectExitCheck5(200, 50);
}

// Exit check 7's op time (100 single ops with the proof, p99), its undo bar and B518's leak per undo (a long
// test): shown, not judged. Revision 200 is reached
// by the beacon's transactions and generated ones with no undo; then 26 pairs of undos (to 199, then back to
// 200): the first pair warms up, the next 5 undos to 199 give the median, and the heap is read after the
// first pair and after the last (50 undos, at the same state: what grows is what the undos leave behind,
// beside the journal's own 50 new entries, whose bytes are shown too).
TEST(UndoReplayTest, LongMeasureOneStepBackFromRevision200AndTheHeapOver50Undos)
{
    constexpr std::uint64_t k_head = 200;
    constexpr std::size_t k_pairs = 26;
    constexpr std::size_t k_timed = 5;
    const DemoProject scratch(k_scratchDemo);
    SessionRun run(scratch);
    run.DrawBeacon();
    SchematicSession& session = run.GetSession();
    // Exit check 7's "one op with the proof" on the beacon-like design: 100 accepted ops alone (adds and
    // connects), each timed through Apply: plan, draw, push, the proof, and the save that hashes the sheets.
    constexpr std::size_t k_ops = 100;
    std::vector<double> opTimes;
    while (opTimes.size() < k_ops) {
        const Clock::time_point start = Clock::now();
        if (run.ApplyGenerated(/* isSingleOp */ true)) {
            opTimes.push_back(MsSince(start));
        }
    }
    std::ranges::sort(opTimes);
    std::cout << std::format("M8b-T7 measure: one op with the proof and the save, {} accepted ops on the "
                             "beacon-like design (revisions {} to {}): median {:.1f} ms, p99 {:.1f} ms, max "
                             "{:.1f} ms\n",
                             k_ops, session.GetHeadRevision() - k_ops + 1, session.GetHeadRevision(),
                             opTimes[k_ops / 2], opTimes[k_ops - 2], opTimes[k_ops - 1]);
    while (session.GetHeadRevision() < k_head) {
        static_cast<void>(run.ApplyGenerated());
    }
    ASSERT_EQ(session.GetHeadRevision(), k_head);
    std::vector<double> times;
    std::int64_t heapAfterWarmUp = 0;
    std::size_t journalBytesAfterWarmUp = 0;
    for (std::size_t pair = 0; pair < k_pairs; ++pair) {
        const Clock::time_point start = Clock::now();
        ASSERT_TRUE(session.UndoTo(k_head - 1).isDone);
        const double ms = MsSince(start);
        if (pair > 0 && times.size() < k_timed) {
            times.push_back(ms);
        }
        ASSERT_TRUE(session.UndoTo(k_head).isDone);
        if (pair == 0) {
            heapAfterWarmUp = HeapInUse();
            journalBytesAfterWarmUp = schematic::ToJournalText(session.GetJournalConst()).size();
        }
    }
    const std::int64_t growth = HeapInUse() - heapAfterWarmUp;
    const std::size_t journalGrowth =
        schematic::ToJournalText(session.GetJournalConst()).size() - journalBytesAfterWarmUp;
    std::ranges::sort(times);
    std::cout << std::format(
        "M8b-T7 measure: one undo step back from revision {} (a replay of {} "
        "transactions): median of {} = {:.0f} ms (each: {:.0f} {:.0f} {:.0f} {:.0f} {:.0f} "
        "ms)\n",
        k_head, k_head - 1, times.size(), times[times.size() / 2], times[0], times[1], times[2], times[3],
        times[4]);
    std::cout << std::format("M8b-T7 measure: heap growth over {} undos = {} bytes ({} bytes an undo); the "
                             "journal's text grew {} bytes in the same undos\n",
                             (k_pairs - 1) * 2, growth, growth / static_cast<std::int64_t>((k_pairs - 1) * 2),
                             journalGrowth);
}

} // namespace
} // namespace perfboard::test_schematics
