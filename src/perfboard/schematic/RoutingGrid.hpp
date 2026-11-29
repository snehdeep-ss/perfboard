// RoutingGrid: what closes each point of a page's grid to the wire router (M8b2-T5; the lead's rules: T2.8
// rules 1 to 6 in docs/plan/milestones/M8b2-readable-drawing.md, and T2.9 A5 for rooms and label boxes). H2's
// area only, of the sheet's own page (Q103 a; BACKLOG B868): from (12.7 mm, 12.7 mm) on the 1.27 mm grid,
// A3's 311 x 191 points, A2's 441 x 281 or A1's 641 x 421 (SchematicPage.hpp). Plain data, no KiCad.
//
// The caller puts in everything that is on the page before any net is routed: every wall, every net's
// connection points (pin ends, wire ends, bends, junctions, label points, power symbols' points), every net's
// wires, every room's lane points and every label's box. The router reads it, and adds each wire it draws.
//
// Nets are named by their text. The empty name is "no net": an open pin or a pin marked no-connect, which is
// another net to every net (T2.8 rule 3); it is never routed. Each point keeps, for each kind of thing, the
// one net that has it there, or "many nets" when two different nets do (closed to every net). What the grid
// holds does not depend on the order things were put in.
#pragma once

#include "perfboard/schematic/Readability.hpp"
#include "perfboard/schematic/SchematicGeometry.hpp"
#include "perfboard/schematic/SchematicPage.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::schematic {

// What a point holds of one kind: no net, one net (its id, 0 and up) or several.
inline constexpr std::int32_t k_gridNoNet = -1;
inline constexpr std::int32_t k_gridManyNets = -2;

class RoutingGrid
{
public:
    // The grid of `page`'s drawing area. The page is always named (B881 item 6): a grid made with no page
    // would be A3's on a sheet of A2 or A1 (B868).
    explicit RoutingGrid(PageSize page);

    // The page's grid points across and down (A3: 311 x 191).
    [[nodiscard]] std::int32_t Columns() const noexcept { return m_columns; }
    [[nodiscard]] std::int32_t Rows() const noexcept { return m_rows; }
    // The index of a point of the area (row x Columns() + column), or none when it is off the grid or
    // outside.
    [[nodiscard]] std::optional<std::int32_t> IndexOf(PointNm point) const noexcept;
    [[nodiscard]] PointNm PointOf(std::int32_t index) const noexcept;
    [[nodiscard]] std::int32_t PointCount() const noexcept { return m_columns * m_rows; }

    // Rule 2: every grid point inside the box or on its edge is closed to every net (a symbol's body box, a
    // text box rounded out to the grid, a power symbol's body, a sheet symbol, a no-connect flag). Clipped to
    // the area.
    void AddWall(const ScoredBoxNm& box);
    // Opens one point a wall closed (nothing else it holds changes). Only for the step's search for a moved
    // label or power symbol (T2.11 rules 5b and 5d; BACKLOG B919): a point closed by a text box rounded out
    // to the grid, which the exact box leaves free. Outside the area: nothing.
    void OpenWall(PointNm point);
    // Rule 3: a connection point of `net` (empty: an open pin). Outside the area: nothing to close.
    void AddConnectionPoint(PointNm point, std::string_view net);
    // Rule 6, A5: a lane point of a room of `net`; it belongs to that pin's room and to no other.
    void Reserve(PointNm point, std::string_view net);
    // A5: a label's box, measured, not rounded: every grid point it covers (its edge too) is closed to every
    // other net, unless the point is a lane point of a room (a lane point belongs to its own pin only).
    void AddLabelBox(const ScoredBoxNm& box, std::string_view net);
    // A wire of `net` along x or y with both ends on the grid (else it throws, RequireGridWire): its two ends
    // become connection points of the net, its inner points carry the net along the wire's axis (rules 4 and
    // 5). Parts outside the area are left out.
    void AddWire(std::string_view net, PointNm aNm, PointNm bNm);

    // The id of a net the grid knows, or k_gridNoNet.
    [[nodiscard]] std::int32_t FindNetId(std::string_view net) const;

    // What a point holds (by an index from IndexOf): k_gridNoNet, a net's id, or k_gridManyNets.
    [[nodiscard]] bool IsWall(std::int32_t index) const noexcept { return CellAt(index).isWall; }
    [[nodiscard]] std::int32_t ConnectionNet(std::int32_t index) const noexcept
    {
        return CellAt(index).connection;
    }
    [[nodiscard]] std::int32_t RoomNet(std::int32_t index) const noexcept { return CellAt(index).room; }
    [[nodiscard]] std::int32_t LabelNet(std::int32_t index) const noexcept { return CellAt(index).label; }
    // The net of a wire that passes through the point along x (WireAlongX) or along y, the point being an
    // inner point of that wire.
    [[nodiscard]] std::int32_t WireAlongX(std::int32_t index) const noexcept
    {
        return CellAt(index).wireAlongX;
    }
    [[nodiscard]] std::int32_t WireAlongY(std::int32_t index) const noexcept
    {
        return CellAt(index).wireAlongY;
    }

private:
    // What one point holds, kept together so that the search reads one cache line a point.
    struct Cell
    {
        std::int32_t connection = k_gridNoNet;
        std::int32_t room = k_gridNoNet;
        std::int32_t label = k_gridNoNet;
        std::int32_t wireAlongX = k_gridNoNet;
        std::int32_t wireAlongY = k_gridNoNet;
        bool isWall = false;
    };

    [[nodiscard]] const Cell& CellAt(std::int32_t index) const noexcept
    {
        return m_cells[static_cast<std::size_t>(index)];
    }
    [[nodiscard]] Cell& CellAt(std::int32_t index) noexcept
    {
        return m_cells[static_cast<std::size_t>(index)];
    }
    std::int32_t NetId(std::string_view net);
    // Every grid point of the area inside the box or on its edge, handed to `mark` by its index.
    void MarkBox(const ScoredBoxNm& box, const std::function<void(std::int32_t)>& mark) const;

    std::int32_t m_columns = 0;
    std::int32_t m_rows = 0;
    std::map<std::string, std::int32_t, std::less<>> m_netIds;
    std::vector<Cell> m_cells;
};

} // namespace perfboard::schematic
