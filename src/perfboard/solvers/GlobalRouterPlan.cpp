// GlobalRouter::Plan (M7-T10): every connection's path, crowding settled in rounds (PathFinder), and its
// bookkeeping. GlobalRouter.hpp says how; GlobalRouter.cpp holds the search.

#include "perfboard/core/Contracts.hpp"
#include "perfboard/solvers/GlobalRouter.hpp"

#include <algorithm>
#include <cstdint>
#include <optional>
#include <vector>

namespace perfboard::solvers {

std::optional<GlobalRouter::Crossing> GlobalRouter::CountedEdge(const Search& search, const GridStep a,
                                                                const GridStep b) const noexcept
{
    const auto columns = static_cast<std::uint32_t>(m_grid->GetColumns());
    const std::uint32_t owner = std::min(a.cell, b.cell);
    const bool isEast = a.cell / columns == b.cell / columns; // the same row: a step east or west
    if (a.layer != b.layer || a.cell == b.cell || IsFree(search, a.cell, b.cell)) {
        return std::nullopt; // a via, or its own pads' room
    }
    const std::size_t index = (static_cast<std::size_t>(a.layer) * m_grid->GetCellCount()) + owner;
    const std::int32_t room =
        Usable(isEast ? m_grid->GetRoomEast(owner, a.layer) : m_grid->GetRoomSouth(owner, a.layer));
    return Crossing{isEast, index, room, false};
}

void GlobalRouter::AddUse(const GlobalPath& path, const Search& search, const std::int32_t sign) noexcept
{
    for (std::size_t i = 1; i < path.steps.size(); ++i) {
        if (const std::optional<Crossing> edge = CountedEdge(search, path.steps[i - 1], path.steps[i])) {
            (edge->isEast ? m_usedEast : m_usedSouth)[edge->edge] += sign * search.demand;
        }
    }
}

bool GlobalRouter::IsOverAnywhere(const GlobalPath& path, const Search& search) const noexcept
{
    for (std::size_t i = 1; i < path.steps.size(); ++i) {
        const std::optional<Crossing> edge = CountedEdge(search, path.steps[i - 1], path.steps[i]);
        if (edge && (edge->isEast ? m_usedEast : m_usedSouth)[edge->edge] > edge->room) {
            return true;
        }
    }
    return false;
}

std::int32_t GlobalRouter::OverOn(const std::size_t index, const bool isEast) const noexcept
{
    const auto cell = static_cast<std::uint32_t>(index % m_grid->GetCellCount());
    const std::size_t layer = index / m_grid->GetCellCount();
    const std::int32_t room =
        Usable(isEast ? m_grid->GetRoomEast(cell, layer) : m_grid->GetRoomSouth(cell, layer));
    return std::max(0, (isEast ? m_usedEast : m_usedSouth)[index] - room);
}

std::int64_t GlobalRouter::Overflow() const noexcept
{
    std::int64_t over = 0;
    for (std::size_t index = 0; index < m_usedEast.size(); ++index) {
        over += OverOn(index, true) + OverOn(index, false);
    }
    return over;
}

void GlobalRouter::AddHistory() noexcept
{
    for (std::size_t index = 0; index < m_usedEast.size(); ++index) {
        m_historyEast[index] += m_costs.history * OverOn(index, true);
        m_historySouth[index] += m_costs.history * OverOn(index, false);
    }
}

void GlobalRouter::RouteAgain(GlobalPlan& plan, const std::vector<Search>& searches)
{
    for (std::size_t i = 0; i < searches.size(); ++i) {
        GlobalPath& path = plan.paths[i];
        if (path.steps.empty() || !IsOverAnywhere(path, searches[i])) {
            continue; // none to move (walls or layers: it stays none), or it isn't crowded
        }
        AddUse(path, searches[i], -1);
        if (Find(searches[i], path)) {
            AddUse(path, searches[i], +1);
        }
    }
}

GlobalPlan GlobalRouter::Plan(const std::span<const Connection> connections, const PlanOptions& options)
{
    PB_ASSERT_ALWAYS(options.maxRounds >= 1, "GlobalRouter::Plan: at least one round");
    std::ranges::fill(m_usedEast, 0);
    std::ranges::fill(m_usedSouth, 0);
    std::ranges::fill(m_historyEast, 0);
    std::ranges::fill(m_historySouth, 0);
    m_present = m_costs.full;
    m_grownPaths = 0;
    // Room for each path, given between rounds so a round allocates nothing: a path rarely runs longer than
    // across the board and back.
    const auto across =
        static_cast<std::size_t>(m_grid->GetColumns() + m_grid->GetRows()) + (2 * m_grid->GetLayerCount());
    GlobalPlan plan;
    plan.paths.resize(connections.size());
    std::vector<Search> searches;
    searches.reserve(connections.size());
    for (std::size_t i = 0; i < connections.size(); ++i) {
        searches.push_back(SearchFor(connections[i], options.jobLayers));
        searches.back().isCounting = true;
        plan.paths[i].steps.reserve(2 * across);
    }
    const auto watch = [&options](const std::int32_t round, const bool isStarting) {
        if (options.onRound) {
            options.onRound(round, isStarting);
        }
    };
    watch(1, true);
    for (std::size_t i = 0; i < connections.size(); ++i) {
        if (Find(searches[i], plan.paths[i])) {
            AddUse(plan.paths[i], searches[i], +1);
        }
    }
    watch(1, false);
    plan.rounds = 1;
    plan.overflow = Overflow();
    while (plan.overflow > 0 && plan.rounds < options.maxRounds) {
        AddHistory();
        m_present = std::min(m_present * 2, k_maxCrowdingPrice);
        for (GlobalPath& path : plan.paths) {
            path.steps.reserve((2 * path.steps.size()) + across);
        }
        ++plan.rounds;
        watch(plan.rounds, true);
        RouteAgain(plan, searches);
        watch(plan.rounds, false);
        plan.overflow = Overflow();
    }
    Finish(plan, connections, options.jobLayers);
    return plan;
}

std::int64_t GlobalRouter::HistoryOn(const GlobalPath& path, const Search& search) const noexcept
{
    std::int64_t history = 0;
    for (std::size_t i = 1; i < path.steps.size(); ++i) {
        if (const std::optional<Crossing> edge = CountedEdge(search, path.steps[i - 1], path.steps[i])) {
            history += (edge->isEast ? m_historyEast : m_historySouth)[edge->edge];
        }
    }
    return history;
}

void GlobalRouter::Finish(GlobalPlan& plan, const std::span<const Connection> connections,
                          const std::uint64_t jobLayers) const
{
    plan.unrouted = static_cast<std::int32_t>(
        std::ranges::count_if(plan.paths, [](const GlobalPath& path) { return path.steps.empty(); }));
    plan.overflow = Overflow();
    plan.grownPaths = m_grownPaths;
    plan.usedEast = m_usedEast;
    plan.usedSouth = m_usedSouth;
    plan.history.assign(connections.size(), 0);
    for (std::size_t i = 0; i < connections.size(); ++i) {
        plan.history[i] = HistoryOn(plan.paths[i], SearchFor(connections[i], jobLayers));
    }
}

} // namespace perfboard::solvers
