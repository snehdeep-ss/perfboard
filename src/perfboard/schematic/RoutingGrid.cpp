// RoutingGrid: what closes each point of the page's grid. See RoutingGrid.hpp.

#include "perfboard/schematic/RoutingGrid.hpp"

#include "perfboard/schematic/WireTree.hpp"

#include <algorithm>
#include <cstddef>
#include <functional>

namespace perfboard::schematic {

namespace {

// One net put on a point that may already hold one: the same net stays, a second net makes "many".
void Merge(std::int32_t& slot, const std::int32_t net) noexcept
{
    if (slot == k_gridNoNet) {
        slot = net;
    } else if (slot != net) {
        slot = k_gridManyNets;
    }
}

// The column (or row) of the area of the first grid line at or after a value (isRoundUp), or at or before it;
// it may lie outside the area, and the caller clips it.
std::int64_t ColumnOrRow(const std::int64_t valueNm, const std::int64_t originNm, const bool isRoundUp)
{
    const std::int64_t offset = valueNm - originNm;
    const std::int64_t rounded = isRoundUp ? RoundUpToGrid(offset) : RoundDownToGrid(offset);
    return rounded / k_gridNm;
}

} // namespace

RoutingGrid::RoutingGrid(const PageSize page)
    : m_columns(AreaOf(page).columns), m_rows(AreaOf(page).rows),
      m_cells(static_cast<std::size_t>(m_columns) * static_cast<std::size_t>(m_rows))
{
}

void RoutingGrid::MarkBox(const ScoredBoxNm& box, const std::function<void(std::int32_t)>& mark) const
{
    const PointNm origin = k_pageAreaMinNm;
    const std::int64_t firstColumn = std::max<std::int64_t>(0, ColumnOrRow(box.minNm.xNm, origin.xNm, true));
    const std::int64_t lastColumn =
        std::min<std::int64_t>(m_columns - 1, ColumnOrRow(box.maxNm.xNm, origin.xNm, false));
    const std::int64_t firstRow = std::max<std::int64_t>(0, ColumnOrRow(box.minNm.yNm, origin.yNm, true));
    const std::int64_t lastRow =
        std::min<std::int64_t>(m_rows - 1, ColumnOrRow(box.maxNm.yNm, origin.yNm, false));
    for (std::int64_t row = firstRow; row <= lastRow; ++row) {
        for (std::int64_t column = firstColumn; column <= lastColumn; ++column) {
            mark(static_cast<std::int32_t>(row * m_columns + column));
        }
    }
}

std::optional<std::int32_t> RoutingGrid::IndexOf(const PointNm point) const noexcept
{
    if (!IsOnGrid(point)) {
        return std::nullopt;
    }
    const PointNm origin = k_pageAreaMinNm;
    const std::int64_t column = (point.xNm - origin.xNm) / k_gridNm;
    const std::int64_t row = (point.yNm - origin.yNm) / k_gridNm;
    if (point.xNm < origin.xNm || point.yNm < origin.yNm || column >= m_columns || row >= m_rows) {
        return std::nullopt;
    }
    return static_cast<std::int32_t>(row * m_columns + column);
}

PointNm RoutingGrid::PointOf(const std::int32_t index) const noexcept
{
    return {k_pageAreaMinNm.xNm + (index % m_columns) * k_gridNm,
            k_pageAreaMinNm.yNm + (index / m_columns) * k_gridNm};
}

std::int32_t RoutingGrid::NetId(const std::string_view net)
{
    const auto found = m_netIds.find(net);
    if (found != m_netIds.end()) {
        return found->second;
    }
    const auto id = static_cast<std::int32_t>(m_netIds.size());
    m_netIds.emplace(std::string(net), id);
    return id;
}

std::int32_t RoutingGrid::FindNetId(const std::string_view net) const
{
    const auto found = m_netIds.find(net);
    return found == m_netIds.end() ? k_gridNoNet : found->second;
}

void RoutingGrid::AddWall(const ScoredBoxNm& box)
{
    MarkBox(box, [this](const std::int32_t index) { CellAt(index).isWall = true; });
}

void RoutingGrid::OpenWall(const PointNm point)
{
    if (const std::optional<std::int32_t> index = IndexOf(point)) {
        CellAt(*index).isWall = false;
    }
}

void RoutingGrid::AddConnectionPoint(const PointNm point, const std::string_view net)
{
    const std::int32_t id = NetId(net);
    if (const std::optional<std::int32_t> index = IndexOf(point)) {
        Merge(CellAt(*index).connection, id);
    }
}

void RoutingGrid::Reserve(const PointNm point, const std::string_view net)
{
    const std::int32_t id = NetId(net);
    if (const std::optional<std::int32_t> index = IndexOf(point)) {
        Merge(CellAt(*index).room, id);
    }
}

void RoutingGrid::AddLabelBox(const ScoredBoxNm& box, const std::string_view net)
{
    const std::int32_t id = NetId(net);
    MarkBox(box, [this, id](const std::int32_t index) { Merge(CellAt(index).label, id); });
}

void RoutingGrid::AddWire(const std::string_view net, const PointNm aNm, const PointNm bNm)
{
    const WireNm wire = Normalized({aNm, bNm});
    RequireGridWire(wire);
    const std::int32_t id = NetId(net);
    AddConnectionPoint(wire.aNm, net);
    AddConnectionPoint(wire.bNm, net);
    const bool isAlongX = wire.aNm.yNm == wire.bNm.yNm;
    PointNm at = wire.aNm;
    while (true) {
        at = isAlongX ? PointNm{at.xNm + k_gridNm, at.yNm} : PointNm{at.xNm, at.yNm + k_gridNm};
        if (at == wire.bNm) {
            break;
        }
        if (const std::optional<std::int32_t> index = IndexOf(at)) {
            Cell& cell = CellAt(*index);
            Merge(isAlongX ? cell.wireAlongX : cell.wireAlongY, id);
        }
    }
}

} // namespace perfboard::schematic
