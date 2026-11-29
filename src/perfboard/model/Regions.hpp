// Regions (M4-T10, D1-T4): where parts are, against the board's rule areas and its outline. No KiCad.
//
// Every test here is exact, with integers (128-bit cross products), and counts a point on an edge as inside.
// "A box lies wholly inside" means every point of the closed box does: no edge crosses the box's open inside,
// and its exact middle is inside (then the whole box is, as nothing between the middle and any other point
// of the box crosses an edge). That holds for outlines whose edges never cross or overlap, as KiCad's are; a
// box with no inside (zero width or height, which no real courtyard has) is judged by its two ends and its
// middle only.

#pragma once

#include "perfboard/model/Board.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace perfboard::model {

// The part's courtyard box on the board at its pose (Pose.hpp's BoxAt: at odd angles the box of the turned
// box).
[[nodiscard]] Box CourtyardBox(const Board& board, PartIndex part) noexcept;

// Whether the point lies inside one of the area's outlines.
[[nodiscard]] bool IsInside(const RuleArea& area, Point point) noexcept;

// Whether the box lies wholly inside one of the area's outlines (so a notch in the outline counts). If two of
// the area's outlines overlap, an edge of one crossing the box makes it count as outside the other too.
[[nodiscard]] bool IsBoxInside(const RuleArea& area, const Box& box) noexcept;

// Whether the box and the area share any point: a corner of the box inside the area, or an edge of the area
// meeting the box (also when the whole area lies inside the box).
[[nodiscard]] bool Touches(const RuleArea& area, const Box& box) noexcept;

// The board outline (Board::GetOutlineRings, D1-T4): whether the point is on the board, by the even-odd rule
// over every ring together (so holes count).
[[nodiscard]] bool IsInsideRings(std::span<const std::vector<Point>> rings, Point point) noexcept;

// Whether the box lies wholly on the board (so notches and holes count). OutlineTest is the fast form. With
// no rings there is no board, so no box is on it.
[[nodiscard]] bool IsBoxInsideRings(std::span<const std::vector<Point>> rings, const Box& box) noexcept;

// The board's area in nm², by the even-odd rule over every ring together (D1-T17d): each ring's own area is
// added if the ring lies inside an even number of the other rings (an outer edge) and taken off if odd (a
// hole). That holds for rings that never cross, as KiCad's are. 0 with no rings.
[[nodiscard]] double OutlineAreaNm2(std::span<const std::vector<Point>> rings) noexcept;

// OutlineTest (D1-T4, BACKLOG B55): IsBoxInsideRings, fast, for the search. The outline's box is cut once
// into a grid of cells, each sorted into on the board, off the board, or on its edge (an edge of the outline
// reaches into the cell). A box that covers only on-board cells is on the board and one that covers an
// off-board cell is not, with no exact test; a box that meets edge cells checks only the edges listed in
// those cells. A box reaching past the outline's box is off the board.
//
// Cells are half-open: a cell's right and bottom sides belong to the next cell, as Column and Row round down.
// So a cell no edge reaches into is wholly on or wholly off the board (an edge may still run along its right
// or bottom side), every point of a box lies in one of the cells it covers, and each of those shares a point
// with the box.
//
// One difference from IsBoxInsideRings: with no outline (no rings) every box is on the board here, so that a
// board without an outline puts no part outside.
//
// Copies what it needs from the rings; all its memory is set aside in the constructor, and IsBoxInside
// allocates nothing (Zone A, CODING_STANDARD §3.1).
class OutlineTest
{
public:
    static constexpr std::int64_t k_maxCellsPerSide = 1'024;

    // `cellNm`: the cell size (at least 1; made larger if the outline's box would need more than
    // k_maxCellsPerSide cells a side).
    OutlineTest(std::span<const std::vector<Point>> rings, core::Nm cellNm);

    // The same answer as IsBoxInsideRings for the rings it was made from (if there are any).
    [[nodiscard]] bool IsBoxInside(const Box& box) const noexcept;

    // The memory it holds, in bytes.
    [[nodiscard]] std::size_t GetBytes() const noexcept;

    // The board's furthest point toward `edge` (D1-T6) among the outline's edges that lie, at least in part,
    // between `from` and `to` along that edge (y for the left and right, x for the top and bottom): the
    // biggest x for the right, the smallest y for the top, and so on. That is "the board edge straight out
    // from" a part spanning from..to. An edge that only touches the band at its side doesn't count (a notch's
    // wall beside a part as wide as the notch). Nothing if no edge lies there (or there is no outline).
    [[nodiscard]] std::optional<core::Nm> FurthestOut(BoardEdge edge, core::Nm from,
                                                      core::Nm to) const noexcept;

    // How many cells are on the board, off it and on its edge (for tests).
    struct CellCounts
    {
        std::int64_t on = 0;
        std::int64_t off = 0;
        std::int64_t edge = 0;
    };
    [[nodiscard]] CellCounts CountCells() const noexcept;

private:
    enum class Cell : std::uint8_t { k_On, k_Off, k_Edge };

    [[nodiscard]] Box CellBox(std::size_t column, std::size_t row) const noexcept;
    [[nodiscard]] std::size_t Column(core::Nm x) const noexcept;
    [[nodiscard]] std::size_t Row(core::Nm y) const noexcept;
    void ListEdges();
    void SortCells();

    std::vector<Segment> m_edges; // every ring's edges (each ring closed)
    Box m_area{};                 // the outline's box
    std::int64_t m_cellNm = 1;
    std::size_t m_columns = 0;
    std::size_t m_rows = 0;
    std::vector<Cell> m_cells; // by row, then column
    // Per cell, where its edges start in m_cellEdges (compressed lists).
    std::vector<std::uint32_t> m_edgeFirst;
    std::vector<std::uint32_t> m_cellEdges; // indices into m_edges, cell by cell
};

} // namespace perfboard::model
