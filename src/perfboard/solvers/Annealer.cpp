#include "perfboard/solvers/Annealer.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/model/Pose.hpp"
#include "perfboard/solvers/Random.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>

namespace perfboard::solvers {

namespace {

using Clock = std::chrono::steady_clock;

constexpr double k_expRange = 20.0; // exp(-20) is about 2e-9: a rise that big is never kept
constexpr std::size_t k_expSteps = 4096;
constexpr std::int64_t k_scheduleEvery = 1024; // tries between updates of the temperature, radius and weights
constexpr std::int64_t k_clockEvery = 65'536;  // tries between looks at the clock (no control, a time budget)
constexpr double k_turnChance = 0.1;
constexpr double k_flipChance = 0.05;
constexpr double k_snapChance = 0.5;  // an edge-ruled part's shift put back on its edge
constexpr double k_coolTo = 1e-4;     // the temperature at the end, against the start
constexpr double k_shrinkTo = 0.005;  // the shift radius at the end, against the search area's size
constexpr double k_overlapFrom = 0.1; // the overlap weight at the start, against the job's
constexpr double k_overlapTo = 100.0; // and at the end
constexpr double k_rulesTo =
    100.0; // the rules' weights (outside, areas, keepouts, edges) at the end, against the job's

// Where the run is: its temperature, shift radius and weights.
struct Schedule
{
    double temperature = 1.0;
    std::int64_t radiusNm = 0;
    model::ScoreWeights weights;
};

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): how far the run is, then where it started
Schedule ScheduleAt(const double progress, const double startTemperature, const std::int64_t areaNm,
                    const model::ScoreWeights& jobWeights) noexcept
{
    Schedule schedule;
    schedule.temperature = startTemperature * std::pow(k_coolTo, progress);
    schedule.radiusNm =
        std::max(k_gridNm.GetValue(), static_cast<std::int64_t>(std::llround(
                                          static_cast<double>(areaNm) * std::pow(k_shrinkTo, progress))));
    schedule.weights = jobWeights;
    const double squared = progress * progress;
    schedule.weights.perOverlapMm2 =
        jobWeights.perOverlapMm2 * (k_overlapFrom + (k_overlapTo - k_overlapFrom) * squared);
    const double rules = 1.0 + (k_rulesTo - 1.0) * squared;
    // Steadily (not squared): a part off the board late can't get back onto a full board, and firm from the
    // start would keep parts from crossing outside while the layout forms (both measured, D1-T6 notes).
    schedule.weights.perPartOutside = jobWeights.perPartOutside * (1.0 + (k_rulesTo - 1.0) * progress);
    schedule.weights.perAreaViolation = jobWeights.perAreaViolation * k_rulesTo; // firm from the start
    schedule.weights.perKeepoutViolation = jobWeights.perKeepoutViolation * rules;
    schedule.weights.perEdgeMm = jobWeights.perEdgeMm * rules;
    schedule.weights.perEdgeViolation = jobWeights.perEdgeViolation * rules;
    return schedule;
}

struct Proposal
{
    model::SearchPose pose;
    bool isBottom = false;
};

// Where each part may go: the search area, cut down to the boxes of its placement areas (if that leaves
// anything).
std::vector<model::Box> PartAreas(const model::Board& board, const model::Box& area)
{
    std::vector<model::Box> boxes(board.PartCount(), area);
    for (const model::RuleArea& rule : board.GetDesignConst().ruleAreas) {
        if (!rule.isPlacementArea || !rule.arePartsKnown) {
            continue;
        }
        for (const std::uint32_t p : rule.parts) {
            const model::Box cut{
                {std::max(boxes[p].min.x, rule.box.min.x), std::max(boxes[p].min.y, rule.box.min.y)},
                {std::min(boxes[p].max.x, rule.box.max.x), std::min(boxes[p].max.y, rule.box.max.y)}};
            if (cut.min.x <= cut.max.x && cut.min.y <= cut.max.y) {
                boxes[p] = cut;
            }
        }
    }
    return boxes;
}

Proposal Propose(Random& rng, const model::Scorer& scorer, const model::PartIndex part,
                 const model::SearchPose& pose, const bool isBottom, const std::int64_t radiusNm,
                 const model::Box& area, const bool canFlip) noexcept
{
    const bool isRuled = scorer.FindEdgeRulePtrConst(part) != nullptr;
    if (!isRuled && rng.Unit() < k_turnChance) {
        const core::Ddeg turn(rng.Unit() < 0.5 ? 900 : -900);
        return {{pose.anchor, model::NormalizeDdeg(pose.angle + turn)}, isBottom};
    }
    if (!isRuled && canFlip && rng.Unit() < k_flipChance) {
        return {pose, !isBottom};
    }
    const std::int64_t x = SnapToGrid(pose.anchor.x.GetValue() + rng.Between(-radiusNm, radiusNm));
    const std::int64_t y = SnapToGrid(pose.anchor.y.GetValue() + rng.Between(-radiusNm, radiusNm));
    model::SearchPose next{{core::Nm(std::clamp(x, area.min.x.GetValue(), area.max.x.GetValue())),
                            core::Nm(std::clamp(y, area.min.y.GetValue(), area.max.y.GetValue()))},
                           pose.angle};
    if (isRuled && rng.Unit() < k_snapChance) {
        next = scorer.SnapToEdge(part, next, isBottom);
    }
    return {next, isBottom};
}

} // namespace

std::int64_t SnapToGrid(const std::int64_t valueNm) noexcept
{
    const std::int64_t grid = k_gridNm.GetValue();
    const std::int64_t half = grid / 2;
    return valueNm >= 0 ? (valueNm + half) / grid * grid : -((-valueNm + half) / grid * grid);
}

Annealer::Annealer(const model::Board& board, const PlacementJob& job, const FixedParts& fixed)
    : m_job(&job), m_fixed(&fixed), m_area(SearchArea(board)), m_partArea(PartAreas(board, m_area)),
      m_expTable(k_expSteps + 1)
{
    m_budget = MoveBudget(job, fixed.GetMovable().size());
    for (std::size_t i = 0; i <= k_expSteps; ++i) {
        m_expTable[i] = std::exp(-k_expRange * static_cast<double>(i) / static_cast<double>(k_expSteps));
    }
}

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the rise over the temperature, then the random draw
bool Annealer::IsAccepted(const double rise, const double temperature, const double draw) const noexcept
{
    const double x = rise / temperature;
    if (!(x < k_expRange)) { // also a temperature of 0
        return false;
    }
    const auto step = static_cast<std::size_t>(x * static_cast<double>(k_expSteps) / k_expRange);
    return draw < m_expTable[step];
}

bool Annealer::IsPastOwnBudget(const Clock::time_point started, const std::int64_t tries) const noexcept
{
    return m_job->timeBudgetMs > 0 && tries % k_clockEvery == 0 &&
           std::chrono::duration<double, std::milli>(Clock::now() - started).count() >=
               static_cast<double>(m_job->timeBudgetMs);
}

AnnealStats Annealer::Run(model::Scorer& scorer, Placement& placement, SearchControl* control) noexcept
{
    const auto started = Clock::now();
    const std::span<const std::uint32_t> movable = m_fixed->GetMovable();
    PB_PRECONDITION(placement.poses.size() == m_partArea.size() &&
                        placement.sides.size() == m_partArea.size(),
                    "Annealer::Run: one pose and one side per part");
    AnnealStats stats;
    if (movable.empty()) {
        return stats;
    }
    const std::int64_t areaNm =
        std::max((m_area.max.x - m_area.min.x).GetValue(), (m_area.max.y - m_area.min.y).GetValue());
    const double perPart =
        model::Combine(scorer.GetTermsConst(), ScheduleAt(0.0, 1.0, areaNm, m_job->weights).weights) /
        static_cast<double>(movable.size());
    const double startTemperature = std::max(1.0, perPart);
    Random rng(m_job->seed);
    Schedule schedule;
    std::int64_t reported = 0; // tries reported to the control so far
    for (std::int64_t i = 0; i < m_budget; ++i) {
        if (i % k_scheduleEvery == 0) {
            schedule = ScheduleAt(static_cast<double>(i) / static_cast<double>(m_budget), startTemperature,
                                  areaNm, m_job->weights);
        }
        const bool isReportDue = control != nullptr && i > 0 && i % k_reportEvery == 0;
        reported = isReportDue ? i : reported;
        if ((isReportDue && control->Report(k_reportEvery)) ||
            (control == nullptr && IsPastOwnBudget(started, i))) {
            stats.isRepeatable = false;
            break;
        }
        const model::PartIndex part{movable[rng.Below(movable.size())]};
        const bool isBottom = placement.sides[part.value] != 0;
        const Proposal next = Propose(rng, scorer, part, placement.poses[part.value], isBottom,
                                      schedule.radiusNm, m_partArea[part.value], m_job->canFlip);
        const double rise =
            model::Combine(scorer.MoveChange(part, next.pose, next.isBottom), schedule.weights);
        ++stats.tries;
        if (rise <= 0.0 || IsAccepted(rise, schedule.temperature, rng.Unit())) {
            static_cast<void>(scorer.ApplyMove(part, next.pose, next.isBottom));
            placement.poses[part.value] = {next.pose.anchor, model::NormalizeDdeg(next.pose.angle)};
            placement.sides[part.value] = next.isBottom ? 1 : 0;
            ++stats.accepted;
        }
    }
    if (control != nullptr) {
        static_cast<void>(control->Report(stats.tries - reported)); // the tries since the last report
    }
    stats.seconds = std::chrono::duration<double>(Clock::now() - started).count();
    return stats;
}

} // namespace perfboard::solvers
