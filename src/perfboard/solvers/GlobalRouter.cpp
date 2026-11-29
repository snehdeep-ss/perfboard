#include "perfboard/solvers/GlobalRouter.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/solvers/PadAccess.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <limits>
#include <utility>
#include <vector>

namespace perfboard::solvers {

namespace {

constexpr std::int32_t k_absent = -1; // a node not in the queue (yet)
constexpr std::int32_t k_done = -2;   // a node whose cheapest cost is final

} // namespace

GlobalRouter::GlobalRouter(const model::Board& board, const model::RoutingFacts& facts, const RouteGrid& grid,
                           const PathCosts& costs)
    : m_board(&board), m_facts(&facts), m_grid(&grid), m_costs(costs), m_present(costs.full)
{
    PB_ASSERT_ALWAYS(grid.GetLayerCount() == facts.copperLayers.size() && grid.GetLayerCount() <= 64,
                     "GlobalRouter: the grid isn't these facts'");
    PB_ASSERT_ALWAYS(costs.step >= 0 && costs.full >= 0 && costs.via >= 0 && costs.history >= 0 &&
                         costs.across >= 0 && costs.tightPad >= 0,
                     "GlobalRouter: a negative cost (the shortest-path search needs none)");
    PB_ASSERT_ALWAYS(costs.roomSharePercent >= 1 && costs.roomSharePercent <= 100,
                     "GlobalRouter: a room share of 1 to 100 %");
    PB_ASSERT_ALWAYS(costs.full <= k_maxCrowdingPrice, "GlobalRouter: the price of crowding is too high");
    const std::size_t nodes = grid.GetCellCount() * grid.GetLayerCount();
    PB_ASSERT_ALWAYS(nodes < static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max()),
                     "GlobalRouter: the grid is too big");
    m_best.assign(nodes, 0);
    m_from.assign(nodes, 0);
    m_seen.assign(nodes, 0);
    m_heapPlace.assign(nodes, k_absent);
    m_heap.reserve(nodes); // each node at most once: the queue never grows past this
    m_usedEast.assign(nodes, 0);
    m_usedSouth.assign(nodes, 0);
    m_historyEast.assign(nodes, 0);
    m_historySouth.assign(nodes, 0);
    bool isEastWest = true; // the first layer open to tracks runs east-west, the next north-south, ...
    for (const model::CopperLayer& layer : facts.copperLayers) {
        m_isEastWest.push_back(isEastWest ? 1 : 0);
        isEastWest = layer.isClosedToTracks ? isEastWest : !isEastWest;
    }
    const std::int64_t usualNm = grid.GetPitchNm().GetValue();
    m_demand.reserve(board.NetCount());
    for (std::uint32_t net = 0; net < board.NetCount(); ++net) {
        const model::NetSizes& sizes = facts.SizesFor({net}, 0);
        const std::int64_t ownNm = (sizes.trackWidth + sizes.clearance).GetValue();
        m_demand.push_back(
            static_cast<std::int32_t>(std::max<std::int64_t>(1, (ownNm + usualNm - 1) / usualNm)));
    }
    FindTightCells();
}

void GlobalRouter::FindTightCells()
{
    m_isTightPad = FindTightPads(*m_board, *m_facts);
    const std::size_t cells = m_grid->GetCellCount();
    m_tightFirst.assign(cells + 1, 0);
    const auto cellOf = [this](const std::uint32_t pad) {
        return m_grid->CellAt(m_board->GetBoardPosition({pad}));
    };
    for (std::uint32_t pad = 0; pad < m_isTightPad.size(); ++pad) {
        if (m_isTightPad[pad] != 0) {
            ++m_tightFirst[cellOf(pad) + 1];
        }
    }
    for (std::size_t cell = 1; cell <= cells; ++cell) {
        m_tightFirst[cell] += m_tightFirst[cell - 1];
    }
    m_tightNets.resize(m_tightFirst.back());
    std::vector<std::uint32_t> next(m_tightFirst.begin(), m_tightFirst.end() - 1);
    for (std::uint32_t pad = 0; pad < m_isTightPad.size(); ++pad) {
        if (m_isTightPad[pad] != 0) {
            const std::optional<model::NetIndex> net = m_board->GetNet({pad});
            PB_ASSERT_ALWAYS(net.has_value(), "GlobalRouter: a tight pad with no net (PadAccess.hpp: never)");
            m_tightNets[next[cellOf(pad)]++] = net->value;
        }
    }
}

std::int64_t GlobalRouter::TightCost(const Search& search, const std::uint32_t cell) const noexcept
{
    if (cell == search.startCell || cell == search.endCell) {
        return 0;
    }
    for (std::uint32_t i = m_tightFirst[cell]; i < m_tightFirst[cell + 1]; ++i) {
        if (m_tightNets[i] != search.net.value) {
            return m_costs.tightPad;
        }
    }
    return 0;
}

std::uint64_t GlobalRouter::IndexMask(const std::uint64_t kicadLayers) const noexcept
{
    std::uint64_t mask = 0;
    for (std::size_t i = 0; i < m_facts->copperLayers.size(); ++i) {
        const auto number = static_cast<unsigned>(m_facts->copperLayers[i].number);
        mask |= ((kicadLayers >> number) & 1U) << i;
    }
    return mask;
}

GlobalRouter::Search GlobalRouter::SearchFor(const Connection& connection,
                                             const std::uint64_t jobLayers) const
{
    PB_PRECONDITION(connection.net.value < m_board->NetCount() &&
                        connection.from.value < m_board->PadCount() &&
                        connection.to.value < m_board->PadCount(),
                    "GlobalRouter: no such net or pad");
    Search search;
    search.layers = IndexMask(m_facts->netTrackLayers[connection.net.value] & jobLayers);
    search.starts = search.layers & IndexMask(m_facts->padCopperLayers[connection.from.value]);
    search.ends = search.layers & IndexMask(m_facts->padCopperLayers[connection.to.value]);
    search.startCell = m_grid->CellAt(m_board->GetBoardPosition(connection.from));
    search.endCell = m_grid->CellAt(m_board->GetBoardPosition(connection.to));
    search.demand = m_demand[connection.net.value];
    search.net = connection.net;
    search.viaSize = m_grid->GetViaSitesConst().GetSizeOf(connection.net);
    search.canVia = search.viaSize != ViaSites::k_noVia; // a net that may have no via has no via size
    return search;
}

bool GlobalRouter::IsLayerRoutable(const Connection& connection, const std::uint64_t jobLayers) const
{
    const Search search = SearchFor(connection, jobLayers);
    return search.starts != 0 && search.ends != 0 && (search.canVia || (search.starts & search.ends) != 0);
}

bool GlobalRouter::IsBefore(const std::uint32_t a, const std::uint32_t b) const noexcept
{
    return m_best[a] != m_best[b] ? m_best[a] < m_best[b] : a < b;
}

void GlobalRouter::SiftUp(std::size_t at) noexcept
{
    while (at > 0) {
        const std::size_t parent = (at - 1) / 2;
        if (!IsBefore(m_heap[at], m_heap[parent])) {
            break;
        }
        std::swap(m_heap[at], m_heap[parent]);
        m_heapPlace[m_heap[at]] = static_cast<std::int32_t>(at);
        m_heapPlace[m_heap[parent]] = static_cast<std::int32_t>(parent);
        at = parent;
    }
}

void GlobalRouter::SiftDown(std::size_t at) noexcept
{
    for (;;) {
        const std::size_t left = (2 * at) + 1;
        const std::size_t right = left + 1;
        std::size_t first = at;
        if (left < m_heap.size() && IsBefore(m_heap[left], m_heap[first])) {
            first = left;
        }
        if (right < m_heap.size() && IsBefore(m_heap[right], m_heap[first])) {
            first = right;
        }
        if (first == at) {
            return;
        }
        std::swap(m_heap[at], m_heap[first]);
        m_heapPlace[m_heap[at]] = static_cast<std::int32_t>(at);
        m_heapPlace[m_heap[first]] = static_cast<std::int32_t>(first);
        at = first;
    }
}

std::uint32_t GlobalRouter::PopCheapest() noexcept
{
    const std::uint32_t top = m_heap.front();
    const std::uint32_t last = m_heap.back();
    m_heap.pop_back();
    if (!m_heap.empty()) {
        m_heap.front() = last;
        m_heapPlace[last] = 0;
        SiftDown(0);
    }
    m_heapPlace[top] = k_done;
    return top;
}

// A cheaper way to `next` (from `node`): kept, and `next` queued or moved up the queue. An equal cost keeps
// the way found first (ties go to the lower node, which comes out of the queue first).
void GlobalRouter::Relax(const std::uint32_t node, const std::uint32_t next, const std::int64_t cost) noexcept
{
    if (m_seen[next] != m_search) {
        m_seen[next] = m_search;
        m_heapPlace[next] = k_absent;
    } else if (m_heapPlace[next] == k_done || cost >= m_best[next]) {
        return;
    }
    m_best[next] = cost;
    m_from[next] = node;
    if (m_heapPlace[next] == k_absent) {
        m_heapPlace[next] = static_cast<std::int32_t>(m_heap.size());
        m_heap.push_back(next);
    }
    SiftUp(static_cast<std::size_t>(m_heapPlace[next]));
}

std::int32_t GlobalRouter::Usable(const std::int32_t room) const noexcept
{
    return (room * m_costs.roomSharePercent) / 100; // rounded down: a one-track gap counts as full
}

std::int64_t GlobalRouter::EdgeCost(const Search& search, const Crossing& crossing) const noexcept
{
    const std::size_t layer = crossing.edge / m_grid->GetCellCount();
    const std::int64_t step = (m_isEastWest[layer] != 0) == crossing.isEast ? m_costs.step : m_costs.across;
    if (crossing.isFree) {
        return step;
    }
    std::int64_t used = 0;
    std::int64_t history = 0;
    if (search.isCounting) {
        used = crossing.isEast ? m_usedEast[crossing.edge] : m_usedSouth[crossing.edge];
        history = crossing.isEast ? m_historyEast[crossing.edge] : m_historySouth[crossing.edge];
    }
    const std::int64_t over = used + search.demand - crossing.room;
    const std::int64_t present = search.isCounting ? m_present : m_costs.full;
    return step + history + (over > 0 ? over * present : 0);
}

bool GlobalRouter::IsFree(const Search& search, const std::uint32_t a, const std::uint32_t b) noexcept
{
    return a == search.startCell || a == search.endCell || b == search.startCell || b == search.endCell;
}

void GlobalRouter::Expand(const Search& search, const std::uint32_t from, const std::int64_t cost) noexcept
{
    const auto cells = static_cast<std::uint32_t>(m_grid->GetCellCount());
    const auto columns = static_cast<std::uint32_t>(m_grid->GetColumns());
    const std::uint32_t cell = from % cells;
    const std::uint32_t layer = from / cells;
    const std::uint32_t column = cell % columns;
    // East, west, south, north: whether it's on the grid, the neighbour, and the edge between (whose cell
    // owns it: the western or northern one).
    struct Move
    {
        bool isOnGrid;
        std::uint32_t next;
        std::uint32_t owner;
        bool isEast;
    };
    const bool hasWest = column > 0;
    const bool hasNorth = cell >= columns;
    const std::uint32_t west = hasWest ? cell - 1 : cell;
    const std::uint32_t north = hasNorth ? cell - columns : cell;
    const std::array<Move, 4> moves{{
        {column + 1 < columns, cell + 1, cell, true},
        {hasWest, west, west, true},
        {cell + columns < cells, cell + columns, cell, false},
        {hasNorth, north, north, false},
    }};
    const auto isEnd = [&search](const std::uint32_t at) {
        return at == search.startCell || at == search.endCell;
    };
    for (const Move& move : moves) {
        const bool isWall =
            move.isEast ? m_grid->IsWallEast(move.owner, layer) : m_grid->IsWallSouth(move.owner, layer);
        if (!move.isOnGrid || isWall || (m_grid->IsBlocked(move.next, layer) && !isEnd(move.next))) {
            continue;
        }
        const std::int32_t room = Usable(move.isEast ? m_grid->GetRoomEast(move.owner, layer)
                                                     : m_grid->GetRoomSouth(move.owner, layer));
        const Crossing crossing{move.isEast, (static_cast<std::size_t>(layer) * cells) + move.owner, room,
                                IsFree(search, cell, move.next)}; // its own pads take that room
        Relax(from, (layer * cells) + move.next,
              cost + EdgeCost(search, crossing) + TightCost(search, move.next));
    }
    if (search.canVia &&
        m_grid->GetViaSitesConst().HasSite(search.viaSize, cell)) { // M7-T12e: where a via fits
        for (std::uint32_t other = 0; other < m_grid->GetLayerCount(); ++other) {
            const bool isOpen = !m_grid->IsBlocked(cell, other) || isEnd(cell);
            if (other != layer && ((search.layers >> other) & 1U) != 0 && isOpen) {
                Relax(from, (other * cells) + cell, cost + m_costs.via);
            }
        }
    }
}

void GlobalRouter::Walk(const std::uint32_t end, GlobalPath& path)
{
    const auto cells = static_cast<std::uint32_t>(m_grid->GetCellCount());
    std::size_t length = 1;
    for (std::uint32_t node = end; m_from[node] != node; node = m_from[node]) {
        ++length;
    }
    if (length > path.steps.capacity()) {
        ++m_grownPaths; // the push_backs below allocate
    }
    path.steps.clear();
    path.cost = m_best[end];
    for (std::uint32_t node = end;; node = m_from[node]) {
        path.steps.push_back({node % cells, node / cells});
        if (m_from[node] == node) { // a start
            break;
        }
    }
    std::ranges::reverse(path.steps);
}

bool GlobalRouter::Find(const Search& search, GlobalPath& path)
{
    path.steps.clear();
    path.cost = 0;
    if (search.starts == 0 || search.ends == 0) {
        return false;
    }
    const auto cells = static_cast<std::uint32_t>(m_grid->GetCellCount());
    m_heap.clear();        // what an earlier search left; the storage stays
    if (++m_search == 0) { // wrapped round: no node may look seen by this search
        std::ranges::fill(m_seen, 0);
        m_search = 1;
    }
    for (std::uint32_t layer = 0; layer < m_grid->GetLayerCount(); ++layer) {
        if (((search.starts >> layer) & 1U) != 0) {
            const std::uint32_t node = (layer * cells) + search.startCell;
            Relax(node, node, 0);
        }
    }
    while (!m_heap.empty()) {
        const std::uint32_t node = PopCheapest();
        if (node % cells == search.endCell && ((search.ends >> (node / cells)) & 1U) != 0) {
            Walk(node, path);
            return true;
        }
        Expand(search, node, m_best[node]);
    }
    return false;
}

std::optional<GlobalPath> GlobalRouter::RouteOne(const Connection& connection, const std::uint64_t jobLayers)
{
    GlobalPath path;
    if (!Find(SearchFor(connection, jobLayers), path)) {
        return std::nullopt;
    }
    return path;
}

} // namespace perfboard::solvers
