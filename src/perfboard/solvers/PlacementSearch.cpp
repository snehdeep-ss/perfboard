#include "perfboard/solvers/PlacementSearch.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/solvers/EdgeRules.hpp"
#include "perfboard/solvers/Random.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <exception>
#include <optional>
#include <thread>

namespace perfboard::solvers {

namespace {

using Clock = std::chrono::steady_clock;

FixedParts CheckedFixedParts(const model::Board& board, const PlacementJob& job)
{
    CheckJob(board, job);
    return {board, job};
}

// `wanted` (0: the machine's count), at least 1 and at most `seeds`.
std::int32_t ThreadCount(const std::int32_t wanted, const std::int32_t seeds)
{
    const auto machine = static_cast<std::int32_t>(std::max(1U, std::thread::hardware_concurrency()));
    return std::clamp(wanted == 0 ? machine : wanted, 1, seeds);
}

// A seed the job never started (cancelled, or past its deadline).
SeedOutcome SkippedSeed(const std::uint64_t seed, const Placement& start, SearchControl& control)
{
    SeedOutcome outcome;
    outcome.seed = seed;
    outcome.placement = start;
    outcome.isSkipped = true;
    outcome.anneal.isRepeatable = false;
    control.FinishSeed(0.0, false);
    return outcome;
}

bool IsBetter(const SeedOutcome& a, const SeedOutcome& b) noexcept
{
    if (a.isSkipped != b.isSkipped) {
        return !a.isSkipped;
    }
    if (a.legal.isLegal != b.legal.isLegal) {
        return a.legal.isLegal;
    }
    return a.cost < b.cost;
}

} // namespace

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the job's seed, then the seed's index, as everywhere
std::uint64_t SeedOf(const std::uint64_t jobSeed, const std::int32_t index) noexcept
{
    PB_PRECONDITION(index >= 0, "SeedOf: a negative seed index");
    std::uint64_t state = jobSeed;
    std::uint64_t seed = SplitMix64(state);
    for (std::int32_t i = 0; i < index; ++i) {
        seed = SplitMix64(state);
    }
    return seed;
}

std::size_t PickWinner(const std::span<const SeedOutcome> seeds) noexcept
{
    PB_PRECONDITION(!seeds.empty(), "PickWinner: no seeds");
    std::size_t best = 0;
    for (std::size_t i = 1; i < seeds.size(); ++i) {
        if (IsBetter(seeds[i], seeds[best])) { // strictly better: a tie keeps the lower index
            best = i;
        }
    }
    return best;
}

PlacementSearch::PlacementSearch(const model::Board& board, const PlacementJob& job)
    : m_board(&board), m_job(job), m_fixed(CheckedFixedParts(board, job)),
      m_gapsNm(PartGaps(job, board.PartCount()))
{
}

SeedOutcome PlacementSearch::RunSeed(const std::uint64_t seed, const Placement& start,
                                     SearchControl& control) const
{
    PlacementJob seedJob = m_job;
    seedJob.seed = seed;
    SeedOutcome outcome;
    outcome.seed = seed;
    outcome.placement = start;
    model::Scorer scorer(*m_board, m_job.edgeRules, m_job.padPairs, m_gapsNm);
    static_cast<void>(scorer.ScoreCandidate(outcome.placement.poses, outcome.placement.sides));
    StartOnEdges(scorer, outcome.placement, seedJob);
    Annealer annealer(*m_board, seedJob, m_fixed);
    outcome.anneal = annealer.Run(scorer, outcome.placement, &control);
    outcome.annealed = scorer.GetTermsConst();
    if (!control.IsCancelled()) { // a cancelled job commits nothing: no need to make it legal
        const Clock::time_point legaliseStart = Clock::now();
        Legaliser legaliser(*m_board, seedJob, m_fixed);
        outcome.legal = legaliser.Run(scorer, outcome.placement);
        outcome.legaliseSeconds = std::chrono::duration<double>(Clock::now() - legaliseStart).count();
    }
    outcome.terms = scorer.GetTermsConst();
    outcome.cost = model::Combine(outcome.terms, m_job.weights);
    control.FinishSeed(outcome.cost, outcome.legal.isLegal);
    return outcome;
}

SearchResult PlacementSearch::Run(const Placement& start, const std::int32_t threads,
                                  SearchControl* control) const
{
    PB_PRECONDITION(start.poses.size() == m_board->PartCount() && start.sides.size() == m_board->PartCount(),
                    "PlacementSearch::Run: the start needs one pose and one side per part");
    PB_PRECONDITION(threads >= 0, "PlacementSearch::Run: a negative thread count");
    SearchResult result;
    {
        model::Scorer scorer(*m_board, m_job.edgeRules, m_job.padPairs, m_gapsNm);
        result.start = scorer.ScoreCandidate(start.poses, start.sides);
    }
    const auto count = static_cast<std::size_t>(m_job.seeds);
    result.seeds.resize(count);
    result.threads = ThreadCount(threads, m_job.seeds);
    SearchControl ownControl;
    SearchControl& shared = control != nullptr ? *control : ownControl;
    shared.Start(MoveBudget(m_job, m_fixed.GetMovable().size()) * m_job.seeds, m_job.seeds,
                 m_job.timeBudgetMs > 0
                     ? std::optional(Clock::now() + std::chrono::milliseconds(m_job.timeBudgetMs))
                     : std::nullopt);
    std::vector<std::exception_ptr> errors(count);
    std::atomic<std::size_t> next{0};
    const Clock::time_point started = Clock::now();
    {
        // Each thread takes the next seed until none is left. An error is kept and thrown again after the
        // join (one leaving a thread would end the program).
        std::vector<std::jthread> workers;
        workers.reserve(static_cast<std::size_t>(result.threads));
        for (std::int32_t t = 0; t < result.threads; ++t) {
            workers.emplace_back([this, &start, &result, &errors, &next, &shared, count] {
                for (std::size_t i = next++; i < count; i = next++) {
                    try {
                        const std::uint64_t seed = SeedOf(m_job.seed, static_cast<std::int32_t>(i));
                        result.seeds[i] = shared.ShouldSkipSeed() ? SkippedSeed(seed, start, shared)
                                                                  : RunSeed(seed, start, shared);
                    } catch (...) {
                        errors[i] = std::current_exception();
                    }
                }
            });
        }
    }
    result.seconds = std::chrono::duration<double>(Clock::now() - started).count();
    for (const std::exception_ptr& error : errors) {
        if (error) {
            std::rethrow_exception(error);
        }
    }
    result.winner = PickWinner(result.seeds);
    result.isLegal = result.seeds[result.winner].legal.isLegal;
    result.isCancelled = shared.IsCancelled();
    result.isRepeatable =
        !shared.WasStopped() &&
        std::ranges::all_of(result.seeds, [](const SeedOutcome& seed) { return seed.anneal.isRepeatable; });
    return result;
}

} // namespace perfboard::solvers
