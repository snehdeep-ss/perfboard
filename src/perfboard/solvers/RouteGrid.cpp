#include "perfboard/solvers/RouteGrid.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/model/Pose.hpp"
#include "perfboard/model/Regions.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <vector>

namespace perfboard::solvers {

namespace {

constexpr std::int64_t k_minCellNm = 1'000'000; // 1 mm
constexpr std::int64_t k_maxCellNm = 2'000'000; // 2 mm
constexpr std::int64_t k_cellStepNm = 100'000;  // cells come in 0.1 mm steps
constexpr std::int64_t k_minPitchNm = 100'000;  // a pitch below 0.1 mm would be a bug in the facts
constexpr std::int64_t k_tracksAcrossCell = 4;
constexpr std::int64_t k_maxCellsAcross = 4'000; // 4 m at 1 mm cells: no board is that big
constexpr std::int64_t k_piecesPerCell = 4;      // a hard line is cut into quarter-cell pieces

// Floor division for any signs (C++ rounds toward zero).
std::int64_t FloorDiv(const std::int64_t a, const std::int64_t b) noexcept
{
    const std::int64_t q = a / b;
    return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q;
}

model::Box Grown(const model::Box& box, const core::Nm by) noexcept
{
    return {{box.min.x - by, box.min.y - by}, {box.max.x + by, box.max.y + by}};
}

// The box around every pad's position; a point at the origin for a board with no pads.
model::Box PadsBox(const model::Board& board) noexcept
{
    if (board.PadCount() == 0) {
        return {};
    }
    model::Box box{board.GetBoardPosition({0}), board.GetBoardPosition({0})};
    for (std::uint32_t pad = 1; pad < board.PadCount(); ++pad) {
        const model::Point at = board.GetBoardPosition({pad});
        box = {{std::min(box.min.x, at.x), std::min(box.min.y, at.y)},
               {std::max(box.max.x, at.x), std::max(box.max.y, at.y)}};
    }
    return box;
}

// The layer indices (bit i: the facts' copper layer i) whose KiCad number is in `kicadLayers`.
std::uint64_t IndexMask(const std::uint64_t kicadLayers, const model::RoutingFacts& facts) noexcept
{
    std::uint64_t mask = 0;
    for (std::size_t i = 0; i < facts.copperLayers.size(); ++i) {
        const auto number = static_cast<unsigned>(facts.copperLayers[i].number);
        mask |= ((kicadLayers >> number) & 1U) << i;
    }
    return mask;
}

std::uint64_t IndicesNamed(const std::vector<std::string>& names, const model::RoutingFacts& facts) noexcept
{
    std::uint64_t mask = 0;
    for (std::size_t i = 0; i < facts.copperLayers.size(); ++i) {
        if (std::ranges::find(names, facts.copperLayers[i].name) != names.end()) {
            mask |= std::uint64_t{1} << i;
        }
    }
    return mask;
}

} // namespace

RouteGrid::RouteGrid(const model::Board& board, const model::RoutingFacts& facts,
                     const std::span<const SearchCopper> fixed)
    : m_layerCount(facts.copperLayers.size())
{
    model::CheckRoutingFacts(facts, board);
    PB_ASSERT_ALWAYS(m_layerCount <= 64, "RouteGrid: more copper layers than a mask holds");
    SizeFromRules(board, facts);
    std::vector<Cover> soft;
    std::vector<Cover> hard;
    const core::Nm clearance = facts.minimums.clearance;
    for (std::uint32_t pad = 0; pad < board.PadCount(); ++pad) {
        const model::Box copper = model::BoxAt(facts.padLibCopper[pad], board.GetPose(board.GetPart({pad})));
        const model::Box grown = Grown(copper, clearance);
        const std::uint64_t layers = IndexMask(facts.padCopperLayers[pad], facts);
        for (std::size_t layer = 0; layer < m_layerCount; ++layer) {
            if (((layers >> layer) & 1U) != 0) {
                CoverStrips(grown, layer, soft);
            }
        }
    }
    for (std::uint32_t part = 0; part < board.PartCount(); ++part) {
        const model::HoleIndex first = board.GetFirstHole({part});
        for (std::uint32_t i = 0; i < board.GetHoleCount({part}); ++i) {
            const model::Box hole =
                model::BoxAt(board.GetHoleLibBox({first.value + i}), board.GetPose({part}));
            const model::Box grown = Grown(hole, clearance);
            for (std::size_t layer = 0; layer < m_layerCount; ++layer) { // a hole goes through every layer
                CoverStrips(grown, layer, soft);
            }
        }
    }
    CoverFixed(fixed, clearance, soft);
    const std::uint64_t everyLayer =
        m_layerCount == 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << m_layerCount) - 1;
    for (const std::vector<model::Point>& ring : board.GetOutlineRings()) {
        CoverLines(ring, facts.minimums.copperEdgeClearance, everyLayer, hard);
    }
    for (const model::RuleArea& area : board.GetDesignConst().ruleAreas) {
        for (const std::vector<model::Point>& outline : area.outlines) {
            if (area.noTracks) {
                CoverLines(outline, core::Nm(0), IndicesNamed(area.layers, facts), hard);
            }
        }
    }
    SetEdges(soft, hard);
    BlockCells(board, facts);
    m_viaSites = ViaSites(board, facts, GridFrame{m_origin, m_cellNm, m_columns, m_rows});
}

void RouteGrid::SizeFromRules(const model::Board& board, const model::RoutingFacts& facts)
{
    std::vector<std::int64_t> pitchesNm;
    for (std::uint32_t net = 0; net < board.NetCount(); ++net) {
        if (!board.GetNetPads({net}).empty()) {
            const model::NetSizes& sizes = facts.SizesFor({net}, 0);
            pitchesNm.push_back((sizes.trackWidth + sizes.clearance).GetValue());
        }
    }
    std::int64_t pitchNm = (facts.minimums.trackWidth + facts.minimums.clearance).GetValue();
    if (!pitchesNm.empty()) {
        const auto middle = static_cast<std::ptrdiff_t>((pitchesNm.size() - 1) / 2); // the lower median
        std::ranges::nth_element(pitchesNm, pitchesNm.begin() + middle);
        pitchNm = pitchesNm[static_cast<std::size_t>(middle)];
    }
    m_pitchNm = core::Nm(std::max(pitchNm, k_minPitchNm));
    const std::int64_t steps =
        ((k_tracksAcrossCell * m_pitchNm.GetValue()) + k_cellStepNm - 1) / k_cellStepNm;
    m_cellNm = core::Nm(std::clamp(steps * k_cellStepNm, k_minCellNm, k_maxCellNm));
    model::Box extent = PadsBox(board);
    if (const std::optional<model::Box> outline = board.GetOutlineBox()) {
        extent = *outline;
    }
    m_origin = extent.min;
    const auto count = [this](const core::Nm lengthNm) { // cells to cover it, at least one
        const std::int64_t cellNm = m_cellNm.GetValue();
        return std::max<std::int64_t>(1, (lengthNm.GetValue() + cellNm - 1) / cellNm);
    };
    const std::int64_t columns = count(extent.max.x - extent.min.x);
    const std::int64_t rows = count(extent.max.y - extent.min.y);
    PB_ASSERT_ALWAYS(columns <= k_maxCellsAcross && rows <= k_maxCellsAcross,
                     "RouteGrid: the board is bigger than any board (a broken outline?)");
    m_columns = static_cast<std::int32_t>(columns);
    m_rows = static_cast<std::int32_t>(rows);
    m_cellCount = static_cast<std::size_t>(columns * rows);
}

// Each edge strip `box` lies in on `layer`, with the stretch of the strip it covers across the way a move
// runs. An east edge's strip runs from its cell's centre to the next column's (x) over the cell's row (y); a
// south edge's from its cell's centre to the next row's (y) over the cell's column (x).
void RouteGrid::CoverStrips(const model::Box& box, const std::size_t layer, std::vector<Cover>& covers) const
{
    for (const Side side : {Side::k_East, Side::k_South}) {
        CoverSide(box, side, layer, covers);
    }
}

// The strips of one side: CoverStrips's work for east or south edges.
void RouteGrid::CoverSide(const model::Box& box, const Side side, const std::size_t layer,
                          std::vector<Cover>& covers) const
{
    const std::int64_t sizeNm = m_cellNm.GetValue();
    const bool isSouth = side == Side::k_South;
    // Along the move (strips sit half a cell in) and across it (each strip's lane), from the grid's
    // origin.
    const std::int64_t alongLoNm = (isSouth ? box.min.y - m_origin.y : box.min.x - m_origin.x).GetValue();
    const std::int64_t alongHiNm = (isSouth ? box.max.y - m_origin.y : box.max.x - m_origin.x).GetValue();
    const std::int64_t acrossLoNm = (isSouth ? box.min.x - m_origin.x : box.min.y - m_origin.y).GetValue();
    const std::int64_t acrossHiNm = (isSouth ? box.max.x - m_origin.x : box.max.y - m_origin.y).GetValue();
    const std::int64_t strips = (isSouth ? m_rows : m_columns) - 1; // one fewer strip than cells
    const std::int64_t lanes = isSouth ? m_columns : m_rows;
    // Strip k covers [k + 1/2, k + 3/2] cells along: it meets the box if it starts before the box ends
    // and ends after the box starts.
    const std::int64_t firstStrip =
        std::max<std::int64_t>(0, FloorDiv((2 * alongLoNm) - (3 * sizeNm) + (2 * sizeNm) - 1, 2 * sizeNm));
    const std::int64_t lastStrip =
        std::min<std::int64_t>(strips - 1, FloorDiv((2 * alongHiNm) - sizeNm, 2 * sizeNm));
    const std::int64_t firstLane = std::max<std::int64_t>(0, FloorDiv(acrossLoNm, sizeNm));
    const std::int64_t lastLane = std::min<std::int64_t>(lanes - 1, FloorDiv(acrossHiNm, sizeNm));
    for (std::int64_t strip = firstStrip; strip <= lastStrip; ++strip) {
        for (std::int64_t lane = firstLane; lane <= lastLane; ++lane) {
            const std::int64_t fromNm = std::max(acrossLoNm, lane * sizeNm);
            const std::int64_t toNm = std::min(acrossHiNm, (lane + 1) * sizeNm);
            const std::int64_t cell = isSouth ? (strip * m_columns) + lane : (lane * m_columns) + strip;
            if (toNm >= fromNm) {
                covers.push_back(
                    {side, (layer * m_cellCount) + static_cast<std::size_t>(cell), fromNm, toNm});
            }
        }
    }
}

// A ring's lines as covers on the layers in `layerIndices`, each line cut into pieces no longer than a
// quarter cell on either axis (so a slanted line's box stays small), each piece's box grown by `grownBy`.
void RouteGrid::CoverLines(const std::vector<model::Point>& ring, const core::Nm grownBy,
                           const std::uint64_t layerIndices, std::vector<Cover>& covers) const
{
    for (std::size_t i = 0; i < ring.size(); ++i) {
        CoverLine(ring[i], ring[(i + 1) % ring.size()], grownBy, layerIndices, covers);
    }
}

// One line from `a` to `b` as covers on the layers in `layerIndices`, cut into pieces no longer than a
// quarter cell on either axis, each piece's box grown by `grownBy`.
void RouteGrid::CoverLine(const model::Point a, const model::Point b, const core::Nm grownBy,
                          const std::uint64_t layerIndices, std::vector<Cover>& covers) const
{
    const std::int64_t pieceNm = std::max<std::int64_t>(1, m_cellNm.GetValue() / k_piecesPerCell);
    const std::int64_t dxNm = (b.x - a.x).GetValue();
    const std::int64_t dyNm = (b.y - a.y).GetValue();
    const std::int64_t pieces =
        std::max<std::int64_t>(1, (std::max(std::abs(dxNm), std::abs(dyNm)) + pieceNm - 1) / pieceNm);
    for (std::int64_t k = 0; k < pieces; ++k) {
        const model::Point p{a.x + core::Nm((dxNm * k) / pieces), a.y + core::Nm((dyNm * k) / pieces)};
        const model::Point q{a.x + core::Nm((dxNm * (k + 1)) / pieces),
                             a.y + core::Nm((dyNm * (k + 1)) / pieces)};
        const model::Box piece{{std::min(p.x, q.x), std::min(p.y, q.y)},
                               {std::max(p.x, q.x), std::max(p.y, q.y)}};
        for (std::size_t layer = 0; layer < m_layerCount; ++layer) {
            if (((layerIndices >> layer) & 1U) != 0) {
                CoverStrips(Grown(piece, grownBy), layer, covers);
            }
        }
    }
}

// The board's own copper a route keeps (M7b-T11): soft covers, grown by half the piece's width and
// `clearance`; a track on its layer, a via on every layer.
void RouteGrid::CoverFixed(const std::span<const SearchCopper> fixed, const core::Nm clearance,
                           std::vector<Cover>& covers) const
{
    for (const SearchCopper& piece : fixed) {
        const core::Nm grownBy = core::Nm(piece.widthNm.GetValue() / 2) + clearance;
        if (piece.kind == CopperKind::k_Via) {
            for (std::size_t layer = 0; layer < m_layerCount; ++layer) {
                CoverStrips(Grown({piece.a, piece.a}, grownBy), layer, covers);
            }
        } else if (piece.layer < m_layerCount) {
            CoverLine(piece.a, piece.b, grownBy, std::uint64_t{1} << piece.layer, covers);
        }
    }
}

// Each strip's room on one side: the gaps its covers leave across it, each in whole tracks of the usual
// pitch.
std::vector<std::int32_t> RouteGrid::RoomFrom(const std::vector<Cover>& covers, const Side side) const
{
    const std::int64_t sizeNm = m_cellNm.GetValue();
    const std::int64_t pitchNm = m_pitchNm.GetValue();
    std::vector<std::int32_t> room(m_cellCount * m_layerCount, static_cast<std::int32_t>(sizeNm / pitchNm));
    for (std::size_t i = 0; i < covers.size();) {
        const Cover& first = covers[i];
        const std::size_t cell = first.index % m_cellCount;
        const std::int64_t laneNm =
            static_cast<std::int64_t>(side == Side::k_East ? cell / static_cast<std::size_t>(m_columns)
                                                           : cell % static_cast<std::size_t>(m_columns)) *
            sizeNm;
        std::int64_t tracks = 0;
        std::int64_t freeFromNm = laneNm; // where the current gap starts
        for (; i < covers.size() && covers[i].side == first.side && covers[i].index == first.index; ++i) {
            if (covers[i].fromNm > freeFromNm) {
                tracks += (covers[i].fromNm - freeFromNm) / pitchNm;
            }
            freeFromNm = std::max(freeFromNm, covers[i].toNm);
        }
        tracks += std::max<std::int64_t>(0, laneNm + sizeNm - freeFromNm) / pitchNm;
        if (first.side == side) {
            room[first.index] = static_cast<std::int32_t>(tracks);
        }
    }
    return room;
}

// Room across each edge (soft and hard covers both take it) and walls (hard covers leave none). The last
// column's east edges and the last row's south edges lead off the grid: walls.
void RouteGrid::SetEdges(std::vector<Cover>& soft, std::vector<Cover>& hard)
{
    soft.insert(soft.end(), hard.begin(), hard.end());
    std::ranges::sort(soft);
    std::ranges::sort(hard);
    m_roomEast = RoomFrom(soft, Side::k_East);
    m_roomSouth = RoomFrom(soft, Side::k_South);
    const std::vector<std::int32_t> hardEast = RoomFrom(hard, Side::k_East);
    const std::vector<std::int32_t> hardSouth = RoomFrom(hard, Side::k_South);
    m_wallEast.assign(m_roomEast.size(), 0);
    m_wallSouth.assign(m_roomSouth.size(), 0);
    for (std::size_t index = 0; index < m_roomEast.size(); ++index) {
        const std::size_t cell = index % m_cellCount;
        const bool isLastColumn =
            cell % static_cast<std::size_t>(m_columns) + 1 == static_cast<std::size_t>(m_columns);
        const bool isLastRow =
            cell / static_cast<std::size_t>(m_columns) + 1 == static_cast<std::size_t>(m_rows);
        m_roomEast[index] = isLastColumn ? 0 : m_roomEast[index];
        m_roomSouth[index] = isLastRow ? 0 : m_roomSouth[index];
        m_wallEast[index] = (isLastColumn || hardEast[index] == 0) ? 1 : 0;
        m_wallSouth[index] = (isLastRow || hardSouth[index] == 0) ? 1 : 0;
    }
}

// Walls: cells off the board, planes, the cells of keepouts that forbid tracks (on their layers). Where a via
// fits (keepouts that forbid vias too) is ViaSites'.
void RouteGrid::BlockCells(const model::Board& board, const model::RoutingFacts& facts)
{
    m_blocked.assign(m_cellCount * m_layerCount, 0);
    const auto rings = board.GetOutlineRings();
    for (std::uint32_t cell = 0; cell < m_cellCount; ++cell) {
        const model::Point centre = GetCellCentre(cell);
        const bool isOffBoard = !rings.empty() && !model::IsInsideRings(rings, centre);
        for (std::size_t layer = 0; layer < m_layerCount; ++layer) {
            if (isOffBoard || facts.copperLayers[layer].isClosedToTracks) {
                m_blocked[(layer * m_cellCount) + cell] = 1;
            }
        }
        for (const model::RuleArea& area : board.GetDesignConst().ruleAreas) {
            const bool isNear = centre.x >= area.box.min.x && centre.x <= area.box.max.x &&
                                centre.y >= area.box.min.y && centre.y <= area.box.max.y;
            if (area.noTracks && isNear && model::IsInsideRings(area.outlines, centre)) {
                BlockKeepout(area, cell, facts);
            }
        }
    }
}

// A keepout that forbids tracks over `cell`: a wall on its layers.
void RouteGrid::BlockKeepout(const model::RuleArea& area, const std::uint32_t cell,
                             const model::RoutingFacts& facts)
{
    const std::uint64_t layers = IndicesNamed(area.layers, facts);
    for (std::size_t layer = 0; layer < m_layerCount; ++layer) {
        if (((layers >> layer) & 1U) != 0) {
            m_blocked[(layer * m_cellCount) + cell] = 1;
        }
    }
}

std::uint32_t RouteGrid::CellAt(const model::Point point) const noexcept
{
    const std::int64_t sizeNm = m_cellNm.GetValue();
    const auto column =
        std::clamp<std::int64_t>(FloorDiv((point.x - m_origin.x).GetValue(), sizeNm), 0, m_columns - 1);
    const auto row =
        std::clamp<std::int64_t>(FloorDiv((point.y - m_origin.y).GetValue(), sizeNm), 0, m_rows - 1);
    return static_cast<std::uint32_t>((row * m_columns) + column);
}

model::Point RouteGrid::GetCellCentre(const std::uint32_t cell) const noexcept
{
    PB_PRECONDITION(cell < m_cellCount, "RouteGrid: no such cell");
    const std::int64_t sizeNm = m_cellNm.GetValue();
    const std::int64_t column = cell % static_cast<std::uint32_t>(m_columns);
    const std::int64_t row = cell / static_cast<std::uint32_t>(m_columns);
    return {m_origin.x + core::Nm((column * sizeNm) + (sizeNm / 2)),
            m_origin.y + core::Nm((row * sizeNm) + (sizeNm / 2))};
}

std::int32_t RouteGrid::GetRoomEast(const std::uint32_t cell, const std::size_t layer) const noexcept
{
    PB_PRECONDITION(cell < m_cellCount && layer < m_layerCount, "RouteGrid: no such cell or layer");
    return m_roomEast[(layer * m_cellCount) + cell];
}

std::int32_t RouteGrid::GetRoomSouth(const std::uint32_t cell, const std::size_t layer) const noexcept
{
    PB_PRECONDITION(cell < m_cellCount && layer < m_layerCount, "RouteGrid: no such cell or layer");
    return m_roomSouth[(layer * m_cellCount) + cell];
}

bool RouteGrid::IsWallEast(const std::uint32_t cell, const std::size_t layer) const noexcept
{
    PB_PRECONDITION(cell < m_cellCount && layer < m_layerCount, "RouteGrid: no such cell or layer");
    return m_wallEast[(layer * m_cellCount) + cell] != 0;
}

bool RouteGrid::IsWallSouth(const std::uint32_t cell, const std::size_t layer) const noexcept
{
    PB_PRECONDITION(cell < m_cellCount && layer < m_layerCount, "RouteGrid: no such cell or layer");
    return m_wallSouth[(layer * m_cellCount) + cell] != 0;
}

bool RouteGrid::IsBlocked(const std::uint32_t cell, const std::size_t layer) const noexcept
{
    PB_PRECONDITION(cell < m_cellCount && layer < m_layerCount, "RouteGrid: no such cell or layer");
    return m_blocked[(layer * m_cellCount) + cell] != 0;
}

} // namespace perfboard::solvers
