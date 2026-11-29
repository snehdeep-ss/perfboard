// WireRouter: one search (A*, T2.8 rules 10 to 13), its queue and its answer. The map of the net's own points
// it reads is in WireRouterOwnMap.cpp. See WireRouter.hpp.

#include "perfboard/schematic/WireRouter.hpp"
#include "perfboard/schematic/WireRouterState.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdlib>

namespace perfboard::schematic {

namespace {

constexpr std::int32_t k_ways = k_routerWays;

std::size_t At(const std::int32_t index) noexcept
{
    return RouterAt(index);
}

// The point one step from `index` the given way on `grid`, or -1 off the area.
std::int32_t StepFrom(const RoutingGrid& grid, const std::int32_t index, const Direction way) noexcept
{
    const std::int32_t columns = grid.Columns();
    const std::int32_t column = index % columns;
    const std::int32_t row = index / columns;
    switch (way) {
    case Direction::k_Right:
        return column + 1 < columns ? index + 1 : -1;
    case Direction::k_Up:
        return row > 0 ? index - columns : -1;
    case Direction::k_Left:
        return column > 0 ? index - 1 : -1;
    case Direction::k_Down:
        return row + 1 < grid.Rows() ? index + columns : -1;
    }
    return -1;
}

bool IsAlongX(const Direction way) noexcept
{
    return way == Direction::k_Right || way == Direction::k_Left;
}

// The queue's order: true when `first` comes off the queue after `second` (a lower price plus estimate first,
// then a lower estimate, then a lower state number).
template <typename TEntry> bool ComesLater(const TEntry& first, const TEntry& second) noexcept
{
    if (first.estimateTotal != second.estimateTotal) {
        return first.estimateTotal > second.estimateTotal;
    }
    if (first.estimate != second.estimate) {
        return first.estimate > second.estimate;
    }
    return first.state > second.state;
}

} // namespace

WireRouter::WireRouter(const RouterLimits& limits) : m_limits(limits)
{
    // Every state taken off the queue puts at most 3 on it; the start states come on top.
    m_queue.reserve(At(3 * std::max(limits.visitLimit, 0) + 64));
    m_ownPoints.reserve(1024);
}

void WireRouter::SizeTablesFor(const RoutingGrid& grid)
{
    // A record left from a smaller grid keeps its stamps; they never equal a later search's or map's number.
    if (m_own.size() < At(grid.PointCount())) {
        m_states.resize(At(grid.PointCount() * k_ways));
        m_own.resize(At(grid.PointCount()));
    }
}

std::int32_t WireRouter::EstimateAt(const std::int32_t index) const noexcept
{
    const std::int32_t column = index % m_grid->Columns();
    const std::int32_t row = index / m_grid->Columns();
    const std::int32_t dx = std::max({0, m_goalBox.minColumn - column, column - m_goalBox.maxColumn});
    const std::int32_t dy = std::max({0, m_goalBox.minRow - row, row - m_goalBox.maxRow});
    return (dx + dy) * m_limits.stepPrice;
}

bool WireRouter::HasOtherWire(const std::int32_t index) const noexcept
{
    return IsOtherNet(m_grid->WireAlongX(index), m_netId) || IsOtherNet(m_grid->WireAlongY(index), m_netId);
}

void WireRouter::Push(const StateStep& step)
{
    StateRecord& record = m_states[At(step.state)];
    if (record.stamp == m_search && step.price >= record.price) {
        return;
    }
    record.stamp = m_search;
    record.price = step.price;
    record.parent = step.parent;
    const std::int32_t estimate = EstimateAt(step.state / k_ways);
    m_queue.push_back({step.price + estimate, estimate, step.state});
    std::ranges::push_heap(m_queue, ComesLater<QueueEntry>);
}

bool WireRouter::CanEnter(const std::int32_t index, const Direction way, bool& isCrossing) const
{
    isCrossing = false;
    const RoutingGrid& grid = *m_grid;
    const std::int32_t room = grid.RoomNet(index);
    if (grid.IsWall(index) || IsOtherNet(grid.ConnectionNet(index), m_netId) || IsOtherNet(room, m_netId) ||
        (IsOtherNet(grid.LabelNet(index), m_netId) && room != m_netId)) {
        return false; // rules 2, 3 and 6, and A5's label box
    }
    const bool isOtherAlongX = IsOtherNet(grid.WireAlongX(index), m_netId);
    const bool isOtherAlongY = IsOtherNet(grid.WireAlongY(index), m_netId);
    if (isOtherAlongX && isOtherAlongY) {
        return false; // two other nets cross here already
    }
    // Rules 4 and 5: onto another net's wire only at right angles to it.
    if ((isOtherAlongX && IsAlongX(way)) || (isOtherAlongY && !IsAlongX(way))) {
        return false;
    }
    isCrossing = isOtherAlongX || isOtherAlongY;
    if (m_own[At(index)].stamp == m_ownMap) {
        // Rules 7 to 9: a goal for this way in, or closed; never where another net's wire crosses.
        return !isCrossing && (m_own[At(index)].goalWays & WayBit(way)) != 0;
    }
    // An item of the net that is in no piece the caller gave: closed.
    return grid.ConnectionNet(index) != m_netId && grid.WireAlongX(index) != m_netId &&
           grid.WireAlongY(index) != m_netId;
}

void WireRouter::Expand(const std::int32_t state)
{
    const std::int32_t index = state / k_ways;
    const auto way = static_cast<Direction>(state % k_ways);
    const std::int32_t price = m_states[At(state)].price;
    // From a start terminal only straight out; through another net's wire only straight on (rule 5).
    const bool isStraightOnly = m_states[At(state)].parent < 0 || HasOtherWire(index);
    for (const std::uint32_t turn : {0U, 1U, 3U}) {
        if (turn != 0 && isStraightOnly) {
            continue;
        }
        const auto out = static_cast<Direction>((static_cast<std::uint32_t>(way) + turn) % 4U);
        const std::int32_t next = StepFrom(*m_grid, index, out);
        bool isCrossing = false;
        if (next < 0 || !CanEnter(next, out, isCrossing)) {
            continue;
        }
        const std::int32_t cost = m_limits.stepPrice + (turn != 0 ? m_limits.bendPrice : 0) +
                                  (isCrossing ? m_limits.crossingPrice : 0);
        Push({next * k_ways + static_cast<std::int32_t>(out), price + cost, state});
    }
}

WireRouter::Found WireRouter::Search(const std::vector<Terminal>& sources)
{
    ++m_search;
    m_queue.clear();
    Found found;
    if (m_goalBox.maxColumn >= m_goalBox.minColumn) {
        // A start is a point of the piece searching (closed to it, so no path comes back to it), pushed with
        // no look at the grid: it is where the piece's own wire ends, and the first step out is checked like
        // every other.
        for (const Terminal& source : sources) {
            if (const std::optional<std::int32_t> index = m_grid->IndexOf(source.atNm)) {
                Push({*index * k_ways + static_cast<std::int32_t>(source.leave), 0, -1});
            }
        }
    }
    while (!m_queue.empty()) {
        std::ranges::pop_heap(m_queue, ComesLater<QueueEntry>);
        const std::int32_t state = m_queue.back().state;
        m_queue.pop_back();
        StateRecord& record = m_states[At(state)];
        if (record.doneStamp == m_search) {
            continue; // taken already, at its lowest price
        }
        record.doneStamp = m_search;
        ++found.visits;
        const OwnRecord& own = m_own[At(state / k_ways)];
        if (own.stamp == m_ownMap && (own.goalWays & WayBit(static_cast<Direction>(state % k_ways))) != 0) {
            found.goalState = state;
            return found;
        }
        if (found.visits >= m_limits.visitLimit) {
            found.failure = RouteFailure::k_VisitLimit;
            return found;
        }
        Expand(state);
    }
    found.failure = RouteFailure::k_NoPath;
    return found;
}

JoinAttempt WireRouter::Judge(const Found& found) const
{
    JoinAttempt attempt;
    attempt.visits = found.visits;
    attempt.failure = found.failure;
    if (found.goalState < 0) {
        return attempt;
    }
    // The path's states from the goal back to the start terminal.
    std::vector<std::int32_t> path;
    for (std::int32_t state = found.goalState; state >= 0; state = m_states[At(state)].parent) {
        path.push_back(state);
    }
    std::ranges::reverse(path);
    attempt.price = m_states[At(found.goalState)].price;
    attempt.steps = static_cast<std::int32_t>(path.size()) - 1;
    const std::int32_t first = path.front() / k_ways;
    const std::int32_t last = path.back() / k_ways;
    const std::int32_t columns = m_grid->Columns();
    attempt.straightSteps =
        std::abs(first % columns - last % columns) + std::abs(first / columns - last / columns);
    PointNm runStart = m_grid->PointOf(first);
    for (std::size_t i = 1; i < path.size(); ++i) {
        const std::int32_t index = path[i] / k_ways;
        const bool isLast = i + 1 == path.size();
        const bool isBend = !isLast && path[i] % k_ways != path[i + 1] % k_ways;
        if (!isLast && HasOtherWire(index)) {
            ++attempt.crossings;
        }
        if (isBend) {
            ++attempt.bends;
        }
        if (isLast || isBend) {
            attempt.wires.push_back({runStart, m_grid->PointOf(index)});
            runStart = m_grid->PointOf(index);
        }
    }
    if (attempt.steps > m_limits.maxWireSteps ||
        attempt.steps > m_limits.detourTimes * attempt.straightSteps + m_limits.detourPlusSteps) {
        attempt.failure = RouteFailure::k_TooLong;
    } else if (attempt.crossings > m_limits.maxCrossingsPerJoin) {
        attempt.failure = RouteFailure::k_TooManyCrossings;
    }
    if (attempt.failure) {
        attempt.wires.clear();
    } else {
        attempt.joinedTo = m_own[At(last)].goalPiece;
    }
    return attempt;
}

} // namespace perfboard::schematic
