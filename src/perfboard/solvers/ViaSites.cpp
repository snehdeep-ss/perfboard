#include "perfboard/solvers/ViaSites.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/model/Pose.hpp"
#include "perfboard/model/Regions.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace perfboard::solvers {

namespace {

constexpr std::int64_t k_spotsAcross = 5;                // a 5 x 5 lattice of spots in each cell
constexpr std::int64_t k_middleSpot = k_spotsAcross / 2; // the cell's centre, on the lattice

// Floor division for any signs (C++ rounds toward zero), as RouteGrid's.
std::int64_t FloorDiv(const std::int64_t a, const std::int64_t b) noexcept
{
    const std::int64_t q = a / b;
    return (a % b != 0 && ((a < 0) != (b < 0))) ? q - 1 : q;
}

// A spot on a cell's lattice: its column and row, 0 to k_spotsAcross - 1.
struct Spot
{
    std::int64_t column = 0;
    std::int64_t row = 0;
};

// What a via must keep clear of, near some cells: a box (a pad's copper, or a hole) or a line (a piece of the
// board's outline, or of a keepout that forbids vias).
enum class ObstacleKind : std::uint8_t { k_PadCopper, k_Hole, k_Edge, k_Keepout };

struct Obstacle
{
    ObstacleKind kind = ObstacleKind::k_PadCopper;
    model::Box box; // a box obstacle, or the line's own box
    model::Point a; // a line's ends
    model::Point b;
    std::int64_t clearanceNm = 0; // a pad's net's clearance
};

double Squared(const double value) noexcept
{
    return value * value;
}

// The distances below are in doubles: board coordinates are below 2^31 nm, so their squares (below 2^62) keep
// about 1 nm of precision near the limits checked, far finer than any clearance.

// The distance from `p` to `box` (0 inside it), squared.
double BoxDistanceSquared(const model::Point p, const model::Box& box) noexcept
{
    const auto x = static_cast<double>(p.x.GetValue());
    const auto y = static_cast<double>(p.y.GetValue());
    const double dx = std::max(
        {static_cast<double>(box.min.x.GetValue()) - x, 0.0, x - static_cast<double>(box.max.x.GetValue())});
    const double dy = std::max(
        {static_cast<double>(box.min.y.GetValue()) - y, 0.0, y - static_cast<double>(box.max.y.GetValue())});
    return Squared(dx) + Squared(dy);
}

// The distance from `p` to the line from `a` to `b`, squared.
double LineDistanceSquared(const model::Point p, const model::Point a, const model::Point b) noexcept
{
    const auto ax = static_cast<double>(a.x.GetValue());
    const auto ay = static_cast<double>(a.y.GetValue());
    const double dx = static_cast<double>(b.x.GetValue()) - ax;
    const double dy = static_cast<double>(b.y.GetValue()) - ay;
    const double px = static_cast<double>(p.x.GetValue()) - ax;
    const double py = static_cast<double>(p.y.GetValue()) - ay;
    const double lengthSquared = Squared(dx) + Squared(dy);
    const double t =
        lengthSquared > 0.0 ? std::clamp(((px * dx) + (py * dy)) / lengthSquared, 0.0, 1.0) : 0.0;
    return Squared(px - (t * dx)) + Squared(py - (t * dy));
}

model::Box LineBox(const model::Point a, const model::Point b) noexcept
{
    return {{std::min(a.x, b.x), std::min(a.y, b.y)}, {std::max(a.x, b.x), std::max(a.y, b.y)}};
}

// Every closed ring's pieces as line obstacles of `kind`.
void AddRings(const std::span<const std::vector<model::Point>> rings, const ObstacleKind kind,
              std::vector<Obstacle>& obstacles)
{
    for (const std::vector<model::Point>& ring : rings) {
        for (std::size_t i = 0; i < ring.size(); ++i) {
            const model::Point a = ring[i];
            const model::Point b = ring[(i + 1) % ring.size()];
            obstacles.push_back({kind, LineBox(a, b), a, b, 0});
        }
    }
}

// Everything a via must keep clear of (the file's header): pads' copper, holes, the outline and keepouts that
// forbid vias.
std::vector<Obstacle> Obstacles(const model::Board& board, const model::RoutingFacts& facts)
{
    std::vector<Obstacle> obstacles;
    for (std::uint32_t pad = 0; pad < board.PadCount(); ++pad) {
        const model::PartIndex part = board.GetPart({pad});
        const std::optional<model::NetIndex> net = board.GetNet({pad});
        const std::int64_t clearanceNm = net ? facts.SizesFor(*net, 0).clearance.GetValue() : 0;
        obstacles.push_back({ObstacleKind::k_PadCopper,
                             model::BoxAt(facts.padLibCopper[pad], board.GetPose(part)),
                             {},
                             {},
                             clearanceNm});
    }
    for (std::uint32_t part = 0; part < board.PartCount(); ++part) {
        const model::HoleIndex first = board.GetFirstHole({part});
        for (std::uint32_t i = 0; i < board.GetHoleCount({part}); ++i) {
            obstacles.push_back({ObstacleKind::k_Hole,
                                 model::BoxAt(board.GetHoleLibBox({first.value + i}), board.GetPose({part})),
                                 {},
                                 {},
                                 0});
        }
    }
    AddRings(board.GetOutlineRings(), ObstacleKind::k_Edge, obstacles);
    for (const model::RuleArea& area : board.GetDesignConst().ruleAreas) {
        if (area.noVias) {
            AddRings(area.outlines, ObstacleKind::k_Keepout, obstacles);
        }
    }
    return obstacles;
}

// The obstacles near each cell (those whose box, grown by the farthest reach any via needs, overlaps the
// cell), as one list of indices per cell.
class CellLists
{
public:
    CellLists(const GridFrame& frame, const std::vector<Obstacle>& obstacles, const std::int64_t reachNm)
        : m_first(static_cast<std::size_t>(frame.columns) * static_cast<std::size_t>(frame.rows) + 1, 0)
    {
        // Two passes over the same cells: count each cell's obstacles, then place them.
        const auto eachCell = [&](const Obstacle& obstacle, const auto& visit) {
            const std::int64_t cellNm = frame.cellNm.GetValue();
            const auto clampedColumn = [&](const std::int64_t xNm) {
                return std::clamp<std::int64_t>(FloorDiv(xNm - frame.origin.x.GetValue(), cellNm), 0,
                                                frame.columns - 1);
            };
            const auto clampedRow = [&](const std::int64_t yNm) {
                return std::clamp<std::int64_t>(FloorDiv(yNm - frame.origin.y.GetValue(), cellNm), 0,
                                                frame.rows - 1);
            };
            const std::int64_t c0 = clampedColumn(obstacle.box.min.x.GetValue() - reachNm);
            const std::int64_t c1 = clampedColumn(obstacle.box.max.x.GetValue() + reachNm);
            const std::int64_t r0 = clampedRow(obstacle.box.min.y.GetValue() - reachNm);
            const std::int64_t r1 = clampedRow(obstacle.box.max.y.GetValue() + reachNm);
            for (std::int64_t row = r0; row <= r1; ++row) {
                for (std::int64_t column = c0; column <= c1; ++column) {
                    visit(static_cast<std::size_t>((row * frame.columns) + column));
                }
            }
        };
        for (const Obstacle& obstacle : obstacles) {
            eachCell(obstacle, [&](const std::size_t cell) { ++m_first[cell + 1]; });
        }
        for (std::size_t cell = 1; cell < m_first.size(); ++cell) {
            m_first[cell] += m_first[cell - 1];
        }
        m_items.resize(m_first.back());
        std::vector<std::size_t> next(m_first.begin(), m_first.end() - 1);
        for (std::uint32_t i = 0; i < obstacles.size(); ++i) {
            eachCell(obstacles[i], [&](const std::size_t cell) { m_items[next[cell]++] = i; });
        }
    }

    [[nodiscard]] std::span<const std::uint32_t> Of(const std::size_t cell) const noexcept
    {
        return std::span(m_items).subspan(m_first[cell], m_first[cell + 1] - m_first[cell]);
    }

private:
    std::vector<std::size_t> m_first; // by cell: where its list starts in m_items (one more at the end)
    std::vector<std::uint32_t> m_items;
};

// The lattice's spots, in the order they are tried: nearest the cell's centre first, then by row, then by
// column. Each is (column, row) on the lattice.
std::vector<Spot> SpotOrder()
{
    std::vector<Spot> spots;
    for (std::int64_t row = 0; row < k_spotsAcross; ++row) {
        for (std::int64_t column = 0; column < k_spotsAcross; ++column) {
            spots.push_back({column, row});
        }
    }
    const auto away = [](const Spot& spot) {
        return ((spot.column - k_middleSpot) * (spot.column - k_middleSpot)) +
               ((spot.row - k_middleSpot) * (spot.row - k_middleSpot));
    };
    std::ranges::stable_sort(spots, [&](const auto& a, const auto& b) { return away(a) < away(b); });
    return spots;
}

// Finds each cell's site (the file's header): the lattice's spots, nearest the cell's centre first, each
// checked against the board, the keepouts that forbid vias, and the obstacles near the cell.
class SiteFinder
{
public:
    SiteFinder(const model::Board& board, const model::RoutingFacts& facts, const GridFrame& frame,
               const std::vector<ViaSize>& sizes)
        : m_frame(frame), m_minimums(facts.minimums), m_rings(board.GetOutlineRings()),
          m_areas(board.GetDesignConst().ruleAreas), m_obstacles(Obstacles(board, facts)),
          m_near(frame, m_obstacles, ReachNm(sizes)), m_spots(SpotOrder())
    {
    }

    // The first spot of `cell` where a via of `size` fits, or nothing.
    [[nodiscard]] std::optional<model::Point> Find(const std::size_t cell, const ViaSize& size) const
    {
        const std::int64_t cellNm = m_frame.cellNm.GetValue();
        const auto column = static_cast<std::int64_t>(cell % static_cast<std::size_t>(m_frame.columns));
        const auto row = static_cast<std::int64_t>(cell / static_cast<std::size_t>(m_frame.columns));
        for (const Spot& spot : m_spots) {
            // The middle of the spot's fifth of the cell, each way.
            const model::Point p{core::Nm(m_frame.origin.x.GetValue() + (column * cellNm) +
                                          (cellNm * ((2 * spot.column) + 1) / (2 * k_spotsAcross))),
                                 core::Nm(m_frame.origin.y.GetValue() + (row * cellNm) +
                                          (cellNm * ((2 * spot.row) + 1) / (2 * k_spotsAcross)))};
            if (Fits(p, size, cell)) {
                return p;
            }
        }
        return std::nullopt;
    }

private:
    // How far an obstacle must stay from a via's centre.
    [[nodiscard]] std::int64_t NeedNm(const Obstacle& obstacle, const ViaSize& size) const noexcept
    {
        switch (obstacle.kind) {
        case ObstacleKind::k_PadCopper:
            return size.radiusNm +
                   std::max({size.clearanceNm, obstacle.clearanceNm, m_minimums.clearance.GetValue()});
        case ObstacleKind::k_Hole:
            return std::max(size.radiusNm + m_minimums.holeClearance.GetValue(),
                            size.drillRadiusNm + m_minimums.holeToHole.GetValue());
        case ObstacleKind::k_Edge:
            return size.radiusNm + m_minimums.copperEdgeClearance.GetValue();
        case ObstacleKind::k_Keepout:
            return size.radiusNm;
        }
        return 0;
    }

    // The farthest any obstacle reaches for any of `sizes`: the cell lists keep every obstacle that close.
    [[nodiscard]] std::int64_t ReachNm(const std::vector<ViaSize>& sizes) const noexcept
    {
        std::int64_t reachNm = 0;
        for (const ViaSize& size : sizes) {
            for (const Obstacle& obstacle : m_obstacles) {
                reachNm = std::max(reachNm, NeedNm(obstacle, size));
            }
        }
        return reachNm;
    }

    [[nodiscard]] bool Fits(const model::Point p, const ViaSize& size, const std::size_t cell) const
    {
        if (!m_rings.empty() && !model::IsInsideRings(m_rings, p)) {
            return false;
        }
        const bool isInKeepout = std::ranges::any_of(m_areas, [p](const model::RuleArea& area) {
            const bool isNear = p.x >= area.box.min.x && p.x <= area.box.max.x && p.y >= area.box.min.y &&
                                p.y <= area.box.max.y;
            return area.noVias && isNear && model::IsInsideRings(area.outlines, p);
        });
        return !isInKeepout && std::ranges::all_of(m_near.Of(cell), [&](const std::uint32_t i) {
            const Obstacle& obstacle = m_obstacles[i];
            const bool isLine =
                obstacle.kind == ObstacleKind::k_Edge || obstacle.kind == ObstacleKind::k_Keepout;
            const double distance =
                isLine ? LineDistanceSquared(p, obstacle.a, obstacle.b) : BoxDistanceSquared(p, obstacle.box);
            return distance >= Squared(static_cast<double>(NeedNm(obstacle, size)));
        });
    }

    GridFrame m_frame;
    model::BoardMinimums m_minimums;
    std::span<const std::vector<model::Point>> m_rings;
    std::span<const model::RuleArea> m_areas;
    std::vector<Obstacle> m_obstacles;
    CellLists m_near;
    std::vector<Spot> m_spots;
};

} // namespace

ViaSites::ViaSites(const model::Board& board, const model::RoutingFacts& facts, const GridFrame& frame)
    : m_cellCount(static_cast<std::size_t>(frame.columns) * static_cast<std::size_t>(frame.rows))
{
    PB_PRECONDITION(frame.columns > 0 && frame.rows > 0 && frame.cellNm.GetValue() > 0,
                    "ViaSites: a grid with no cells");
    FindSizes(board, facts);
    m_hasSite.assign(m_sizes.size() * m_cellCount, 0);
    m_site.assign(m_sizes.size() * m_cellCount, {});
    if (m_sizes.empty()) {
        return;
    }
    const SiteFinder finder(board, facts, frame, m_sizes);
    for (std::size_t s = 0; s < m_sizes.size(); ++s) {
        for (std::size_t cell = 0; cell < m_cellCount; ++cell) {
            if (const std::optional<model::Point> site = finder.Find(cell, m_sizes[s])) {
                m_hasSite[(s * m_cellCount) + cell] = 1;
                m_site[(s * m_cellCount) + cell] = *site;
            }
        }
    }
}

void ViaSites::FindSizes(const model::Board& board, const model::RoutingFacts& facts)
{
    m_sizeOfNet.assign(board.NetCount(), k_noVia);
    for (std::uint32_t net = 0; net < board.NetCount(); ++net) {
        if (facts.netCanHaveVias[net] == 0) {
            continue;
        }
        const model::NetSizes& sizes = facts.SizesFor({net}, 0);
        const ViaSize size{sizes.viaDiameter.GetValue() / 2, sizes.viaDrill.GetValue() / 2,
                           sizes.clearance.GetValue()};
        const auto found = std::ranges::find(m_sizes, size);
        m_sizeOfNet[net] = static_cast<std::uint32_t>(found - m_sizes.begin());
        if (found == m_sizes.end()) {
            m_sizes.push_back(size);
        }
    }
}

std::uint32_t ViaSites::GetSizeOf(const model::NetIndex net) const noexcept
{
    PB_PRECONDITION(net.value < m_sizeOfNet.size(), "ViaSites::GetSizeOf: no such net");
    return m_sizeOfNet[net.value];
}

bool ViaSites::HasSite(const std::uint32_t size, const std::uint32_t cell) const noexcept
{
    PB_PRECONDITION(size < m_sizes.size() && cell < m_cellCount, "ViaSites::HasSite: no such size or cell");
    return m_hasSite[(static_cast<std::size_t>(size) * m_cellCount) + cell] != 0;
}

model::Point ViaSites::GetSite(const std::uint32_t size, const std::uint32_t cell) const noexcept
{
    PB_PRECONDITION(HasSite(size, cell), "ViaSites::GetSite: no site there");
    return m_site[(static_cast<std::size_t>(size) * m_cellCount) + cell];
}

} // namespace perfboard::solvers
