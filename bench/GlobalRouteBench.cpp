// License: GPL-3.0-or-later (links KiCad).

#include "GlobalRouteBench.hpp"

#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/ModelBuilder.hpp"
#include "perfboard/kicad/RoutingReader.hpp"
#include "perfboard/solvers/GlobalRouter.hpp"
#include "perfboard/solvers/NetTrees.hpp"
#include "perfboard/solvers/RouteGrid.hpp"

#include <algorithm>
#include <chrono>
#include <optional>
#include <utility>
#include <vector>

namespace perfboard::bench {

namespace {

using Clock = std::chrono::steady_clock;

constexpr int k_warmupRuns = 1;
constexpr int k_timedRuns = 5;

double MsSince(const Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

std::int64_t ViaCount(const solvers::GlobalPlan& plan)
{
    std::int64_t vias = 0;
    for (const solvers::GlobalPath& path : plan.paths) {
        for (std::size_t i = 1; i < path.steps.size(); ++i) {
            vias += path.steps[i].layer != path.steps[i - 1].layer ? 1 : 0;
        }
    }
    return vias;
}

} // namespace

GlobalRouteBenchResult RunGlobalRouteBench(const std::filesystem::path& boardPath)
{
    kicad::BoardLoader loaded(boardPath);
    const model::Board model = kicad::BuildModel(loaded.GetBoard()).model;
    GlobalRouteBenchResult result;
    const Clock::time_point readStart = Clock::now();
    const model::RoutingFacts facts = kicad::ReadRouting(loaded.GetBoard(), model);
    result.readMs = MsSince(readStart);
    const std::vector<solvers::Connection> connections = solvers::NetTrees(model);
    result.connections = static_cast<std::int64_t>(connections.size());
    std::optional<solvers::GlobalPlan> first;
    for (int run = 0; run < k_warmupRuns + k_timedRuns; ++run) {
        const Clock::time_point start = Clock::now();
        const solvers::RouteGrid grid(model, facts);
        solvers::GlobalRouter router(model, facts, grid);
        solvers::GlobalPlan plan = router.Plan(connections);
        const double ms = MsSince(start);
        if (run >= k_warmupRuns) {
            result.runMs.push_back(ms);
        }
        result.columns = grid.GetColumns();
        result.rows = grid.GetRows();
        result.layers = static_cast<std::int64_t>(grid.GetLayerCount());
        result.cellMm = static_cast<double>(grid.GetCellNm().GetValue()) / 1e6;
        if (!first) {
            first = std::move(plan);
        } else {
            result.isSamePlan = result.isSamePlan && plan == *first;
        }
    }
    std::vector<double> sorted = result.runMs;
    std::ranges::sort(sorted);
    result.medianMs = sorted[sorted.size() / 2]; // an odd count: the middle one
    if (first) {
        result.rounds = first->rounds;
        result.unrouted = first->unrouted;
        result.overflow = first->overflow;
        result.vias = ViaCount(*first);
        result.grownPaths = first->grownPaths;
    }
    return result;
}

} // namespace perfboard::bench
