#include "perfboard/solvers/Waypoints.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/solvers/ViaSites.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <numeric>
#include <tuple>
#include <utility>
#include <vector>

namespace perfboard::solvers {

namespace {

// Whether `point` lies within `reachNm` of the line from `a` to `b`. In doubles: a board is at most a few
// metres across, so the squares keep far more precision than a nanometre needs.
bool IsNearLine(const model::Point a, const model::Point b, const model::Point point, const double reachNm)
{
    const auto ax = static_cast<double>(a.x.GetValue());
    const auto ay = static_cast<double>(a.y.GetValue());
    const double dx = static_cast<double>(b.x.GetValue()) - ax;
    const double dy = static_cast<double>(b.y.GetValue()) - ay;
    const double px = static_cast<double>(point.x.GetValue()) - ax;
    const double py = static_cast<double>(point.y.GetValue()) - ay;
    const double lengthSquared = (dx * dx) + (dy * dy);
    const double along =
        lengthSquared > 0.0 ? std::clamp(((px * dx) + (py * dy)) / lengthSquared, 0.0, 1.0) : 0.0;
    const double ex = px - (along * dx);
    const double ey = py - (along * dy);
    return (ex * ex) + (ey * ey) <= reachNm * reachNm;
}

// One run of a path's steps on one layer, first and last step included.
struct Run
{
    std::size_t first = 0;
    std::size_t last = 0;
};

// The path's runs. A run of one step between two vias in the same cell is left out: one through via goes
// straight to the later layer.
std::vector<Run> RunsOf(const std::vector<GridStep>& steps)
{
    std::vector<Run> runs;
    for (std::size_t i = 0; i < steps.size();) {
        std::size_t j = i;
        while (j + 1 < steps.size() && steps[j + 1].layer == steps[i].layer) {
            ++j;
        }
        runs.push_back({i, j});
        i = j + 1;
    }
    std::vector<Run> kept;
    for (std::size_t r = 0; r < runs.size(); ++r) {
        const bool isMiddle = r > 0 && r + 1 < runs.size();
        if (isMiddle && runs[r].first == runs[r].last &&
            steps[runs[r].first].cell == steps[runs[r + 1].first].cell) {
            continue;
        }
        kept.push_back(runs[r]);
    }
    return kept;
}

} // namespace

std::vector<std::uint32_t> DrawOrder(const GlobalPlan& plan, const std::span<const std::uint8_t> isFirst)
{
    PB_PRECONDITION(plan.history.size() == plan.paths.size(), "DrawOrder: the plan has no history per path");
    PB_PRECONDITION(isFirst.empty() || isFirst.size() == plan.paths.size(),
                    "DrawOrder: isFirst isn't by path");
    std::vector<std::uint32_t> order(plan.paths.size());
    std::iota(order.begin(), order.end(), 0U);
    const auto key = [&plan, isFirst](const std::uint32_t i) {
        const GlobalPath& path = plan.paths[i];
        const bool isLater = isFirst.empty() || isFirst[i] == 0;
        // A path with no steps last; then those marked first (M7-T12f), the most history, the fewest steps,
        // the lower index.
        return std::make_tuple(path.steps.empty(), isLater, -plan.history[i], path.steps.size(), i);
    };
    std::ranges::sort(order,
                      [&key](const std::uint32_t a, const std::uint32_t b) { return key(a) < key(b); });
    return order;
}

// NOLINTBEGIN(bugprone-easily-swappable-parameters): the first pad's place, then the second's, as the path
DrawPath ToDrawPath(const RouteGrid& grid, const GlobalPath& path, const model::NetIndex net,
                    const model::Point from, const model::Point to)
// NOLINTEND(bugprone-easily-swappable-parameters)
{
    PB_PRECONDITION(!path.steps.empty(), "ToDrawPath: a path with no steps");
    const std::vector<GridStep>& steps = path.steps;
    const auto reachNm = static_cast<double>(grid.GetCellNm().GetValue());
    const std::vector<Run> runs = RunsOf(steps);
    DrawPath out;
    out.startLayer = steps.front().layer;
    for (std::size_t r = 0; r < runs.size(); ++r) {
        const Run& run = runs[r];
        const bool isLastRun = r + 1 == runs.size();
        const std::uint32_t layer = steps[run.first].layer;
        // The place of step k of this run: the cell's centre, but the pads' own places at the path's ends.
        const auto placeOf = [&](const std::size_t k) {
            if (k == run.first && r == 0) {
                return from;
            }
            if (k == run.last && isLastRun) {
                return to;
            }
            return grid.GetCellCentre(steps[k].cell);
        };
        model::Point anchor = placeOf(run.first);
        std::size_t anchorStep = run.first;
        for (std::size_t k = run.first + 1; k <= run.last; ++k) {
            const model::Point target = placeOf(k);
            bool isStraight = true;
            for (std::size_t between = anchorStep + 1; between < k && isStraight; ++between) {
                isStraight = IsNearLine(anchor, target, grid.GetCellCentre(steps[between].cell), reachNm);
            }
            if (!isStraight) { // the path bent before k: a waypoint at the step before
                anchorStep = k - 1;
                anchor = grid.GetCellCentre(steps[anchorStep].cell);
                out.waypoints.push_back({anchor, layer});
            }
        }
        if (!isLastRun) { // a via where this run ends, at its cell's site, to the next run's layer
            const ViaSites& sites = grid.GetViaSitesConst();
            out.waypoints.push_back(
                {sites.GetSite(sites.GetSizeOf(net), steps[run.last].cell), steps[runs[r + 1].first].layer});
        }
    }
    return out;
}

} // namespace perfboard::solvers
