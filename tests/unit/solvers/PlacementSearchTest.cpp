// solvers PlacementSearch (D1-T7), on hand-made boards: each seed's own seed, the winner rule, the same
// result with any thread count, a board too small never called legal, a bad job refused, and (D1c-T4) a gap
// kept between every two parts, each part's gap the job's or its own.

#include "perfboard/solvers/PlacementSearch.hpp"

#include "HandBoards.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/model/Pose.hpp"
#include "perfboard/solvers/Starts.hpp"

#include <algorithm>
#include <cstdint>
#include <gtest/gtest.h>
#include <limits>
#include <optional>
#include <string>
#include <vector>

namespace {

using namespace perfboard;
using solvers::PlacementJob;
using solvers::PlacementSearch;
using solvers::SeedOutcome;
using solvers::test::AddTwoPadPart;
using solvers::test::MmBox;
using solvers::test::Part;

// `count` parts of 2 mm in a chain (each one's right pad on the next one's left pad's net), all at the
// middle of a w x h mm board.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): how many, then the board's size
model::Board Chain(const int count, const double w, const double h)
{
    std::vector<std::string> nets;
    for (int i = 0; i <= count; ++i) {
        nets.push_back("N" + std::to_string(i));
    }
    model::BoardBuilder builder(nets);
    builder.SetOutlineBox(MmBox(0, 0, w, h));
    for (int i = 0; i < count; ++i) {
        static_cast<void>(AddTwoPadPart(builder, Part("R" + std::to_string(i + 1), w / 2, h / 2),
                                        static_cast<std::uint32_t>(i), static_cast<std::uint32_t>(i + 1)));
    }
    return builder.Build();
}

PlacementJob SmallJob(const std::int32_t seeds)
{
    PlacementJob job;
    job.seed = 7;
    job.seeds = seeds;
    job.moves = 20'000;
    return job;
}

SeedOutcome Outcome(const double cost, const bool isLegal)
{
    SeedOutcome outcome;
    outcome.cost = cost;
    outcome.legal.isLegal = isLegal;
    return outcome;
}

TEST(PlacementSearchTest, EachSeedIsTheNextNumberOfSplitMix64FromTheJobsSeed)
{
    // SplitMix64's published numbers from 1234567 (RandomTest).
    EXPECT_EQ(solvers::SeedOf(1234567, 0), 6457827717110365317ULL);
    EXPECT_EQ(solvers::SeedOf(1234567, 1), 3203168211198807973ULL);
    EXPECT_EQ(solvers::SeedOf(1234567, 4), 16408922859458223821ULL);
}

TEST(PlacementSearchTest, TheWinnerIsTheCheapestLegalSeedTiesToTheLowestIndex)
{
    const std::vector<SeedOutcome> mixed{Outcome(5.0, true), Outcome(1.0, false), Outcome(3.0, true),
                                         Outcome(3.0, true)};
    EXPECT_EQ(solvers::PickWinner(mixed), 2U); // not the cheaper illegal one; the tie goes to index 2
    const std::vector<SeedOutcome> noneLegal{Outcome(4.0, false), Outcome(2.0, false), Outcome(2.0, false)};
    EXPECT_EQ(solvers::PickWinner(noneLegal), 1U);
    std::vector<SeedOutcome> skipped{Outcome(0.0, false), Outcome(9.0, false)};
    skipped[0].isSkipped = true; // never ran: loses to any seed that did
    EXPECT_EQ(solvers::PickWinner(skipped), 1U);
}

TEST(PlacementSearchTest, TheResultIsTheSameWithAnyThreadCount)
{
    const model::Board board = Chain(10, 30, 20);
    const PlacementJob job = SmallJob(5);
    const PlacementSearch search(board, job);
    const solvers::Placement start = solvers::AsPlaced(board);
    const solvers::SearchResult one = search.Run(start, 1);
    EXPECT_EQ(one.threads, 1);
    ASSERT_EQ(one.seeds.size(), 5U);
    EXPECT_TRUE(one.isLegal);
    EXPECT_TRUE(one.isRepeatable);
    EXPECT_GT(one.start.overlapPairs, 0); // all piled up at the start
    for (const SeedOutcome& seed : one.seeds) {
        if (seed.legal.isLegal) {
            EXPECT_LE(one.GetWinnerConst().cost, seed.cost);
        }
    }
    EXPECT_NE(one.seeds[0].placement, one.seeds[1].placement); // another seed, another placement
    for (const std::int32_t threads : {2, 5, 0}) {
        const solvers::SearchResult many = search.Run(start, threads);
        EXPECT_EQ(many.winner, one.winner);
        EXPECT_EQ(many.GetWinnerConst().placement, one.GetWinnerConst().placement);
        for (std::size_t i = 0; i < one.seeds.size(); ++i) {
            EXPECT_EQ(many.seeds[i].seed, one.seeds[i].seed);
            EXPECT_EQ(many.seeds[i].terms, one.seeds[i].terms);
        }
    }
    EXPECT_EQ(search.Run(start, 99).threads, 5); // never more threads than seeds
}

TEST(PlacementSearchTest, ABoardTooSmallIsNeverCalledLegal)
{
    const model::Board board = Chain(12, 6, 6); // room for about 4
    const PlacementSearch search(board, SmallJob(3));
    const solvers::SearchResult result = search.Run(solvers::AsPlaced(board), 0);
    EXPECT_FALSE(result.isLegal);
    EXPECT_FALSE(result.GetWinnerConst().legal.illegalParts.empty());
    for (const SeedOutcome& seed : result.seeds) {
        EXPECT_LE(result.GetWinnerConst().cost, seed.cost); // none legal: the cheapest
    }
}

// The smallest room between two parts' courtyards in `placement` (all on one side), in nm: the larger of the
// gaps across and along, or 0 if they meet.
std::int64_t SmallestRoom(const model::Board& board, const solvers::Placement& placement)
{
    std::int64_t smallest = std::numeric_limits<std::int64_t>::max();
    for (std::uint32_t p = 0; p < board.PartCount(); ++p) {
        const model::Box a = model::BoxAt(board.GetLibCourtyard({p}), placement.poses[p]);
        for (std::uint32_t q = p + 1; q < board.PartCount(); ++q) {
            const model::Box b = model::BoxAt(board.GetLibCourtyard({q}), placement.poses[q]);
            const std::int64_t across = std::max(b.min.x - a.max.x, a.min.x - b.max.x).GetValue();
            const std::int64_t along = std::max(b.min.y - a.max.y, a.min.y - b.max.y).GetValue();
            smallest = std::min(smallest, std::max<std::int64_t>({across, along, 0}));
        }
    }
    return smallest;
}

TEST(PlacementSearchTest, AGapIsKeptBetweenEveryTwoParts)
{
    const model::Board board = Chain(6, 30, 20);
    PlacementJob job = SmallJob(3);
    const solvers::SearchResult packed = PlacementSearch(board, job).Run(solvers::AsPlaced(board), 0);
    ASSERT_TRUE(packed.isLegal);
    EXPECT_LT(SmallestRoom(board, packed.GetWinnerConst().placement), 1'000'000); // a chain packs close
    job.gapNm = core::Nm(1'000'000);
    const solvers::SearchResult spaced = PlacementSearch(board, job).Run(solvers::AsPlaced(board), 0);
    ASSERT_TRUE(spaced.isLegal);
    EXPECT_EQ(spaced.GetWinnerConst().terms.overlapPairs, 0);
    EXPECT_EQ(spaced.GetWinnerConst().terms.gapPairs, 0);
    EXPECT_GT(SmallestRoom(board, spaced.GetWinnerConst().placement), 1'000'000); // touching grown boxes meet
}

TEST(PlacementSearchTest, EachPartsGapIsTheJobsOrItsOwn)
{
    PlacementJob job;
    EXPECT_TRUE(solvers::PartGaps(job, 6).empty()); // no gaps: the scorer as before
    job.gapNm = core::Nm(1'000'000);
    job.partGaps = {{model::PartIndex{2}, core::Nm(0)}, {model::PartIndex{4}, core::Nm(2'000'000)}};
    const std::vector<core::Nm> gaps = solvers::PartGaps(job, 6);
    const std::vector<core::Nm> expected{core::Nm(1'000'000), core::Nm(1'000'000), core::Nm(0),
                                         core::Nm(1'000'000), core::Nm(2'000'000), core::Nm(1'000'000)};
    EXPECT_EQ(gaps, expected);
    job.gapNm = core::Nm(0); // only some parts' own
    EXPECT_EQ(solvers::PartGaps(job, 6)[4], core::Nm(2'000'000));
    EXPECT_EQ(solvers::PartGaps(job, 6)[0], core::Nm(0));
}

TEST(PlacementSearchTest, OneDeadlineForTheWholeJobAndSeedsNotStartedAreSkipped)
{
    const model::Board board = Chain(10, 30, 20);
    PlacementJob job = SmallJob(4);
    job.moves = solvers::k_maxMoves; // far more than 50 ms allows
    job.timeBudgetMs = 50;
    const solvers::SearchResult result = PlacementSearch(board, job).Run(solvers::AsPlaced(board), 1);
    EXPECT_FALSE(result.isRepeatable);
    EXPECT_FALSE(result.isCancelled);
    EXPECT_FALSE(result.seeds[0].isSkipped);
    EXPECT_FALSE(result.seeds[0].anneal.isRepeatable);
    EXPECT_LT(result.seeds[0].anneal.tries, solvers::k_maxMoves);
    EXPECT_TRUE(result.seeds[0].legal.isLegal); // stopped annealing, still made legal
    for (std::size_t i = 1; i < result.seeds.size(); ++i) {
        EXPECT_TRUE(result.seeds[i].isSkipped) << i; // one thread: the deadline passed before they started
        EXPECT_EQ(result.seeds[i].anneal.tries, 0);
    }
    EXPECT_EQ(result.winner, 0U);
    EXPECT_TRUE(result.isLegal);
}

TEST(PlacementSearchTest, TheControlCountsEveryTryAndSeedAndKnowsTheBest)
{
    const model::Board board = Chain(10, 30, 20);
    const PlacementJob job = SmallJob(3);
    solvers::SearchControl control;
    const solvers::SearchResult result =
        PlacementSearch(board, job).Run(solvers::AsPlaced(board), 2, &control);
    const solvers::SearchProgress progress = control.GetProgress();
    std::int64_t tries = 0;
    for (const SeedOutcome& seed : result.seeds) {
        tries += seed.anneal.tries;
    }
    EXPECT_EQ(progress.tries, tries);
    EXPECT_EQ(progress.totalTries, 3 * job.moves);
    EXPECT_EQ(progress.seedsDone, 3);
    EXPECT_EQ(progress.seeds, 3);
    ASSERT_TRUE(result.isLegal);
    EXPECT_EQ(progress.bestCost, std::optional(result.GetWinnerConst().cost));
    EXPECT_FALSE(result.isCancelled);
    EXPECT_TRUE(result.isRepeatable);
    // A control that only watches changes nothing.
    EXPECT_EQ(PlacementSearch(board, job).Run(solvers::AsPlaced(board), 2).GetWinnerConst().placement,
              result.GetWinnerConst().placement);
}

TEST(PlacementSearchTest, ACancelStopsEverySeedAndSaysSo)
{
    const model::Board board = Chain(10, 30, 20);
    PlacementJob job = SmallJob(4);
    job.moves = solvers::k_maxMoves;
    solvers::SearchControl control;
    control.Cancel();
    const solvers::SearchResult result =
        PlacementSearch(board, job).Run(solvers::AsPlaced(board), 2, &control);
    EXPECT_TRUE(result.isCancelled);
    EXPECT_FALSE(result.isRepeatable);
    for (const SeedOutcome& seed : result.seeds) {
        EXPECT_TRUE(seed.isSkipped); // cancelled before it started
        EXPECT_FALSE(seed.legal.isLegal);
    }
    EXPECT_EQ(control.GetProgress().seedsDone, 4);
}

TEST(PlacementSearchTest, ABadSeedCountIsRefused)
{
    const model::Board board = Chain(2, 10, 10);
    for (const std::int32_t seeds : {0, -1, solvers::k_maxSeeds + 1}) {
        const PlacementJob job = SmallJob(seeds);
        EXPECT_THROW(PlacementSearch(board, job), core::EngineException);
    }
}

} // namespace
