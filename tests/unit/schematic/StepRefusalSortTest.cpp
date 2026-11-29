// M8b2-T8b, Part 1 of the task: the reference designs' own transactions drawn step by step (KiCad-free, as
// the worker draws them), every SHEET_FULL refusal sorted by what blocks it (RefusalSortSupport.hpp), the
// table printed; the sort must place every refusal, and each "name too long" refusal must say why rule 5b
// left its label (SortProblems). The beacon-like design's seeded runs are sorted in
// StepDrawingPropertyTest. The reference designs are not in the repo: the test runs when
// PERFBOARD_SCH_DESIGNS names their folders (scripts/sch-readability.py prepare), else it is skipped. Long:
// every design drawn.

#include "RefusalSortSupport.hpp"
#include "StepSessionSupport.hpp"

#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <gtest/gtest.h>
#include <iostream>
#include <map>
#include <set>
#include <string>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
namespace fs = std::filesystem;
using test_support::SortedRefusal;
using test_support::StepSession;

// One design's transactions drawn step by step up to its first refusal, which is counted by its sort and
// printed (the transactions after it were made for a design that holds the refused change, so they are not
// drawn: DesignScoreTest's rule too). The refusals: 0 or 1.
std::uint64_t SortDesign(const fs::path& folder, std::map<SortedRefusal, std::uint64_t>& table)
{
    StepSession session;
    std::uint64_t refused = 0;
    for (const std::string& line : test_support::TransactionLines(folder / "transactions.jsonl")) {
        const SchematicLayout before = session.GetLayoutConst();
        const StepSession::Outcome outcome = session.Apply(line);
        if (!outcome.drawn.refusal || outcome.plan.transactionError) {
            continue;
        }
        const SchErrorInfo& refusal = *outcome.drawn.refusal;
        EXPECT_EQ(refusal.code, "SHEET_FULL") << folder.filename() << ": " << refusal.message;
        ++refused;
        const SortedRefusal sorted =
            test_support::SortRefusal(refusal.message, before, outcome.plan.designBefore,
                                      outcome.plan.designAfter, session.TextsWith(outcome.plan));
        ++table[sorted];
        std::cout << std::format("{}: {}: {} [{}; open pin {}; page edge {}; rule 5b {}]\n",
                                 folder.filename().string(), refusal.code, refusal.message, sorted.blocker,
                                 sorted.openPin, sorted.pageEdge, sorted.notMoved);
        break;
    }
    return refused;
}

TEST(StepRefusalSortTest, LongTheReferenceDesignsRefusalsSorted)
{
    const char* folder = std::getenv("PERFBOARD_SCH_DESIGNS"); // NOLINT(concurrency-mt-unsafe): one thread
    if (folder == nullptr) {
        GTEST_SKIP() << "PERFBOARD_SCH_DESIGNS is not set: the reference designs are not in the repo";
    }
    std::set<fs::path> designs;
    for (const fs::directory_entry& entry : fs::directory_iterator(folder)) {
        if (fs::exists(entry.path() / "transactions.jsonl")) {
            designs.insert(entry.path());
        }
    }
    std::map<SortedRefusal, std::uint64_t> table;
    std::uint64_t refused = 0;
    for (const fs::path& design : designs) {
        refused += SortDesign(design, table);
    }
    test_support::PrintRefusalTable(std::cout, "the reference designs' own transactions", table);
    std::cout << std::format("refused: {}\n", refused);
    for (const std::string& problem : test_support::SortProblems(table)) {
        ADD_FAILURE() << problem;
    }
}

} // namespace
