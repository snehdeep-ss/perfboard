// RouteGrid (M7-T9): the global router's grid over the board, no KiCad. Square cells on every copper layer,
// with how many tracks can cross each cell edge, from the board model and its routing facts
// (model/Routing.hpp).
//
// - Cells: four tracks of the board's usual pitch across (the lower median, over the nets with pads, of track
//   width plus clearance on the first copper layer), rounded up to 0.1 mm and kept between 1 and 2 mm.
// - Extent: the board outline's box, or the pads' box when the board has no outline.
// - Room across an edge, per layer: a move over an edge runs from one cell's centre to the next's, so what
// lies
//   in that strip (a cell long, a cell wide) takes room: the strip's width less what covers it, gap by gap,
//   in tracks of the usual pitch, rounded down per gap. So a pad or a keepout inside a cell counts, and an
//   outline line beyond a cell's centre doesn't stop a move into the board.
// - Soft covers (each pad's copper on its layers and every hole, grown by the board's minimum clearance) make
//   room a cost: the router may still cross an edge with none, and T10's rounds settle who gets it.
// - Hard covers (the outline's lines, grown by the copper-to-edge clearance, on every layer; a keepout's
// lines
//   on its layers when it forbids tracks), cut into pieces no longer than a quarter cell so a slanted line
//   covers little, make walls: an edge whose strip they leave no track's room can't be crossed. So a slot or
//   a keepout narrower than a cell still stops a path.
// - Blocked cells (walls too): on every layer, a cell whose centre is off the board; on a keepout's layers, a
//   cell whose centre is in a keepout that forbids tracks; every cell of a layer closed to tracks (a plane).
// - M7-T12e: where a through via fits in each cell, for each via size, keepouts that forbid vias included:
//   its via sites (ViaSites.hpp).
// - M7b-T11 (the M7b plan's T11 rule, point 5): the board's own copper a route keeps (`fixed`, the copper
//   store's fixed pieces) is soft cover too, as a pad's copper is: each track on its layer, cut as a hard
//   line is, and each via on every layer, grown by half its width and the board's minimum clearance. The via
//   sites don't look at it (the search does).
//
// Built once per job; read-only afterwards, so many threads may read it.

#pragma once

#include "perfboard/model/Board.hpp"
#include "perfboard/model/Routing.hpp"
#include "perfboard/solvers/PathSearch.hpp"
#include "perfboard/solvers/ViaSites.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace perfboard::solvers {

class RouteGrid
{
public:
    // `fixed` (M7b-T11): the board's copper the route keeps, as the copper store holds it (the header).
    RouteGrid(const model::Board& board, const model::RoutingFacts& facts,
              std::span<const SearchCopper> fixed = {});

    [[nodiscard]] std::int32_t GetColumns() const noexcept { return m_columns; }
    [[nodiscard]] std::int32_t GetRows() const noexcept { return m_rows; }
    [[nodiscard]] std::size_t GetCellCount() const noexcept { return m_cellCount; }
    [[nodiscard]] std::size_t GetLayerCount() const noexcept { return m_layerCount; }
    [[nodiscard]] core::Nm GetCellNm() const noexcept { return m_cellNm; }
    [[nodiscard]] core::Nm GetPitchNm() const noexcept { return m_pitchNm; }

    // The cell a point is in (cells are numbered row by row from the grid's top left); a point off the grid
    // gets the nearest cell.
    [[nodiscard]] std::uint32_t CellAt(model::Point point) const noexcept;
    [[nodiscard]] model::Point GetCellCentre(std::uint32_t cell) const noexcept;

    // Tracks of the usual pitch that fit across the cell's east (south) edge on `layer`, an index into the
    // routing facts' copper layers; and whether that edge is a wall. The last column's east edges and the
    // last row's south edges are walls with no room.
    [[nodiscard]] std::int32_t GetRoomEast(std::uint32_t cell, std::size_t layer) const noexcept;
    [[nodiscard]] std::int32_t GetRoomSouth(std::uint32_t cell, std::size_t layer) const noexcept;
    [[nodiscard]] bool IsWallEast(std::uint32_t cell, std::size_t layer) const noexcept;
    [[nodiscard]] bool IsWallSouth(std::uint32_t cell, std::size_t layer) const noexcept;
    [[nodiscard]] bool IsBlocked(std::uint32_t cell, std::size_t layer) const noexcept;
    // M7-T12e: where a through via of each net's size fits in each cell (ViaSites.hpp); the global plan
    // changes layer only where one does.
    [[nodiscard]] const ViaSites& GetViaSitesConst() const noexcept { return m_viaSites; }

private:
    // Which edges of a cell: its east one (to the next column) or its south one (to the next row).
    enum class Side : std::uint8_t { k_East, k_South };

    // A covered stretch of an edge's strip, across the way a move runs (y for an east edge, x for a south
    // one), in nm from the grid's origin.
    struct Cover
    {
        Side side;
        std::size_t index; // layer * cells + cell
        std::int64_t fromNm;
        std::int64_t toNm;

        auto operator<=>(const Cover&) const = default;
    };

    void SizeFromRules(const model::Board& board, const model::RoutingFacts& facts);
    void CoverStrips(const model::Box& box, std::size_t layer, std::vector<Cover>& covers) const;
    void CoverSide(const model::Box& box, Side side, std::size_t layer, std::vector<Cover>& covers) const;
    void CoverLines(const std::vector<model::Point>& ring, core::Nm grownBy, std::uint64_t layerIndices,
                    std::vector<Cover>& covers) const;
    void CoverLine(model::Point a, model::Point b, core::Nm grownBy, std::uint64_t layerIndices,
                   std::vector<Cover>& covers) const;
    void CoverFixed(std::span<const SearchCopper> fixed, core::Nm clearance,
                    std::vector<Cover>& covers) const;
    // Each edge's room on one side, from covers sorted by side, edge and place.
    [[nodiscard]] std::vector<std::int32_t> RoomFrom(const std::vector<Cover>& covers, Side side) const;
    void SetEdges(std::vector<Cover>& soft, std::vector<Cover>& hard);
    void BlockCells(const model::Board& board, const model::RoutingFacts& facts);
    void BlockKeepout(const model::RuleArea& area, std::uint32_t cell, const model::RoutingFacts& facts);

    core::Nm m_cellNm;
    core::Nm m_pitchNm;
    model::Point m_origin; // the grid's top left corner
    std::int32_t m_columns = 0;
    std::int32_t m_rows = 0;
    std::size_t m_cellCount = 0;
    std::size_t m_layerCount = 0;
    std::vector<std::int32_t> m_roomEast;  // layer * cells + cell
    std::vector<std::int32_t> m_roomSouth; // layer * cells + cell
    std::vector<std::uint8_t> m_wallEast;  // layer * cells + cell
    std::vector<std::uint8_t> m_wallSouth; // layer * cells + cell
    std::vector<std::uint8_t> m_blocked;   // layer * cells + cell
    ViaSites m_viaSites;                   // made last, once the cells are known
};

} // namespace perfboard::solvers
