// M8b2-T7's row, KiCad-free (T2.11 T7): the beacon-like design drawn from nothing by its own transactions,
// then seeded transactions by M8b-1's exit check 5 generator (TransactionGenerator.hpp) with a step back to a
// seeded revision after every 4th accepted one (as an undo does: the session goes on from that revision's
// design and layout). On every accepted transaction: no old part moves or turns, and every item of an
// unchanged net stays byte for byte (promise 1); the drawing is legal on every page (promise 2: 0 CheckLayout
// findings, 0 H1 overlaps, 0 problems of the KiCad-like joins); the drawing refuses a change the planner
// accepted only with SHEET_FULL (promise 3, and it then changes nothing). The whole run twice gives the same
// layout text at every step (promise 4). The full size (200 transactions, 50 steps back) is a long test.
// The KiCad half (undo exact, the replay in a second process, the proof) is UndoReplayTest's (build machine).
//
// M8b2-T8's measuring mode (point 5 of the task; a test harness and a measurement: the engine never tidies by
// itself): the same runs, but when the drawing refuses a transaction SHEET_FULL, the page its message names
// is laid out again by the re-layout op (RelayoutSheets) and the SAME transaction is tried once more. The
// tidy is one revision, as the worker journals it, so the run goes on from the tidied sheet. Each tidied
// drawing must be legal (0 CheckLayout findings, 0 H1 pairs, 0 problems of the KiCad-like joins: KiCad's
// netlist is the worker's half, RelayoutCureTest); the retried transaction meets every check of a kept one.
//
// M8b2-T8c's fair run (B914; StepFairRunSupport.hpp): the same runs, but a change the drawing refuses is
// counted, then applied anyway with the pages it touches laid out at once, so the design's path does not
// depend on the step's rules. Each fair run's totals and the digest of its design's path are pinned: a build
// that changes them meets other changes, and its refusals can't be ranked against these.

#include "StepRunSupport.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <gtest/gtest.h>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::OnSheetFull;
using test_support::RunFacts;
using test_support::StepRun;

// The ceilings on the drawing's SHEET_FULL refusals of valid changes, as measured after M8b2-T8b's fix round
// (2026-11-28, every one a named case, none INTERNAL; after M8b2-T7's review they were 14, 103 and 17; after
// T8b's first build, whose step 3 reached no place, 9, 50 and 11): a run that refuses more has got worse
// (B894). A run goes its own way once one change is drawn otherwise, so the 200-run's count rose with step 3
// working while the other two fell (the plan's "M8b2-T8b notes"). Since M8b2-T8c's rule 5c and B913
// (2026-11-28): 4, 36 and 1 (were 8, 64 and 4; with rule 5c alone the 200-run refused 25: B913 sent it its
// own way, while the fair run, which ranks the two, is 32 with and without it; the plan's "M8b2-T8c notes").
// Since M8b2-T8d's rule 5d (power symbols and fields placed again): 4, 19 and 1. Since M8b2-T8f's rule 5e (a
// lane's label teed off its lane): 4, 20 and 1. The 200-run went its own way (337 changes generated, not 333;
// with rule 5e off it is 19 of 333 again), while the fair run, which ranks, fell from 27 to 24.
constexpr std::uint64_t k_maxRefusedOfThirty = 4;
constexpr std::uint64_t k_maxRefusedOfTwoHundred = 20;
constexpr std::uint64_t k_maxRefusedOfHundredSingleOps = 1;

// M8b2-T8b's Part 1: every first-try refusal of the run sorted by what blocks it. The sort must place every
// refusal (no row "other"), and every "name too long" refusal must say why rule 5b left its label.
void PrintSorted(const std::string& run, const RunFacts& facts)
{
    test_support::PrintRefusalTable(std::cout, run, facts.sorted);
    for (const std::string& problem : test_support::SortProblems(facts.sorted)) {
        ADD_FAILURE() << run << ": " << problem;
    }
}

// M8b2-T8c: how many accepted changes used T2.11 rule 5c, and for each part side drawn again how many labels
// it drew again and how many of them now stand elsewhere (median, max).
void PrintSides(const std::string& run, const RunFacts& facts)
{
    std::cout << std::format(
        "M8b2-T8c B913, {}: {} labels drawn by an accepted step run back toward their part\n", run,
        facts.labelsTowardPart);
    const auto median = [](std::vector<std::int32_t> counts) {
        std::ranges::sort(counts);
        return counts.empty() ? 0 : counts[counts.size() / 2];
    };
    const auto most = [](const std::vector<std::int32_t>& counts) {
        return counts.empty() ? 0 : std::ranges::max(counts);
    };
    std::cout << std::format(
        "M8b2-T8c rule 5c, {}: {} accepted changes drew a part's side again ({} sides); "
        "labels drawn again a side median {}, max {}; of them elsewhere median {}, max {}\n",
        run, facts.sidesUsed, facts.sideLabels.size(), median(facts.sideLabels), most(facts.sideLabels),
        median(facts.sideMoved), most(facts.sideMoved));
    std::cout << std::format("M8b2-T8f rule 5e, {}: {} labels teed off their own lane or wire\n", run,
                             facts.teesUsed);
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): three counts, named at every call
void ExpectRowHolds(const std::uint64_t transactions, const std::uint64_t stepsBack,
                    const std::uint64_t maxRefused)
{
    StepRun first;
    first.DrawBeacon();
    first.Generate(transactions, stepsBack);
    StepRun second;
    second.DrawBeacon();
    second.Generate(transactions, stepsBack);
    const RunFacts& facts = first.GetFactsConst();
    EXPECT_TRUE(facts.layoutTexts == second.GetFactsConst().layoutTexts) << "two runs drew differently";
    std::vector<double> times = facts.opMs;
    std::ranges::sort(times);
    std::cout << std::format(
        "M8b2-T7 step by step: {} generated transactions, {} accepted, {} refused by the "
        "planner, {} refused SHEET_FULL by the drawing, {} steps back; plan and draw "
        "median {:.1f} ms, p99 {:.1f} ms, max {:.1f} ms (KiCad-free, this machine)\n",
        facts.generated, facts.accepted, facts.planRefused, facts.sheetFull, facts.stepsBack,
        times.empty() ? 0.0 : times[times.size() / 2], times.empty() ? 0.0 : times[(times.size() * 99) / 100],
        times.empty() ? 0.0 : times.back());
    std::vector<double> refusedTimes = facts.refusedMs;
    std::ranges::sort(refusedTimes);
    std::cout << std::format("  a refused one's plan and draw: median {:.1f} ms, p99 {:.1f} ms\n",
                             refusedTimes.empty() ? 0.0 : refusedTimes[refusedTimes.size() / 2],
                             refusedTimes.empty() ? 0.0 : refusedTimes[(refusedTimes.size() * 99) / 100]);
    EXPECT_LE(facts.sheetFull, maxRefused) << "the drawing refuses more valid changes than it did (B894)";
    for (const auto& [why, count] : facts.refusedByCase) {
        std::cout << std::format("  refused x{}: {}\n", count, why);
    }
    for (const auto& [why, count] : facts.refusedWhy) {
        std::cout << std::format("  refused x{}: {}\n", count, why);
    }
    PrintSorted(std::format("{} seeded, {} steps back", transactions, stepsBack), facts);
    PrintSides(std::format("{} seeded, {} steps back", transactions, stepsBack), facts);
}

std::uint64_t Sum(const std::map<std::string, std::uint64_t>& counts)
{
    std::uint64_t sum = 0;
    for (const auto& [why, count] : counts) {
        sum += count;
    }
    return sum;
}

// M8b2-T8c's fair run: what every build of the step must meet (the same changes generated and accepted, the
// same design's path), and the ceiling on the step's refusals, as measured on the line's `66f8525` (before
// rule 5c): the 30-run 5 refused of 30 accepted (49 generated), the 200-run 38 of 200 (301), the single ops 2
// of 46 (140 generated, 45 left out: the at-once layout refuses the root page once its loose row passes 26
// parts, B903). Only the ceilings may change with a step rule; the rest is the run itself (B917). With rule
// 5c (M8b2-T8c): 4, 32 and 1. With rule 5d (M8b2-T8d): 4, 27 and 1. With rule 5e (M8b2-T8f): 4, 24 and 0, on
// the same paths (each run's digest unchanged: what is kept reads the planner and the at-once layout only).
struct FairRun
{
    std::uint64_t generated = 0;
    std::uint64_t accepted = 0;
    std::uint64_t designPath = 0;
    std::uint64_t maxRefused = 0;
};
constexpr FairRun k_fairOfThirty{49, 30, 0xed9be536c9f4783dULL, 4};
constexpr FairRun k_fairOfTwoHundred{301, 200, 0x21fb5f718357c7cdULL, 24};
constexpr FairRun k_fairOfHundredSingleOps{140, 46, 0x2d4dff96a1b2fa6cULL, 0};

// The value at `percent` of the sorted times (100: the largest); 0 for none.
double Percentile(std::vector<double> times, const std::size_t percent)
{
    std::ranges::sort(times);
    return times.empty() ? 0.0 : times[std::min(times.size() - 1, (times.size() * percent) / 100)];
}

void ExpectFairRunHolds(const std::string& run, const RunFacts& facts, const FairRun& expected)
{
    std::cout << std::format(
        "M8b2-T8c fair run, {}: {} generated, {} refused by the planner, {} left out (the at-once layout "
        "refused them; the step had refused {}), {} accepted: {} drawn step by step, {} refused by the step "
        "and laid out at once; the design's path {:#018x}; an accepted change's plan and draw median {:.1f} "
        "ms, p99 {:.1f} ms, max {:.1f} ms; a refused one's median {:.1f} ms, p99 {:.1f} ms; the test's "
        "at-once layout median {:.1f} ms (KiCad-free, this machine)\n",
        run, facts.generated, facts.planRefused, Sum(facts.atOnceRefusedWhy), facts.leftOutRefusedByStep,
        facts.accepted, facts.accepted - facts.laidOutAtOnce, facts.laidOutAtOnce, facts.designPath,
        Percentile(facts.opMs, 50), Percentile(facts.opMs, 99), Percentile(facts.opMs, 100),
        Percentile(facts.refusedMs, 50), Percentile(facts.refusedMs, 99), Percentile(facts.atOnceMs, 50));
    for (const auto& [why, count] : facts.atOnceRefusedWhy) {
        std::cout << std::format("  left out x{}: {}\n", count, why);
    }
    for (const auto& [why, count] : facts.refusedWhy) {
        std::cout << std::format("  refused x{}: {}\n", count, why);
    }
    PrintSorted(std::format("fair run, {}", run), facts);
    PrintSides(std::format("fair run, {}", run), facts);
    test_support::PrintMoves(std::cout, std::format("fair run, {}", run), facts.moved);
    EXPECT_EQ(facts.generated, expected.generated) << "the fair run met other changes";
    EXPECT_EQ(facts.accepted, expected.accepted);
    EXPECT_EQ(facts.designPath, expected.designPath) << "the fair run's design took another path";
    EXPECT_EQ(Sum(facts.refusedByCase), facts.laidOutAtOnce + facts.leftOutRefusedByStep)
        << "every refusal (SHEET_FULL or any other) is laid out at once or left out";
    EXPECT_LE(Sum(facts.refusedByCase), expected.maxRefused)
        << "the step refuses more of the fair run than measured";
}

TEST(StepDrawingPropertyTest, ThirtySeededTransactionsFairRun)
{
    StepRun first(OnSheetFull::k_LayOutAtOnce);
    first.DrawBeacon();
    first.Generate(30, 7);
    StepRun second(OnSheetFull::k_LayOutAtOnce);
    second.DrawBeacon();
    second.Generate(30, 7);
    EXPECT_TRUE(first.GetFactsConst().layoutTexts == second.GetFactsConst().layoutTexts)
        << "two runs drew differently";
    ExpectFairRunHolds("30 seeded, 7 steps back", first.GetFactsConst(), k_fairOfThirty);
}

TEST(StepDrawingPropertyTest, LongTwoHundredSeededTransactionsFairRun)
{
    StepRun run(OnSheetFull::k_LayOutAtOnce);
    run.DrawBeacon();
    run.Generate(200, 50);
    ExpectFairRunHolds("200 seeded, 50 steps back", run.GetFactsConst(), k_fairOfTwoHundred);
}

TEST(StepDrawingPropertyTest, LongAHundredSingleOpsFairRun)
{
    StepRun run(OnSheetFull::k_LayOutAtOnce);
    run.DrawBeacon();
    run.GenerateSingleOps(100, k_fairOfHundredSingleOps.generated);
    ExpectFairRunHolds("100 single ops", run.GetFactsConst(), k_fairOfHundredSingleOps);
}

TEST(StepDrawingPropertyTest, ThirtySeededTransactionsSevenStepsBack)
{
    ExpectRowHolds(30, 7, k_maxRefusedOfThirty);
}

// UndoReplayTest's 100 single ops (parts added with no net, then pins joined one at a time): the same
// promises.
TEST(StepDrawingPropertyTest, LongAHundredSingleOps)
{
    StepRun run;
    run.DrawBeacon();
    run.GenerateSingleOps(100);
    std::cout << std::format("M8b2-T7 single ops: {} generated, {} accepted, {} refused SHEET_FULL\n",
                             run.GetFactsConst().generated, run.GetFactsConst().accepted,
                             run.GetFactsConst().sheetFull);
    EXPECT_LE(run.GetFactsConst().sheetFull, k_maxRefusedOfHundredSingleOps)
        << "the drawing refuses more valid changes than it did (B894)";
    for (const auto& [why, count] : run.GetFactsConst().refusedByCase) {
        std::cout << std::format("  refused x{}: {}\n", count, why);
    }
    for (const auto& [why, count] : run.GetFactsConst().refusedWhy) {
        std::cout << std::format("  refused x{}: {}\n", count, why);
    }
    PrintSorted("100 single ops", run.GetFactsConst());
    PrintSides("100 single ops", run.GetFactsConst());
}

TEST(StepDrawingPropertyTest, LongTwoHundredSeededTransactionsFiftyStepsBack)
{
    ExpectRowHolds(200, 50, k_maxRefusedOfTwoHundred);
}

// M8b2-T8's measuring mode: what one tidy and one retry cure. The ceilings are the measured numbers (since
// M8b2-T8b's fix round, 2026-11-28, the plan's "M8b2-T8b notes"): a run whose retries are refused more often,
// or whose tidies are refused more often, has got worse. Measured: the 30-run 8 SHEET_FULL at the first try,
// 1 cured, 7 still refused; the 200-run 48, 6 cured, 42 still refused; the 100 single ops 3, no tidy refused,
// 3 retried, 0 cured, 3 still refused. (At M8b2-T8: 7, 73 and 4 still refused; at T8b's first build 8, 38
// and 3, with 6 tidies of the single ops refused, B903; a run goes its own way once a change is drawn
// otherwise.) Since M8b2-T8c's rule 5c: 6 at the first try, 1 cured, 5 still refused; 32, 7, 25; 3, 1, 2.
// Since M8b2-T8d's rule 5d: 5, 1, 4; 22, 5, 17; 3, 1, 2. Since M8b2-T8f's rule 5e: 5, 1, 4; 26, 4, 22; 3, 1,
// 2: the 200-run goes its own way once rule 5e draws a change the tidy would have drawn (with rule 5e off it
// is 22, 5, 17 again); the fair runs rank, and they fell. A tidy sizes every room for the names the sheet has
// now, so a change that needs more (a net made to cross sheets: a global label beside an old local one) meets
// the same refusal once more. The counts are ceilings only, with no floor on what is cured: the re-layout is
// not a promise (the hints say it rarely makes room, the lead's words of 2026-11-28), so a run that cures
// fewer is no fault, while more refusals than measured is.
struct CureCeilings
{
    std::uint64_t stillRefused = 0;
    std::uint64_t tidiesRefused = 0;
};
constexpr CureCeilings k_cureOfThirty{4, 0};
constexpr CureCeilings k_cureOfTwoHundred{22, 0};
constexpr CureCeilings k_cureOfHundredSingleOps{2, 0};

void ExpectCureHolds(const std::string& run, const RunFacts& facts, const CureCeilings& ceilings)
{
    std::vector<double> times = facts.tidyMs;
    std::ranges::sort(times);
    std::cout << std::format(
        "M8b2-T8 tidy and retry, {}: {} accepted, {} refused SHEET_FULL at the first try, {} tidies ({} "
        "refused), "
        "{} retried, {} cured, {} still refused; a tidy median {:.1f} ms, max {:.1f} ms (KiCad-free, this "
        "machine)\n",
        run, facts.accepted, facts.sheetFull, facts.tidies, Sum(facts.tidyRefusedWhy), facts.retried,
        facts.cured, Sum(facts.stillRefusedWhy), times.empty() ? 0.0 : times[times.size() / 2],
        times.empty() ? 0.0 : times.back());
    for (const auto& [why, count] : facts.stillRefusedWhy) {
        std::cout << std::format("  still refused x{}: {}\n", count, why);
    }
    for (const auto& [why, count] : facts.tidyRefusedWhy) {
        std::cout << std::format("  tidy refused x{}: {}\n", count, why);
    }
    EXPECT_EQ(facts.tidies, facts.sheetFull) << "every SHEET_FULL is tidied once";
    EXPECT_EQ(facts.retried + Sum(facts.tidyRefusedWhy), facts.tidies);
    EXPECT_EQ(facts.cured + Sum(facts.stillRefusedWhy), facts.retried);
    EXPECT_LE(Sum(facts.stillRefusedWhy), ceilings.stillRefused) << "more retries refused than measured";
    EXPECT_LE(Sum(facts.tidyRefusedWhy), ceilings.tidiesRefused) << "more tidies refused than measured";
}

TEST(StepDrawingPropertyTest, ThirtySeededTransactionsTidiedAndRetriedOnSheetFull)
{
    StepRun first(OnSheetFull::k_TidyAndRetry);
    first.DrawBeacon();
    first.Generate(30, 7);
    StepRun second(OnSheetFull::k_TidyAndRetry);
    second.DrawBeacon();
    second.Generate(30, 7);
    EXPECT_TRUE(first.GetFactsConst().layoutTexts == second.GetFactsConst().layoutTexts)
        << "two runs drew differently";
    ExpectCureHolds("30 seeded, 7 steps back", first.GetFactsConst(), k_cureOfThirty);
}

TEST(StepDrawingPropertyTest, LongAHundredSingleOpsTidiedAndRetriedOnSheetFull)
{
    StepRun run(OnSheetFull::k_TidyAndRetry);
    run.DrawBeacon();
    run.GenerateSingleOps(100);
    ExpectCureHolds("100 single ops", run.GetFactsConst(), k_cureOfHundredSingleOps);
}

TEST(StepDrawingPropertyTest, LongTwoHundredSeededTransactionsTidiedAndRetriedOnSheetFull)
{
    StepRun run(OnSheetFull::k_TidyAndRetry);
    run.DrawBeacon();
    run.Generate(200, 50);
    ExpectCureHolds("200 seeded, 50 steps back", run.GetFactsConst(), k_cureOfTwoHundred);
}

} // namespace
