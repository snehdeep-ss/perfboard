// ViaSites (M7-T12e, the M7 plan's "M7-T12e rule"): where a through via fits in each cell of a RouteGrid,
// from the board model and its routing facts, no KiCad. The global plan changes layer only in a cell with a
// site for the net's via, and the drawing places the via there (docs/research/loom-vs-freerouting.md, cause
// 1: the plan asked for vias inside IC pin rows, and a via that doesn't fit drops the whole connection).
//
// - Sizes: one map per via size, a net's via diameter and drill and its clearance (RoutingFacts::SizesFor on
//   the first copper layer). Every net that may have vias gets the map for its size, one with no pads too
//   (harmless: such a net never routes); a net that may have none has no map.
// - Sites: one per cell, or none. A cell's spots are a 5 x 5 lattice (each at the middle of a fifth of the
//   cell each way), tried nearest the cell's centre first (ties: by row, then by column); the site is the
//   first spot where the via fits.
// - Fit: the via's copper (a circle of half its diameter) keeps max(its clearance, the pad's net's clearance,
//   the board's minimum) from every pad's copper box, on any layer and of any net (no via in a pad, its own
//   net's either); it keeps the board's hole clearance from every hole, and its hole keeps the board's
//   hole-to-hole distance; its centre is on the board and its copper keeps the copper-to-edge clearance from
//   the outline; and its copper is clear of every keepout that forbids vias.
// - Not seen: the board's own locked copper (not in the model) and the tracks Loom draws; the drawing's snap
//   and KiCad's router still handle those. A pad's copper box is a little larger than a round pad, which only
//   keeps a via further away.
//
// Built once per job (RouteGrid makes it); read-only afterwards, so many threads may read it.

#pragma once

#include "perfboard/core/Units.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/model/Routing.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace perfboard::solvers {

// Where a RouteGrid's cells lie: the grid's top left corner, the cell size, and how many cells across and
// down.
struct GridFrame
{
    model::Point origin;
    core::Nm cellNm;
    std::int32_t columns = 0;
    std::int32_t rows = 0;
};

// A via size (M7-T12e): the via's radius, its drill's radius, and its clearance, in nm.
struct ViaSize
{
    std::int64_t radiusNm = 0;
    std::int64_t drillRadiusNm = 0;
    std::int64_t clearanceNm = 0;

    bool operator==(const ViaSize&) const = default;
};

class ViaSites
{
public:
    // GetSizeOf for a net that may have no via.
    static constexpr std::uint32_t k_noVia = ~std::uint32_t{0};

    // No sites at all, no sizes: what a RouteGrid holds until its constructor makes its own.
    ViaSites() = default;
    // `facts` must be checked for `board` (model::CheckRoutingFacts, as RouteGrid does first).
    ViaSites(const model::Board& board, const model::RoutingFacts& facts, const GridFrame& frame);

    // The map for `net`'s via size, or k_noVia.
    [[nodiscard]] std::uint32_t GetSizeOf(model::NetIndex net) const noexcept;
    [[nodiscard]] std::size_t GetSizeCount() const noexcept { return m_sizes.size(); }
    // Whether a via of size `size` (not k_noVia) fits somewhere in `cell`, and where.
    [[nodiscard]] bool HasSite(std::uint32_t size, std::uint32_t cell) const noexcept;
    [[nodiscard]] model::Point GetSite(std::uint32_t size, std::uint32_t cell) const noexcept;

private:
    void FindSizes(const model::Board& board, const model::RoutingFacts& facts);

    std::size_t m_cellCount = 0;
    std::vector<ViaSize> m_sizes;
    std::vector<std::uint32_t> m_sizeOfNet; // by net
    std::vector<std::uint8_t> m_hasSite;    // size * cells + cell
    std::vector<model::Point> m_site;       // size * cells + cell
};

} // namespace perfboard::solvers
