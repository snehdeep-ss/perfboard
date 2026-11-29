// PlacementSearch (D1-T7): many seeds of one placement job, and one winner.
//
// Seed i (from 0) runs the whole one-seed search (README.md: the start on the edges, the annealer, the
// legaliser) with its own seed, SeedOf(job.seed, i). The seeds run `threads` at a time, each on its own
// Scorer and its own copy of the placement; the board is shared and only read, so they may run off the
// caller's thread. The winner is the legal seed with the lowest cost (model::Combine of its final terms with
// the job's weights), ties to the lowest seed index; with no legal seed, the lowest cost of all, and the
// result says it is not legal. So the result never depends on the thread count or the timing, unless the
// job's time budget (one deadline for the whole job) or a cancel stopped it (then the result says it is not
// repeatable): seeds not started by then are skipped, running ones stop annealing and are still made legal
// (unless cancelled). A SearchControl (D1-T8) shows the progress to another thread and lets it cancel.
//
// Plain C++ on the model: no KiCad.

#pragma once

#include "perfboard/model/Board.hpp"
#include "perfboard/model/Score.hpp"
#include "perfboard/solvers/Annealer.hpp"
#include "perfboard/solvers/FixedParts.hpp"
#include "perfboard/solvers/Legaliser.hpp"
#include "perfboard/solvers/PlacementJob.hpp"
#include "perfboard/solvers/SearchControl.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace perfboard::solvers {

// What one seed gave.
struct SeedOutcome
{
    std::uint64_t seed = 0;     // SeedOf(job.seed, its index)
    Placement placement;        // where it left every part
    model::ScoreTerms annealed; // after the annealing, before the legaliser (for tuning)
    model::ScoreTerms terms;    // of `placement`
    double cost = 0.0;          // model::Combine(terms, job.weights)
    LegaliseResult legal;
    AnnealStats anneal;
    double legaliseSeconds = 0.0; // wall time (reported only)
    // Never started: the job was cancelled or past its deadline first (then `placement` is the start, the
    // terms are zero and it is not legal). It loses to every seed that ran.
    bool isSkipped = false;
};

struct SearchResult
{
    std::vector<SeedOutcome> seeds; // in seed order
    std::size_t winner = 0;         // index into `seeds`
    model::ScoreTerms start;        // the terms of the start placement, edge rules included
    bool isLegal = false;           // the winner is (LegaliseResult::isLegal: every movable part legal)
    bool isRepeatable = true;       // nothing stopped it early (the time budget, a cancel)
    bool isCancelled = false;       // a cancel stopped it (never commit such a result)
    std::int32_t threads = 0;       // how many seeds ran at once
    double seconds = 0.0;           // wall time of all seeds (reported only)

    [[nodiscard]] const SeedOutcome& GetWinnerConst() const { return seeds.at(winner); }
};

// Seed i's own seed: the (i + 1)-th number SplitMix64 gives from the job's seed. `index` >= 0.
[[nodiscard]] std::uint64_t SeedOf(std::uint64_t jobSeed, std::int32_t index) noexcept;

// The winner among `seeds` (not empty): the legal one with the lowest cost, ties to the lowest index; with
// none legal, the lowest cost of all; a skipped seed only if every seed was.
[[nodiscard]] std::size_t PickWinner(std::span<const SeedOutcome> seeds) noexcept;

class PlacementSearch
{
public:
    // Checks the job (CheckJob: a bad one throws core::EngineException k_InvalidArgument), keeps a copy of
    // it, and finds its fixed parts. `board` must outlive the search, unchanged.
    PlacementSearch(const model::Board& board, const PlacementJob& job);

    [[nodiscard]] const FixedParts& GetFixedConst() const noexcept { return m_fixed; }

    // Runs every seed from `start` (one pose and side per part), `threads` at a time (0: as many as the
    // machine has; never more than the seeds), reporting to `control` if given (it must outlive the call;
    // Run starts it). After a cancel the seeds stop within k_reportEvery tries and skip the legaliser. If a
    // seed throws, the first error by seed index is thrown again once every thread is done.
    [[nodiscard]] SearchResult Run(const Placement& start, std::int32_t threads,
                                   SearchControl* control = nullptr) const;

private:
    [[nodiscard]] SeedOutcome RunSeed(std::uint64_t seed, const Placement& start,
                                      SearchControl& control) const;

    const model::Board* m_board; // never null (set from a reference)
    PlacementJob m_job;
    FixedParts m_fixed;
    std::vector<core::Nm> m_gapsNm; // each part's gap (PartGaps), empty for none
};

} // namespace perfboard::solvers
