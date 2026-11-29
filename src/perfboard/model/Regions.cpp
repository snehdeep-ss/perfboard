#include "perfboard/model/Regions.hpp"

#include "perfboard/model/Pose.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace perfboard::model {

namespace {

// 128-bit integers (a GCC and Clang extension), so the cross products of 32-bit coordinates can't overflow.
__extension__ using Int128 = __int128;

// The cross product of (b - a) and (p - a): > 0 left of a→b, < 0 right, 0 on its line.
Int128 Cross(const Point& a, const Point& b, const Point& p) noexcept
{
    return Int128{(b.x - a.x).GetValue()} * (p.y - a.y).GetValue() -
           Int128{(b.y - a.y).GetValue()} * (p.x - a.x).GetValue();
}

bool IsOnSegment(const Point& a, const Point& b, const Point& p) noexcept
{
    return Cross(a, b, p) == 0 && std::min(a.x, b.x) <= p.x && p.x <= std::max(a.x, b.x) &&
           std::min(a.y, b.y) <= p.y && p.y <= std::max(a.y, b.y);
}

// Points in doubled coordinates (each one twice the board's), so a box's exact middle is a whole point.
Point Doubled(const Point& p) noexcept
{
    return {p.x + p.x, p.y + p.y};
}

// The box's exact middle, in doubled coordinates.
Point Middle(const Box& box) noexcept
{
    return {box.min.x + box.max.x, box.min.y + box.max.y};
}

bool HasInside(const Box& box) noexcept
{
    return box.min.x < box.max.x && box.min.y < box.max.y;
}

// Calls visit(a, b) for each edge until one call returns true; true if one did. Rings are closed (the last
// point joins the first); a ring of fewer than 3 points has no edges.
template <typename TVisit>
bool AnyEdgeOf(const std::span<const std::vector<Point>> rings, const TVisit& visit) noexcept
{
    for (const std::vector<Point>& ring : rings) {
        if (ring.size() < 3) {
            continue;
        }
        for (std::size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
            if (visit(ring[j], ring[i])) {
                return true;
            }
        }
    }
    return false;
}

template <typename TVisit> bool AnyEdgeOf(const std::span<const Segment> edges, const TVisit& visit) noexcept
{
    return std::ranges::any_of(edges, [&visit](const Segment& edge) { return visit(edge.a, edge.b); });
}

// Whether the point (in doubled coordinates) is on an edge or inside an odd number of the edges' rings: each
// edge that crosses the horizontal line through the point on one side flips it (the even-odd rule).
template <typename TEdges> bool IsInDoubled(const TEdges& edges, const Point& doubled) noexcept
{
    bool isInside = false;
    const bool isOnEdge = AnyEdgeOf(edges, [&](const Point& from, const Point& to) {
        const Point a = Doubled(from);
        const Point b = Doubled(to);
        if (IsOnSegment(a, b, doubled)) {
            return true;
        }
        // The edge crosses the line, and the point is left of an upward edge or right of a downward one.
        if ((a.y > doubled.y) != (b.y > doubled.y) && (b.y > a.y) == (Cross(a, b, doubled) > 0)) {
            isInside = !isInside;
        }
        return false;
    });
    return isOnEdge || isInside;
}

// A fraction num / den with den > 0, compared exactly.
struct Fraction
{
    Int128 num;
    Int128 den;
};

bool IsLess(const Fraction& a, const Fraction& b) noexcept
{
    return a.num * b.den < b.num * a.den;
}

// Where along a→b (t from 0 to 1) the segment is inside the box: the slab of one axis gives the interval
// (low, high) of t; `isEmpty` if the segment runs parallel to that axis outside the slab (parallel inside it:
// (-1, 2), which holds every t of the segment). Open: the slab's edges are left out (for "crosses the box's
// inside"); closed: kept (for "touches the box").
struct Slab
{
    Fraction low{0, 1};
    Fraction high{0, 1};
    bool isEmpty = false;
};

Slab SlabOf(const std::int64_t start, const std::int64_t delta, const std::int64_t min,
            const std::int64_t max, const bool isOpen) noexcept
{
    if (delta == 0) {
        const bool isIn = isOpen ? (min < start && start < max) : (min <= start && start <= max);
        return {{-1, 1}, {2, 1}, !isIn};
    }
    const Fraction a{Int128{min} - start, Int128{delta}};
    const Fraction b{Int128{max} - start, Int128{delta}};
    if (delta > 0) {
        return {a, b};
    }
    return {{-b.num, -b.den}, {-a.num, -a.den}};
}

// Whether segment a→b meets the box: its open inside (`isOpen`), or the closed box.
bool SegmentMeetsBox(const Point& a, const Point& b, const Box& box, const bool isOpen) noexcept
{
    const Slab x =
        SlabOf(a.x.GetValue(), (b.x - a.x).GetValue(), box.min.x.GetValue(), box.max.x.GetValue(), isOpen);
    const Slab y =
        SlabOf(a.y.GetValue(), (b.y - a.y).GetValue(), box.min.y.GetValue(), box.max.y.GetValue(), isOpen);
    if (x.isEmpty || y.isEmpty) {
        return false;
    }
    // The interval of t where both hold, against t in [0, 1].
    const Fraction zero{0, 1};
    const Fraction one{1, 1};
    const Fraction low = IsLess(x.low, y.low) ? y.low : x.low;
    const Fraction high = IsLess(x.high, y.high) ? x.high : y.high;
    if (isOpen) {
        return IsLess(low, high) && IsLess(low, one) && IsLess(zero, high);
    }
    return !IsLess(high, low) && !IsLess(one, low) && !IsLess(high, zero);
}

template <typename TEdges>
bool AnyEdgeMeetsBox(const TEdges& edges, const Box& box, const bool isOpen) noexcept
{
    return AnyEdgeOf(edges,
                     [&](const Point& a, const Point& b) { return SegmentMeetsBox(a, b, box, isOpen); });
}

// Whether every point of the closed box is in the region `isIn` tests (points in doubled coordinates), given
// the region's edges: see the header.
template <typename TEdges, typename TIsIn>
bool IsBoxIn(const TEdges& edges, const Box& box, const TIsIn& isIn) noexcept
{
    if (!HasInside(box)) {
        return isIn(Doubled(box.min)) && isIn(Doubled(box.max)) && isIn(Middle(box));
    }
    return !AnyEdgeMeetsBox(edges, box, /* isOpen */ true) && isIn(Middle(box));
}

// Inside one of the area's outlines (each tested alone: the area is their union).
bool IsInAreaDoubled(const RuleArea& area, const Point& doubled) noexcept
{
    return std::ranges::any_of(area.outlines, [&doubled](const std::vector<Point>& outline) {
        return IsInDoubled(std::span(&outline, 1), doubled);
    });
}

std::array<Point, 4> Corners(const Box& box) noexcept
{
    return {box.min, Point{box.max.x, box.min.y}, box.max, Point{box.min.x, box.max.y}};
}

// The cell size: as asked (at least 1 nm), or larger so neither side needs more than k_maxCellsPerSide cells
// (as OverlapGrid's).
std::int64_t CellSize(const Box& area, const core::Nm cellNm)
{
    const std::int64_t side =
        std::max((area.max.x - area.min.x).GetValue(), (area.max.y - area.min.y).GetValue());
    const std::int64_t smallest = side / OutlineTest::k_maxCellsPerSide + 1;
    return std::max({cellNm.GetValue(), smallest, std::int64_t{1}});
}

} // namespace

Box CourtyardBox(const Board& board, const PartIndex part) noexcept
{
    return BoxAt(board.GetLibCourtyard(part), board.GetPose(part));
}

bool IsInside(const RuleArea& area, const Point point) noexcept
{
    return IsInAreaDoubled(area, Doubled(point));
}

bool IsBoxInside(const RuleArea& area, const Box& box) noexcept
{
    return IsBoxIn(std::span<const std::vector<Point>>(area.outlines), box,
                   [&area](const Point& doubled) { return IsInAreaDoubled(area, doubled); });
}

bool Touches(const RuleArea& area, const Box& box) noexcept
{
    const std::array<Point, 4> corners = Corners(box);
    return std::ranges::any_of(corners, [&area](const Point& corner) { return IsInside(area, corner); }) ||
           AnyEdgeMeetsBox(std::span<const std::vector<Point>>(area.outlines), box, /* isOpen */ false);
}

bool IsInsideRings(const std::span<const std::vector<Point>> rings, const Point point) noexcept
{
    return IsInDoubled(rings, Doubled(point));
}

bool IsBoxInsideRings(const std::span<const std::vector<Point>> rings, const Box& box) noexcept
{
    return IsBoxIn(rings, box, [rings](const Point& doubled) { return IsInDoubled(rings, doubled); });
}

double OutlineAreaNm2(const std::span<const std::vector<Point>> rings) noexcept
{
    double areaNm2 = 0.0;
    for (const std::vector<Point>& ring : rings) {
        if (ring.size() < 3) {
            continue;
        }
        Int128 twiceAreaNm2 = 0; // the shoelace sum, exact
        for (std::size_t i = 0; i < ring.size(); ++i) {
            const Point& a = ring[i];
            const Point& b = ring[(i + 1) % ring.size()];
            twiceAreaNm2 += Int128{a.x.GetValue()} * b.y.GetValue() - Int128{b.x.GetValue()} * a.y.GetValue();
        }
        const auto around = std::ranges::count_if(rings, [&ring](const std::vector<Point>& other) {
            return &other != &ring && other.size() >= 3 &&
                   IsInsideRings(std::span<const std::vector<Point>>(&other, 1), ring.front());
        });
        const double sizeNm2 = std::abs(static_cast<double>(twiceAreaNm2)) / 2.0;
        areaNm2 += (around % 2 == 0) ? sizeNm2 : -sizeNm2;
    }
    return areaNm2;
}

OutlineTest::OutlineTest(const std::span<const std::vector<Point>> rings, const core::Nm cellNm)
{
    for (const std::vector<Point>& ring : rings) {
        if (ring.size() < 3) {
            continue;
        }
        for (std::size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
            m_edges.push_back({ring[j], ring[i]});
        }
    }
    if (m_edges.empty()) {
        return;
    }
    m_area = {m_edges.front().a, m_edges.front().a};
    for (const Segment& edge : m_edges) {
        m_area = {{std::min(m_area.min.x, edge.a.x), std::min(m_area.min.y, edge.a.y)},
                  {std::max(m_area.max.x, edge.a.x), std::max(m_area.max.y, edge.a.y)}};
    }
    m_cellNm = CellSize(m_area, cellNm);
    m_columns = static_cast<std::size_t>((m_area.max.x - m_area.min.x).GetValue() / m_cellNm + 1);
    m_rows = static_cast<std::size_t>((m_area.max.y - m_area.min.y).GetValue() / m_cellNm + 1);
    m_cells.assign(m_columns * m_rows, Cell::k_On);
    ListEdges();
    SortCells();
}

Box OutlineTest::CellBox(const std::size_t column, const std::size_t row) const noexcept
{
    const Point min{m_area.min.x + core::Nm(static_cast<std::int64_t>(column) * m_cellNm),
                    m_area.min.y + core::Nm(static_cast<std::int64_t>(row) * m_cellNm)};
    return {min, {min.x + core::Nm(m_cellNm), min.y + core::Nm(m_cellNm)}};
}

std::size_t OutlineTest::Column(const core::Nm x) const noexcept
{
    const std::int64_t column = (x - m_area.min.x).GetValue() / m_cellNm;
    return static_cast<std::size_t>(
        std::clamp<std::int64_t>(column, 0, static_cast<std::int64_t>(m_columns) - 1));
}

std::size_t OutlineTest::Row(const core::Nm y) const noexcept
{
    const std::int64_t row = (y - m_area.min.y).GetValue() / m_cellNm;
    return static_cast<std::size_t>(std::clamp<std::int64_t>(row, 0, static_cast<std::int64_t>(m_rows) - 1));
}

// Lists each edge in every cell it meets, among the cells its own box covers (so every cell it reaches into,
// as cells are half-open; a cell it only touches on its left or top side too): counted first, then written
// (compressed lists). Those cells are edge cells.
void OutlineTest::ListEdges()
{
    m_edgeFirst.assign(m_cells.size() + 1, 0U);
    const auto forCells = [this](const Segment& edge, const auto& visit) {
        const std::size_t lastColumn = Column(std::max(edge.a.x, edge.b.x));
        const std::size_t lastRow = Row(std::max(edge.a.y, edge.b.y));
        for (std::size_t row = Row(std::min(edge.a.y, edge.b.y)); row <= lastRow; ++row) {
            for (std::size_t column = Column(std::min(edge.a.x, edge.b.x)); column <= lastColumn; ++column) {
                if (SegmentMeetsBox(edge.a, edge.b, CellBox(column, row), /* isOpen */ false)) {
                    visit(row * m_columns + column);
                }
            }
        }
    };
    for (const Segment& edge : m_edges) {
        forCells(edge, [this](const std::size_t cell) { ++m_edgeFirst[cell + 1]; });
    }
    for (std::size_t cell = 0; cell < m_cells.size(); ++cell) {
        m_cells[cell] = m_edgeFirst[cell + 1] > 0 ? Cell::k_Edge : Cell::k_On;
        m_edgeFirst[cell + 1] += m_edgeFirst[cell];
    }
    m_cellEdges.resize(m_edgeFirst.back());
    std::vector<std::uint32_t> next(m_edgeFirst.begin(), m_edgeFirst.end() - 1);
    for (std::uint32_t e = 0; e < m_edges.size(); ++e) {
        forCells(m_edges[e], [&](const std::size_t cell) { m_cellEdges[next[cell]++] = e; });
    }
}

// Sorts the other cells into on and off the board. No edge reaches into such a cell (half-open), so it is
// wholly one or the other, and so is a run of them side by side in a row (together they are one half-open
// strip no edge reaches into): one exact test of a middle per run.
void OutlineTest::SortCells()
{
    for (std::size_t row = 0; row < m_rows; ++row) {
        Cell run = Cell::k_Edge; // not in a run
        for (std::size_t column = 0; column < m_columns; ++column) {
            Cell& cell = m_cells[row * m_columns + column];
            if (cell == Cell::k_Edge) {
                run = Cell::k_Edge;
                continue;
            }
            if (run == Cell::k_Edge) {
                const bool isOn =
                    IsInDoubled(std::span<const Segment>(m_edges), Middle(CellBox(column, row)));
                run = isOn ? Cell::k_On : Cell::k_Off;
            }
            cell = run;
        }
    }
}

bool OutlineTest::IsBoxInside(const Box& box) const noexcept
{
    const std::span<const Segment> edges(m_edges);
    if (edges.empty()) {
        return true;
    }
    if (!HasInside(box)) {
        return IsBoxIn(edges, box, [edges](const Point& doubled) { return IsInDoubled(edges, doubled); });
    }
    if (box.min.x < m_area.min.x || box.min.y < m_area.min.y || box.max.x > m_area.max.x ||
        box.max.y > m_area.max.y) {
        return false;
    }
    // Every point of the box lies in one of these cells, and each of them shares a point with the box (in the
    // cell's half-open part: see the header).
    const std::size_t firstColumn = Column(box.min.x);
    const std::size_t lastColumn = Column(box.max.x);
    const std::size_t firstRow = Row(box.min.y);
    const std::size_t lastRow = Row(box.max.y);
    bool hasOn = false;
    bool hasEdge = false;
    for (std::size_t row = firstRow; row <= lastRow; ++row) {
        for (std::size_t column = firstColumn; column <= lastColumn; ++column) {
            const Cell cell = m_cells[row * m_columns + column];
            if (cell == Cell::k_Off) {
                return false;
            }
            hasOn = hasOn || cell == Cell::k_On;
            hasEdge = hasEdge || cell == Cell::k_Edge;
        }
    }
    if (!hasEdge) {
        return true;
    }
    // An edge that crosses the box's inside reaches into one of these cells there, so it is listed in it.
    for (std::size_t row = firstRow; row <= lastRow; ++row) {
        for (std::size_t column = firstColumn; column <= lastColumn; ++column) {
            const std::size_t cell = row * m_columns + column;
            for (std::uint32_t k = m_edgeFirst[cell]; k < m_edgeFirst[cell + 1]; ++k) {
                const Segment& edge = m_edges[m_cellEdges[k]];
                if (SegmentMeetsBox(edge.a, edge.b, box, /* isOpen */ true)) {
                    return false;
                }
            }
        }
    }
    // No edge crosses the inside, so it is all on the board or all off: an on-board cell it shares a point
    // with says which (that point is on no edge), else the exact middle.
    return hasOn || IsInDoubled(edges, Middle(box));
}

std::size_t OutlineTest::GetBytes() const noexcept
{
    return m_edges.capacity() * sizeof(Segment) + m_cells.capacity() * sizeof(Cell) +
           (m_edgeFirst.capacity() + m_cellEdges.capacity()) * sizeof(std::uint32_t);
}

std::optional<core::Nm> OutlineTest::FurthestOut(const BoardEdge edge, const core::Nm from,
                                                 const core::Nm to) const noexcept
{
    const bool isAlongX = edge == BoardEdge::k_Top || edge == BoardEdge::k_Bottom;
    const bool isMax = edge == BoardEdge::k_Right || edge == BoardEdge::k_Bottom;
    const auto alongNm = [isAlongX](const Point& p) { return isAlongX ? p.x.GetValue() : p.y.GetValue(); };
    const auto acrossNm = [isAlongX](const Point& p) { return isAlongX ? p.y.GetValue() : p.x.GetValue(); };
    const std::int64_t loNm = std::min(from, to).GetValue();
    const std::int64_t hiNm = std::max(from, to).GetValue();
    std::optional<std::int64_t> bestNm;
    const auto take = [&bestNm, isMax](const std::int64_t valueNm) {
        if (!bestNm) {
            bestNm = valueNm;
        } else {
            bestNm = isMax ? std::max(*bestNm, valueNm) : std::min(*bestNm, valueNm);
        }
    };
    for (const Segment& segment : m_edges) {
        const std::int64_t uaNm = alongNm(segment.a);
        const std::int64_t ubNm = alongNm(segment.b);
        // A segment that only touches the band at its side (a notch's wall beside a part as wide as the
        // notch, or flush against it) is not "straight out from" the part; with a band of no width, touching
        // is all there is.
        const bool isOutside = loNm < hiNm ? (std::max(uaNm, ubNm) <= loNm || std::min(uaNm, ubNm) >= hiNm)
                                           : (std::max(uaNm, ubNm) < loNm || std::min(uaNm, ubNm) > hiNm);
        if (isOutside) {
            continue;
        }
        if (uaNm == ubNm) { // runs straight across, inside the band: both ends count
            take(acrossNm(segment.a));
            take(acrossNm(segment.b));
            continue;
        }
        // The part of the segment inside the band: its ends, where the band cuts it (a straight line, so the
        // furthest point is one of them; rounded to the nearest nm).
        const auto vaNm = static_cast<double>(acrossNm(segment.a));
        const double slope =
            (static_cast<double>(acrossNm(segment.b)) - vaNm) / static_cast<double>(ubNm - uaNm);
        for (const std::int64_t uNm : {std::clamp(uaNm, loNm, hiNm), std::clamp(ubNm, loNm, hiNm)}) {
            take(std::llround(vaNm + slope * static_cast<double>(uNm - uaNm)));
        }
    }
    return bestNm ? std::optional(core::Nm(*bestNm)) : std::nullopt;
}

OutlineTest::CellCounts OutlineTest::CountCells() const noexcept
{
    CellCounts counts;
    for (const Cell cell : m_cells) {
        counts.on += cell == Cell::k_On ? 1 : 0;
        counts.off += cell == Cell::k_Off ? 1 : 0;
        counts.edge += cell == Cell::k_Edge ? 1 : 0;
    }
    return counts;
}

} // namespace perfboard::model
