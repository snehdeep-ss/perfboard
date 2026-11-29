// Annealer (D1-T6): one seed of the placement search, simulated annealing over the model's Scorer.
//
// Each try takes one movable part (FixedParts.hpp) and proposes a new pose for it:
// - a shift (most tries), by up to a radius that shrinks as the run goes on (from the search area's size to
//   0.005 times it, at least k_gridNm), snapped to a k_gridNm grid and kept inside the search area
//   (PlacementJob.hpp's SearchArea) and, for a part of placement areas, inside their boxes too (so a big part
//   never wanders off and finds its area filled when the rules grow firm);
// - a turn by ±90° from its current angle (a 45° part stays at 45° + k·90°), except for an edge-ruled part;
// - with `canFlip`, a side change, except for an edge-ruled part.
// An edge-ruled part's shift is put back on its edge half the time (Scorer::SnapToEdge).
// The try is kept if it lowers the cost, or by chance: exp(-rise / temperature), read from a table built
// once, so a run never calls exp in its loop and is the same in every process of the same build. The cost is
// model::Combine of the terms with the job's weights, except that they change as the run goes on (its
// progress p from 0 to 1): the overlap weight grows from a tenth of the job's to a hundred times it with p
// squared, the keepout and edge weights from the job's to a hundred times it with p squared, being off the
// board with p itself, and a placement area is firm (a hundred times) from the start (a big part that leaves
// its area or the board early finds no room when it comes back: measured, D1-T6 notes).
//
// The budget is a number of tries, never the clock: a seed gives the same placement every time. The job's
// `timeBudgetMs` is only a safety stop (then `isRepeatable` is false). Run allocates nothing (Zone A,
// CODING_STANDARD §3.1): all memory is set aside in the constructor.

#pragma once

#include "perfboard/model/Board.hpp"
#include "perfboard/model/Score.hpp"
#include "perfboard/solvers/FixedParts.hpp"
#include "perfboard/solvers/PlacementJob.hpp"
#include "perfboard/solvers/SearchControl.hpp"

#include <chrono>
#include <cstdint>
#include <vector>

namespace perfboard::solvers {

inline constexpr core::Nm k_gridNm{50'000}; // the search's position grid: 0.05 mm

// The nearest multiple of k_gridNm (halves away from 0).
[[nodiscard]] std::int64_t SnapToGrid(std::int64_t valueNm) noexcept;

struct AnnealStats
{
    std::int64_t tries = 0;
    std::int64_t accepted = 0;
    bool isRepeatable = true; // false if the clock stopped the run (timeBudgetMs) before its budget
    double seconds = 0.0;     // wall time (reported only: nothing depends on it, unless it stopped the run)
};

class Annealer
{
public:
    // `board`, `job` and `fixed` must outlive the annealer.
    Annealer(const model::Board& board, const PlacementJob& job, const FixedParts& fixed);

    // Anneals `placement`, which `scorer` holds (made from the same board and the job's edge rules, and given
    // this placement), changing both. Allocates nothing. With a `control` (PlacementSearch's), it reports its
    // tries there every k_reportEvery tries and stops when the control says so (cancelled, or the whole
    // job's deadline); without one, the job's time budget is this run's own.
    AnnealStats Run(model::Scorer& scorer, Placement& placement, SearchControl* control = nullptr) noexcept;

    // How many tries Run makes: the job's `moves`, or its default (PlacementJob.hpp).
    [[nodiscard]] std::int64_t GetBudget() const noexcept { return m_budget; }

private:
    // NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the rise over the temperature, then a draw
    [[nodiscard]] bool IsAccepted(double rise, double temperature, double draw) const noexcept;
    // Without a control: whether this run's own time budget is spent before try number `tries`.
    [[nodiscard]] bool IsPastOwnBudget(std::chrono::steady_clock::time_point started,
                                       std::int64_t tries) const noexcept;

    const PlacementJob* m_job;          // never null
    const FixedParts* m_fixed;          // never null
    model::Box m_area;                  // where parts may go
    std::vector<model::Box> m_partArea; // by part: m_area, and the boxes of its placement areas
    std::int64_t m_budget = 0;
    std::vector<double> m_expTable; // exp(-x) for x from 0 to k_expRange, k_expSteps steps
};

} // namespace perfboard::solvers
