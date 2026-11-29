#include "perfboard/model/Overlap.hpp"

#include "perfboard/core/Contracts.hpp"

#include <algorithm>
#include <cmath>

namespace perfboard::model {

std::int64_t OverlapAreaNm2(const Box& a, const Box& b) noexcept
{
    const std::int64_t w = (std::min(a.max.x, b.max.x) - std::max(a.min.x, b.min.x)).GetValue();
    const std::int64_t h = (std::min(a.max.y, b.max.y) - std::max(a.min.y, b.min.y)).GetValue();
    return w > 0 && h > 0 ? w * h : 0; // touching is not overlapping
}

namespace {

// The cell size: as asked (at least 1 nm), or larger so neither side needs more than k_maxCellsPerSide cells.
std::int64_t CellSize(const Box& area, const core::Nm cellNm)
{
    const std::int64_t side =
        std::max((area.max.x - area.min.x).GetValue(), (area.max.y - area.min.y).GetValue());
    const std::int64_t smallest = side / OverlapGrid::k_maxCellsPerSide + 1;
    return std::max({cellNm.GetValue(), smallest, std::int64_t{1}});
}

} // namespace

OverlapGrid::OverlapGrid(const Box& area, const core::Nm cellNm, const std::span<const Box> libBoxes)
    : m_area(area), m_cellNm(CellSize(area, cellNm)),
      m_columns(static_cast<std::size_t>((area.max.x - area.min.x).GetValue() / m_cellNm + 1)),
      m_rows(static_cast<std::size_t>((area.max.y - area.min.y).GetValue() / m_cellNm + 1)),
      m_first(m_columns * m_rows + 1), m_next(m_columns * m_rows + 1), m_stamp(libBoxes.size(), 0),
      m_isMoved(libBoxes.size(), 0)
{
    m_moved.reserve(k_maxMoved);
    PB_ASSERT_ALWAYS(area.min.x <= area.max.x && area.min.y <= area.max.y,
                     "OverlapGrid: the area is upside down");
    // At any angle a box fits in a square as wide as its diagonal (plus a few nm: BoxAt rounds the turned
    // corners outwards), which covers at most that / cell + 2 cells each way: room for that is enough
    // wherever the item goes.
    std::size_t entries = 0;
    for (const Box& box : libBoxes) {
        const auto w = static_cast<double>((box.max.x - box.min.x).GetValue());
        const auto h = static_cast<double>((box.max.y - box.min.y).GetValue());
        const auto cells =
            static_cast<std::size_t>((std::ceil(std::hypot(w, h)) + 4.0) / static_cast<double>(m_cellNm)) + 2;
        entries += std::min(cells, m_columns) * std::min(cells, m_rows);
    }
    m_items.resize(entries);
}

std::size_t OverlapGrid::GetBytes() const noexcept
{
    return (m_first.capacity() + m_next.capacity() + m_items.capacity() + m_stamp.capacity() +
            m_moved.capacity()) *
               sizeof(std::uint32_t) +
           m_isMoved.capacity();
}

void OverlapGrid::Build(const std::span<const Box> boxes) noexcept
{
    PB_PRECONDITION(boxes.size() == m_stamp.size(), "OverlapGrid::Build: one box per item");
    std::ranges::fill(m_first, 0U);
    for (const Box& box : boxes) {
        ForCells(box, [this](const std::size_t cell) { ++m_first[cell + 1]; });
    }
    for (std::size_t cell = 0; cell + 1 < m_first.size(); ++cell) {
        m_first[cell + 1] += m_first[cell];
    }
    PB_ASSERT_ALWAYS(m_first.back() <= m_items.size(), "OverlapGrid: more entries than the room set aside");
    std::ranges::copy(m_first, m_next.begin());
    for (std::uint32_t item = 0; item < boxes.size(); ++item) {
        ForCells(boxes[item], [this, item](const std::size_t cell) { m_items[m_next[cell]++] = item; });
    }
    for (const std::uint32_t item : m_moved) {
        m_isMoved[item] = 0;
    }
    m_moved.clear();
}

void OverlapGrid::Move(const std::uint32_t item, const std::span<const Box> boxes) noexcept
{
    PB_PRECONDITION(item < m_isMoved.size(), "OverlapGrid::Move: no such item");
    if (m_isMoved[item] != 0) {
        return; // listed already: queries read its box from `boxes`
    }
    if (m_moved.size() == k_maxMoved) {
        Build(boxes);
        return;
    }
    m_moved.push_back(item); // within the room set aside: no allocation
    m_isMoved[item] = 1;
}

} // namespace perfboard::model
