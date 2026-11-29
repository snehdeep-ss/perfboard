// M8b2-T8's measuring mode in the worker's session (point 5 of the task; a test harness and a measurement:
// the engine never tidies by itself, the caller decides): exit check 5's seeded runs on the beacon-like
// design (and its 100 single ops), and the reference designs' own transactions, where a transaction the
// drawing refuses SHEET_FULL is followed by the re-layout op on the page its message names
// (SchematicSession::Layout) and the SAME transaction once more. Every push goes through both guards and the
// proof (accepted: the proof holds), and H1 is counted by KiCad's own boxes after every accepted push (0
// expected). Each seeded run makes an undo to a seeded revision after every 4th accepted transaction, checked
// against that revision's first save, so undos across re-layouts are checked too (none routing again); a
// refused re-layout must leave the head, the journal and the saved bytes as they were. Counts are printed for
// the plan's notes and have no ceilings here (the cures are not a promise); the KiCad-free half of the mode,
// with its ceilings, is StepDrawingPropertyTest's. Also the time of one tidy of recovery_usb (B879, shown).
// The reference designs run when PERFBOARD_SCH_DESIGNS names their folders.

#include "../../unit/schematic/TidyCureSupport.hpp"
#include "../../unit/schematic/TransactionGenerator.hpp"
#include "DemoProject.hpp"
#include "DrawingSupport.hpp"
#include "TidyDrawingSupport.hpp"
#include "perfboard/kicad_sch/SchematicSession.hpp"
#include "perfboard/schematic/Digest.hpp"
#include "perfboard/schematic/WireRouter.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <gtest/gtest.h>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace perfboard::test_schematics {
namespace {

namespace fs = std::filesystem;
using kicad_sch::SchematicSession;
using Clock = std::chrono::steady_clock;

constexpr const char* k_scratchDemo = "ecc83";
constexpr std::uint64_t k_seed = 20261120; // UndoReplayTest's
constexpr std::uint64_t k_undoEvery = 4;

double MsSince(const Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// What a run saw.
struct CureCounts
{
    std::uint64_t accepted = 0;
    std::uint64_t refusedFirst = 0; // SHEET_FULL at the first try
    std::uint64_t cured = 0;
    std::map<std::string, std::uint64_t> stillRefused; // by code and message
    std::map<std::string, std::uint64_t> tidyRefused;  // by code and message
    std::uint64_t undos = 0;
    std::vector<double> tidyMs;
};

std::uint64_t Sum(const std::map<std::string, std::uint64_t>& counts)
{
    std::uint64_t sum = 0;
    for (const auto& [why, count] : counts) {
        sum += count;
    }
    return sum;
}

std::string Why(const schematic::TransactionReport& report)
{
    const schematic::SchErrorInfo refusal = report.refusal.value_or(schematic::SchErrorInfo{});
    return std::format("{}: {}", refusal.code, refusal.message);
}

class CureRun
{
public:
    explicit CureRun(const DemoProject& scratch)
        : m_scratch(scratch), m_session(kicad_sch::MakeNewProjectHeader({"test-engine", "test-kicad"}))
    {
        m_session.SetOverlapCheck(true);
        Record();
    }

    SchematicSession& Get() { return m_session; }
    [[nodiscard]] const CureCounts& GetCountsConst() const { return m_counts; }

    // One transaction line; when the drawing refuses it SHEET_FULL, the page its message names laid out again
    // and the same line once more. Whether it was kept with a change.
    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the line, then where it is, named at every call
    bool Apply(const std::string& line, const std::string& where)
    {
        const std::uint64_t head = m_session.GetHeadRevision();
        const std::size_t entries = m_session.GetJournalConst().GetEntriesConst().size();
        const schematic::TransactionReport report = m_session.Apply(Transaction(line));
        ExpectNoOwnBug(report, where);
        if (report.isAccepted) {
            return Kept(report, head);
        }
        if (report.refusal.value_or(schematic::SchErrorInfo{}).code != "SHEET_FULL") {
            return false; // the planner's refusal: not a valid change
        }
        ++m_counts.refusedFirst;
        const std::optional<std::string> sheet = schematic::test_support::SheetOfRefusal(
            report.refusal.value_or(schematic::SchErrorInfo{}).message);
        EXPECT_TRUE(sheet.has_value()) << where << ": the refusal names no page: " << Why(report);
        const Clock::time_point start = Clock::now();
        const schematic::TransactionReport tidy = m_session.Layout({sheet.value_or("/")});
        m_counts.tidyMs.push_back(MsSince(start));
        ExpectNoOwnBug(tidy, where + " tidy");
        if (!tidy.isAccepted) {
            ++m_counts.tidyRefused[Why(tidy)];
            ExpectUnchanged(head, entries, where + " refused tidy");
            return false;
        }
        EXPECT_EQ(tidy.overlapPairs.value_or(-1), 0) << where << ": H1 pairs by KiCad's boxes after the tidy";
        Record();
        const std::uint64_t tidied = m_session.GetHeadRevision();
        const schematic::TransactionReport retried = m_session.Apply(Transaction(line));
        ExpectNoOwnBug(retried, where + " retried");
        if (!retried.isAccepted) {
            ++m_counts.stillRefused[Why(retried)];
            return false;
        }
        ++m_counts.cured;
        return Kept(retried, tidied);
    }

    // An undo to a seeded revision below the head, checked against that revision's first save.
    void UndoChecked(schematic::test_generator::Generator& generator)
    {
        const std::uint64_t target = generator.Pick(m_session.GetHeadRevision());
        const std::uint64_t routed = schematic::CountRoutedNets();
        const schematic::UndoReport undo = m_session.UndoTo(target);
        ASSERT_TRUE(undo.isDone) << "undo to " << target << ": "
                                 << (undo.refusal ? undo.refusal->message : "");
        EXPECT_EQ(schematic::CountRoutedNets(), routed) << "undo to " << target << " routed again";
        ++m_counts.undos;
        const Snapshot now = Save();
        EXPECT_EQ(now.digest, m_saves.at(target).digest) << "undo to " << target;
        EXPECT_TRUE(now.files == m_saves.at(target).files)
            << "undo to " << target << ": the saved files differ";
        m_saves.emplace(m_session.GetHeadRevision(), now);
    }

    void Print(const std::string& run) const
    {
        std::cout << std::format(
            "M8b2-T8 tidy and retry in the worker, {}: {} accepted, {} refused SHEET_FULL "
            "at the first try, {} tidies refused, {} cured, {} still refused, {} undos "
            "(each the same bytes as its revision's first save); the slowest tidy "
            "{:.0f} ms\n",
            run, m_counts.accepted, m_counts.refusedFirst, Sum(m_counts.tidyRefused), m_counts.cured,
            Sum(m_counts.stillRefused), m_counts.undos, Slowest());
        for (const auto& [why, count] : m_counts.stillRefused) {
            std::cout << std::format("  still refused x{}: {}\n", count, why);
        }
        for (const auto& [why, count] : m_counts.tidyRefused) {
            std::cout << std::format("  tidy refused x{}: {}\n", count, why);
        }
    }

private:
    struct Snapshot
    {
        std::uint64_t digest = 0;
        std::map<std::string, std::string> files;
    };

    // A valid change is refused only for want of room; a refusal of our own bug fails the test.
    static void ExpectNoOwnBug(const schematic::TransactionReport& report, const std::string& where)
    {
        const std::string code = report.refusal ? report.refusal->code : std::string();
        EXPECT_TRUE(code != "INTERNAL" && code != schematic::k_drawingWouldJoinCode &&
                    code != schematic::k_proofFailedCode)
            << where << ": " << Why(report);
    }

    // A refused re-layout changed nothing: the same head, the same journal, the same bytes as the head's
    // save.
    void ExpectUnchanged(const std::uint64_t head, const std::size_t entries, const std::string& where)
    {
        EXPECT_EQ(m_session.GetHeadRevision(), head) << where;
        EXPECT_EQ(m_session.GetJournalConst().GetEntriesConst().size(), entries) << where;
        const Snapshot now = Save();
        EXPECT_EQ(now.digest, m_saves.at(head).digest) << where;
        EXPECT_TRUE(now.files == m_saves.at(head).files) << where << ": the saved files differ";
    }

    bool Kept(const schematic::TransactionReport& report, const std::uint64_t head)
    {
        if (m_session.GetHeadRevision() == head) {
            return false; // accepted with nothing to change
        }
        EXPECT_EQ(report.overlapPairs.value_or(-1), 0) << "H1 pairs by KiCad's boxes";
        ++m_counts.accepted;
        Record();
        return true;
    }

    Snapshot Save()
    {
        const fs::path folder = m_scratch.Beside(std::format("save-{}", ++m_saveCount));
        static_cast<void>(m_session.SaveCopy(folder));
        Snapshot save{schematic::Digest(m_session.GetDesignConst()), ReadFolder(folder)};
        fs::remove_all(folder);
        return save;
    }
    void Record() { m_saves.emplace(m_session.GetHeadRevision(), Save()); }
    [[nodiscard]] double Slowest() const
    {
        double slowest = 0;
        for (const double ms : m_counts.tidyMs) {
            slowest = std::max(slowest, ms);
        }
        return slowest;
    }

    const DemoProject& m_scratch;
    SchematicSession m_session;
    std::map<std::uint64_t, Snapshot> m_saves; // each revision's first save
    std::uint64_t m_saveCount = 0;
    CureCounts m_counts;
};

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

// The beacon's transactions, then generated ones (single ops or exit check 5's) until `accepted` are kept, an
// undo after every 4th while fewer than `undos` were made.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): two counts, named at every call
void RunSeeded(const std::string& name, const std::uint64_t accepted, const std::uint64_t undos,
               const bool isSingleOp)
{
    const DemoProject scratch(k_scratchDemo);
    CureRun run(scratch);
    const std::vector<std::string> lines = TransactionLines(BeaconFolder());
    for (std::size_t index = 0; index < lines.size(); ++index) {
        ASSERT_TRUE(run.Apply(lines[index], std::format("beacon {}", index + 1)));
    }
    schematic::test_generator::Generator generator(k_seed, BeaconSymbolText(lines, "R"),
                                                   BeaconSymbolText(lines, "C"));
    std::uint64_t kept = 0;
    std::uint64_t made = 0;
    std::uint64_t undone = 0;
    while (kept < accepted && made < accepted * 10) {
        ++made;
        const schematic::Design& design = run.Get().GetDesignConst();
        const std::string line = isSingleOp ? generator.NextSingleOp(design) : generator.Next(design);
        if (!run.Apply(line, std::format("generated {}", made))) {
            continue;
        }
        ++kept;
        if (kept % k_undoEvery == 0 && undone < undos) {
            run.UndoChecked(generator);
            ++undone;
        }
    }
    EXPECT_EQ(kept, accepted);
    run.Print(name);
}

TEST(RelayoutCureTest, ThirtySeededTransactionsSevenUndosTidiedAndRetriedOnSheetFull)
{
    RunSeeded("30 seeded, 7 undos", 30, 7, false);
}

TEST(RelayoutCureTest, LongTwoHundredSeededTransactionsFiftyUndosTidiedAndRetriedOnSheetFull)
{
    RunSeeded("200 seeded, 50 undos", 200, 50, false);
}

TEST(RelayoutCureTest, LongAHundredSingleOpsTidiedAndRetriedOnSheetFull)
{
    RunSeeded("100 single ops", 100, 0, true);
}

// The reference designs that refuse one of their own transactions step by step (Battery-Holder, IO,
// multichannel_mixer, chain t7c4) in the measuring mode; and the time of one tidy of every page of
// recovery_usb after its transactions (B879: its at-once layout took 533 ms KiCad-free; shown, not judged).
TEST(RelayoutCureTest, LongTheReferenceDesignsTidiedAndRetriedOnSheetFull)
{
    const char* folder = std::getenv("PERFBOARD_SCH_DESIGNS"); // NOLINT(concurrency-mt-unsafe): one thread
    if (folder == nullptr) {
        GTEST_SKIP() << "PERFBOARD_SCH_DESIGNS is not set: the reference designs are not in the repo";
    }
    for (const char* name : {"Battery-Holder", "IO", "multichannel_mixer", "recovery_usb"}) {
        const fs::path design = fs::path(folder) / name;
        if (!fs::exists(design / "transactions.jsonl")) {
            ADD_FAILURE() << name << ": no design folder in " << folder;
            continue;
        }
        const DemoProject scratch(k_scratchDemo);
        CureRun run(scratch);
        const std::vector<std::string> lines = TransactionLines(design);
        for (std::size_t index = 0; index < lines.size(); ++index) {
            static_cast<void>(run.Apply(lines[index], std::format("{} {}", name, index + 1)));
        }
        run.Print(name);
        const Clock::time_point start = Clock::now();
        const schematic::TransactionReport tidy = run.Get().Layout({});
        std::cout << std::format(
            "M8b2-T8: one tidy of {} (every page; the layout, the push, both guards, the "
            "proof and the facts' save): {:.1f} ms, {}\n",
            name, MsSince(start), tidy.isAccepted ? "accepted" : Why(tidy));
    }
}

} // namespace
} // namespace perfboard::test_schematics
