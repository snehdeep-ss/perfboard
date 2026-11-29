// Overlap (M4-T9): how much boxes overlap, fast, on our board model. No KiCad.
//
// - OverlapAreaNm2: the shared area of two boxes; boxes that only touch share none (0).
// - MeetingOf: what two boxes add to an OverlapResult. Boxes that touch still count as meeting: KiCad's
//   courtyard check flags courtyards that touch (distance 0 is not a gap; D1-T13b, found on ecc83 after the
//   decoupling pull put a part right against a connector), so a legal placement keeps them 1 nm apart.
// - OverlapGrid: a uniform grid over the board. Each item (a part's courtyard box; the score adds the holes
//   outside their part's courtyard, D1-T13b) is listed in every cell its box covers. ForEachNear visits the
//   items in the cells a box covers, each once, and the caller measures what meets it. All memory is set
//   aside in the constructor: Build, Move and ForEachNear allocate nothing (Zone A, CODING_STANDARD §3.1).
//   The M4-T3 spike checked that this finds exactly what checking every pair finds.
// - Moving one box (D1-T4): the moved item goes on a short list that every visit also reads, and its old
//   cells keep it (the caller measures each item's current box, so a stale entry only costs a check). When
//   the list is full, the grid is built again.
// - ForEachNear is a template, here in the header with the cell lookups it needs, so the search's hot loop
//   inlines the caller's measuring (the score's Meet, D1-T13b).
//
// Boxes are in board axes (Pose.hpp's BoxAt).

#pragma once

#include "perfboard/model/Geometry.hpp"

#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

namespace perfboard::model {

// The area two boxes share, in nm². 0 if they only touch or are apart.
[[nodiscard]] std::int64_t OverlapAreaNm2(const Box& a, const Box& b) noexcept;

// What one box meets: the area it shares with others, and how many of them it meets (overlaps or touches).
struct OverlapResult
{
    std::int64_t areaNm2 = 0;
    std::int64_t parts = 0;
    std::int64_t gapParts = 0; // of `parts`, those met only through their gaps (Score.hpp, D1c-T4)

    bool operator==(const OverlapResult&) const = default;
};

// Two boxes as one OverlapResult: their shared area, and 1 meeting if they share a point (overlap or touch).
// Here in the header so the search's hot loop (every neighbour of a moved part) can inline it.
[[nodiscard]] constexpr OverlapResult MeetingOf(const Box& a, const Box& b) noexcept
{
    const std::int64_t w = (std::min(a.max.x, b.max.x) - std::max(a.min.x, b.min.x)).GetValue();
    const std::int64_t h = (std::min(a.max.y, b.max.y) - std::max(a.min.y, b.min.y)).GetValue();
    return {w > 0 && h > 0 ? w * h : 0, w >= 0 && h >= 0 ? 1 : 0};
}

class OverlapGrid
{
public:
    static constexpr std::int64_t k_maxCellsPerSide = 1'024;
    static constexpr std::size_t k_maxMoved = 32; // moved items listed before the grid is built again

    // `area`: the region the grid covers (boxes outside it still work, in its edge cells, just slower).
    // `cellNm`: the cell size (at least 1; made larger if the area would need more than k_maxCellsPerSide
    // cells a side, so the grid's memory stays bounded). `libBoxes`: every item's box in its part's own
    // frame, to set aside room for every item at any angle.
    OverlapGrid(const Box& area, core::Nm cellNm, std::span<const Box> libBoxes);

    // Lists every item's box (one per item, the same count as `libBoxes`). Allocates nothing.
    void Build(std::span<const Box> boxes) noexcept;

    // `item` has a new box, already in `boxes` (every item's current box, as for Build). Allocates nothing.
    void Move(std::uint32_t item, std::span<const Box> boxes) noexcept;

    // Calls `visit(item)` for every item listed in a cell `box` covers, and every moved item, each once and
    // in no set order: every item whose box (as last built and moved) may meet `box`, and some that don't.
    // Allocates nothing.
    template <typename TVisit> void ForEachNear(const Box& box, const TVisit& visit) noexcept;

    // The memory the grid holds, in bytes.
    [[nodiscard]] std::size_t GetBytes() const noexcept;

private:
    template <typename TVisit> void ForCells(const Box& box, const TVisit& visit) const noexcept;
    [[nodiscard]] std::size_t Column(core::Nm x) const noexcept;
    [[nodiscard]] std::size_t Row(core::Nm y) const noexcept;

    Box m_area;
    std::int64_t m_cellNm;
    std::size_t m_columns;
    std::size_t m_rows;
    std::vector<std::uint32_t> m_first; // per cell, where its items start in m_items (compressed lists)
    std::vector<std::uint32_t> m_next;  // per cell, the next free slot while building
    std::vector<std::uint32_t> m_items; // item indices, cell by cell
    std::vector<std::uint32_t> m_stamp; // per item, the last visit that met it (each item counts once)
    std::uint32_t m_query = 0;
    std::vector<std::uint32_t> m_moved;  // items moved since the last build (at most k_maxMoved)
    std::vector<std::uint8_t> m_isMoved; // per item, 1 if it is on m_moved
};

inline std::size_t OverlapGrid::Column(const core::Nm x) const noexcept
{
    const std::int64_t column = (x - m_area.min.x).GetValue() / m_cellNm;
    return static_cast<std::size_t>(
        std::clamp<std::int64_t>(column, 0, static_cast<std::int64_t>(m_columns) - 1));
}

inline std::size_t OverlapGrid::Row(const core::Nm y) const noexcept
{
    const std::int64_t row = (y - m_area.min.y).GetValue() / m_cellNm;
    return static_cast<std::size_t>(std::clamp<std::int64_t>(row, 0, static_cast<std::int64_t>(m_rows) - 1));
}

template <typename TVisit> void OverlapGrid::ForCells(const Box& box, const TVisit& visit) const noexcept
{
    const std::size_t lastColumn = Column(box.max.x);
    const std::size_t lastRow = Row(box.max.y);
    for (std::size_t row = Row(box.min.y); row <= lastRow; ++row) {
        for (std::size_t column = Column(box.min.x); column <= lastColumn; ++column) {
            visit(row * m_columns + column);
        }
    }
}

template <typename TVisit> void OverlapGrid::ForEachNear(const Box& box, const TVisit& visit) noexcept
{
    if (++m_query == 0) { // the stamps wrapped around: start them again
        std::ranges::fill(m_stamp, 0U);
        m_query = 1;
    }
    const auto meet = [&](const std::uint32_t item) {
        if (m_stamp[item] != m_query) {
            m_stamp[item] = m_query;
            visit(item);
        }
    };
    ForCells(box, [&](const std::size_t cell) {
        for (std::uint32_t k = m_first[cell]; k < m_first[cell + 1]; ++k) {
            meet(m_items[k]);
        }
    });
    for (const std::uint32_t item : m_moved) {
        meet(item); // where it is now may be in cells that don't list it
    }
}

} // namespace perfboard::model
