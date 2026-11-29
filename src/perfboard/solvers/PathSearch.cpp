// PathSearch.hpp says what and why. This file is far longer than the standard's 400 lines: the window's
// marking (walls, copper, vias), the search, the coarse grid and the starts and ends grew here task by task
// and share one private class. Splitting it changes no behaviour and waits for a task that reads it all
// anyway (BACKLOG B404).

#include "perfboard/solvers/PathSearch.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/model/Pose.hpp"
#include "perfboard/solvers/WallShapes.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <span>
#include <utility>
#include <vector>

namespace perfboard::solvers {

namespace {

constexpr std::int64_t k_halfCellNm = k_searchCellNm / 2;
// The coarse grid (M7-T12i): fine cells along a coarse cell's side, and how many coarse cells the corridor
// reaches out from the coarse path, each way along both axes.
constexpr std::int64_t k_coarseScale = k_coarseCellNm / k_searchCellNm;
constexpr std::int64_t k_corridorCells = k_corridorReachNm / k_coarseCellNm;
// A diagonal step (35,355.3 nm) rounded up, squared: a straight step between two cell centres outside an
// obstacle grown by r can cut into it by at most this / (8 r) (at a rounded corner; flat sides by nothing).
constexpr std::int64_t k_diagonalSquaredNm2 = std::int64_t{35'356} * 35'356;

// A cell's code, on a layer or for a via: free, a wall, or the item of `copper` it would enter.
constexpr std::uint32_t k_free = 0xFFFF'FFFFU;
constexpr std::uint32_t k_wall = 0xFFFF'FFFEU;
// M7b-T13: a coarse cell's code not worked out yet (Search::CodeAt). Never a fine cell's.
constexpr std::uint32_t k_unknown = 0xFFFF'FFFDU;
// A state's cost before it is reached.
constexpr std::uint32_t k_unreached = 0xFFFF'FFFFU;
// A state's place in the queue: never queued in this search, or closed.
constexpr std::uint32_t k_absent = 0xFFFF'FFFFU;
constexpr std::uint32_t k_done = 0xFFFF'FFFEU;

// How a state was reached (its parent word): the direction of the step into it, whether by a via (then the
// slot it came from is in the high byte), and whether it is a start.
constexpr std::uint16_t k_directionBits = 0x7;
constexpr std::uint16_t k_byVia = 0x8;
constexpr std::uint16_t k_isStart = 0x10;
// A start, or just after a via: the next step may go any way, with no turn's price (the tracks on the two
// layers meet only at the via).
constexpr std::uint16_t k_hasNoDirection = 0x40;
constexpr unsigned k_fromSlotShift = 8;

constexpr unsigned k_directionCount =
    8; // east, then each 45° on: south-east, south, ... (KiCad's y points down)
// The costs as the search adds them (unsigned, as its costs so far).
constexpr auto k_stepNm = static_cast<std::uint64_t>(k_stepCostNm);
constexpr auto k_diagonalStepNm = static_cast<std::uint64_t>(k_diagonalStepCostNm);
constexpr auto k_turn45Nm = static_cast<std::uint64_t>(k_turn45CostNm);
constexpr auto k_turn90Nm = static_cast<std::uint64_t>(k_turn90CostNm);

} // namespace

std::int64_t SearchMarginNm(const std::int64_t grownNm) noexcept
{
    PB_PRECONDITION(grownNm > 0, "PathSearch: an obstacle grown by nothing");
    const std::int64_t eightGrownNm = 8 * grownNm;
    return ((k_diagonalSquaredNm2 + eightGrownNm - 1) / eightGrownNm) + 1;
}

namespace {

// `grownNm` with its margin.
std::int64_t WithMarginNm(const std::int64_t grownNm) noexcept
{
    return grownNm + SearchMarginNm(grownNm);
}

double ToDouble(const core::Nm value) noexcept
{
    return static_cast<double>(value.GetValue());
}

// What a shape covers: a box grown by a radius (rounded corners; a radius of 0 is the box itself), or a line
// grown by a radius (a circle when its ends meet).
enum class ShapeKind : std::uint8_t { k_GrownBox, k_GrownLine };

struct Shape
{
    ShapeKind kind = ShapeKind::k_GrownBox;
    model::Box box; // a box shape's box
    model::Point a; // a line shape's ends
    model::Point b;
    std::int64_t radiusNm = 0;
};

Shape GrownBox(const model::Box& box, const std::int64_t radiusNm) noexcept
{
    return {ShapeKind::k_GrownBox, box, {}, {}, radiusNm};
}

Shape GrownLine(const model::Point a, const model::Point b, const std::int64_t radiusNm) noexcept
{
    return {ShapeKind::k_GrownLine, {}, a, b, radiusNm};
}

// The lowest and highest y a shape covers.
std::pair<double, double> SpanY(const Shape& shape) noexcept
{
    const auto r = static_cast<double>(shape.radiusNm);
    if (shape.kind == ShapeKind::k_GrownBox) {
        return {ToDouble(shape.box.min.y) - r, ToDouble(shape.box.max.y) + r};
    }
    return {std::min(ToDouble(shape.a.y), ToDouble(shape.b.y)) - r,
            std::max(ToDouble(shape.a.y), ToDouble(shape.b.y)) + r};
}

// The lowest and highest x a shape covers (a slice of it may reach past them by a rounding, no more).
std::pair<double, double> SpanX(const Shape& shape) noexcept
{
    const auto r = static_cast<double>(shape.radiusNm);
    if (shape.kind == ShapeKind::k_GrownBox) {
        return {ToDouble(shape.box.min.x) - r, ToDouble(shape.box.max.x) + r};
    }
    return {std::min(ToDouble(shape.a.x), ToDouble(shape.b.x)) - r,
            std::max(ToDouble(shape.a.x), ToDouble(shape.b.x)) + r};
}

// A shape's points on one row: the x range they cover there, in nm.
struct Slice
{
    double x0Nm = 0.0;
    double x1Nm = 0.0;
};

void Widen(std::optional<Slice>& slice, const double x0Nm, const double x1Nm) noexcept
{
    if (!slice) {
        slice = Slice{x0Nm, x1Nm};
        return;
    }
    slice->x0Nm = std::min(slice->x0Nm, x0Nm);
    slice->x1Nm = std::max(slice->x1Nm, x1Nm);
}

// The circle round `centre` of the shape's radius.
void WidenByCircle(std::optional<Slice>& slice, const Shape& shape, const model::Point centre,
                   const double y) noexcept
{
    const auto r = static_cast<double>(shape.radiusNm);
    const double dy = std::abs(y - ToDouble(centre.y));
    if (dy <= r) {
        const double half = std::sqrt((r * r) - (dy * dy));
        Widen(slice, ToDouble(centre.x) - half, ToDouble(centre.x) + half);
    }
}

// The band between a line's two end circles: the rectangle a ± n r to b ± n r (n the line's unit normal).
void WidenByBand(std::optional<Slice>& slice, const Shape& line, const double y) noexcept
{
    const double ax = ToDouble(line.a.x);
    const double ay = ToDouble(line.a.y);
    const double dx = ToDouble(line.b.x) - ax;
    const double dy = ToDouble(line.b.y) - ay;
    const double length = std::sqrt((dx * dx) + (dy * dy)); // not hypot: libraries round it differently
    const double nx = -dy / length * static_cast<double>(line.radiusNm);
    const double ny = dx / length * static_cast<double>(line.radiusNm);
    const std::array<std::pair<double, double>, 4> corners{{
        {ax + nx, ay + ny},
        {ax + dx + nx, ay + dy + ny},
        {ax + dx - nx, ay + dy - ny},
        {ax - nx, ay - ny},
    }};
    for (std::size_t i = 0; i < corners.size(); ++i) {
        const auto [px, py] = corners.at(i);
        const auto [qx, qy] = corners.at((i + 1) % corners.size());
        if ((py - y) * (qy - y) > 0.0) {
            continue; // this side doesn't reach the row
        }
        if (py == qy) {
            Widen(slice, std::min(px, qx), std::max(px, qx));
        } else {
            const double x = px + ((y - py) * (qx - px) / (qy - py));
            Widen(slice, x, x);
        }
    }
}

// The shape's points on the row at `y` (a shape is convex, so they are one range), if any.
std::optional<Slice> SliceAt(const Shape& shape, const double y) noexcept
{
    const auto r = static_cast<double>(shape.radiusNm);
    std::optional<Slice> slice;
    if (shape.kind == ShapeKind::k_GrownBox) {
        const double dy = std::max({ToDouble(shape.box.min.y) - y, 0.0, y - ToDouble(shape.box.max.y)});
        if (dy <= r) {
            const double half = std::sqrt((r * r) - (dy * dy));
            slice = Slice{ToDouble(shape.box.min.x) - half, ToDouble(shape.box.max.x) + half};
        }
        return slice;
    }
    WidenByCircle(slice, shape, shape.a, y);
    WidenByCircle(slice, shape, shape.b, y);
    if (shape.a != shape.b) {
        WidenByBand(slice, shape, y);
    }
    return slice;
}

// The rows (by centre) from `y0` to `y1`, and the columns (by centre) from `x0` to `x1`.
std::int64_t FirstIndexFrom(const double low) noexcept
{
    return static_cast<std::int64_t>(
        std::ceil((low - static_cast<double>(k_halfCellNm)) / static_cast<double>(k_searchCellNm)));
}

std::int64_t LastIndexTo(const double high) noexcept
{
    return static_cast<std::int64_t>(
        std::floor((high - static_cast<double>(k_halfCellNm)) / static_cast<double>(k_searchCellNm)));
}

std::int64_t CentreNm(const std::int64_t index) noexcept
{
    return (index * k_searchCellNm) + k_halfCellNm;
}

// A cell's row and column on the board's grid.
struct Place
{
    std::int64_t row = 0;
    std::int64_t column = 0;
};

// The row and column a step in `direction` moves.
constexpr Place StepOf(const unsigned direction) noexcept
{
    switch (direction % k_directionCount) {
    case 0:
        return {0, 1};
    case 1:
        return {1, 1};
    case 2:
        return {1, 0};
    case 3:
        return {1, -1};
    case 4:
        return {0, -1};
    case 5:
        return {-1, -1};
    case 6:
        return {-1, 0};
    default:
        return {-1, 1};
    }
}

// A turn's price by how many 45° steps it turns (at most 2: sharper turns aren't moves).
constexpr std::uint64_t TurnNm(const unsigned turn) noexcept
{
    switch (turn) {
    case 0:
        return 0;
    case 1:
        return k_turn45Nm;
    default:
        return k_turn90Nm;
    }
}

// M7b-T13: windows with at most this many rows keep each queued state's row in its record (StateRecord).
constexpr std::int64_t k_rowsInRecord = std::int64_t{std::numeric_limits<std::uint16_t>::max()} + 1;

// M7b-T13: what the search knows of one state, in one 16-byte record, so a step reads one place in memory:
// the cheapest cost found (a cost of 2^32 nm or more is never stored), the distance estimate (set when it is
// first queued), its place in the queue (or k_absent, k_done), and how it was reached.
struct alignas(16) StateRecord
{
    std::uint32_t gNm = k_unreached;
    std::uint32_t hNm = 0;
    std::uint32_t heapPlace = k_absent;
    std::uint16_t parent = 0;
    // Its cell's window row (from rowMin), set when it is queued, if the window has at most k_rowsInRecord
    // rows: so the search needn't look the row up for each state it takes off the queue.
    std::uint16_t row = 0;
};
static_assert(sizeof(StateRecord) == 16, "PathSearch: a state's record is 16 bytes");

// M7b-T13: one entry of the queue, its order in it, so the heap compares entries without reading the
// records: the lowest f (cost so far plus estimate) first, then the lowest estimate, then the lowest state.
struct QueueEntry
{
    std::uint64_t fNm = 0;
    std::uint64_t hAndState = 0; // the estimate in the high half, the state in the low one

    [[nodiscard]] std::uint32_t State() const noexcept { return static_cast<std::uint32_t>(hAndState); }

    auto operator<=>(const QueueEntry&) const = default; // by f, then estimate, then state
};

// M7b-T13: one shape's columns on one window row (from rowMin), by their cells' centres (MakeWindow).
struct WindowRun
{
    std::int64_t row = 0;
    std::int64_t first = 0;
    std::int64_t last = 0;

    auto operator<=>(const WindowRun&) const = default; // by row, then first column
};

// The window, each cell's code on each slot (a slot is one layer the search may use) and for a via, and the
// search's state. Kept between searches.
struct Grid
{
    // A cell's side, and how many fine cells that is (1: the fine grid; k_coarseScale: the coarse one, whose
    // cells are whole blocks of fine cells on the same grid lines).
    std::int64_t cellNm = k_searchCellNm;
    std::uint64_t scale = 1;
    std::int64_t rowMin = 0;
    std::vector<std::int64_t> firstColumn; // by row from rowMin; an empty row: first > last
    std::vector<std::int64_t> lastColumn;
    std::vector<std::size_t> rowOffset; // by row: its first cell; one more at the end
    std::size_t cells = 0;
    std::vector<std::size_t> slotLayer; // by slot: the facts' copper layer
    std::vector<std::uint32_t> code;    // slot * cells + cell
    std::vector<std::uint32_t> viaCode; // by cell
    // By state (slot * cells + cell): its record (StateRecord).
    std::vector<StateRecord> node;
    // The queue: states, the earliest first (a binary heap). Each state is in it at most once, so it never
    // grows past the states it was sized for. No two entries are equal (each holds its own state), so the
    // queue always gives the one lowest entry, whatever its layout. M7b-T13: a slot is a QueueEntry, 16
    // bytes, not the 4 of a state alone, so the queue keeps four times the memory it did: about 20 MB, not
    // 5 MB, for a 10 mm reach on two layers, set aside once and kept between searches.
    std::vector<QueueEntry> heap;
    // M7b-T13: every state this search queued, each once. Only these states differ from "not reached", so the
    // next search resets only them (ClearSearch), not the whole window.
    std::vector<std::uint32_t> touched;
    std::size_t closed = 0;
    // The window's runs while it is made (MakeWindow; the fine grid's only), kept for their memory.
    std::vector<WindowRun> windowRuns;

    // Puts `entry` at `at` in the queue, and its state's record says so.
    void PutAt(const std::size_t at, const QueueEntry& entry) noexcept
    {
        heap[at] = entry;
        node[entry.State()].heapPlace = static_cast<std::uint32_t>(at);
    }

    // Moves `entry`, meant for the hole at `at`, up past every entry later than it. M7b-T13: the entries it
    // passes move down into the hole, so each is written once, not swapped.
    void SiftUp(std::size_t at, const QueueEntry entry) noexcept
    {
        while (at > 0) {
            const std::size_t up = (at - 1) / 2;
            if (!(entry < heap[up])) {
                break;
            }
            PutAt(at, heap[up]);
            at = up;
        }
        PutAt(at, entry);
    }

    // The same downward: the earlier child moves up into the hole while it is earlier than `entry`.
    void SiftDown(std::size_t at, const QueueEntry entry) noexcept
    {
        const std::size_t size = heap.size();
        for (;;) {
            const std::size_t left = (2 * at) + 1;
            if (left >= size) {
                break;
            }
            const std::size_t right = left + 1;
            const std::size_t first = right < size && heap[right] < heap[left] ? right : left;
            if (!(heap[first] < entry)) {
                break;
            }
            PutAt(at, heap[first]);
            at = first;
        }
        PutAt(at, entry);
    }

    // Queues `state`, or moves it up for its lower cost: its record's cost, and for a state new to the queue
    // its estimate, are set already.
    void Queue(const std::uint32_t state) noexcept
    {
        StateRecord& record = node[state];
        if (record.heapPlace == k_absent) {
            touched.push_back(state); // never past its capacity: each state once
            record.heapPlace = static_cast<std::uint32_t>(heap.size());
            heap.emplace_back(); // never past its capacity: each state once
        }
        const QueueEntry entry{std::uint64_t{record.gNm} + record.hNm,
                               (std::uint64_t{record.hNm} << 32U) | state};
        SiftUp(record.heapPlace, entry);
    }

    // The earliest state, taken off the queue and closed.
    [[nodiscard]] std::uint32_t PopEarliest() noexcept
    {
        const std::uint32_t top = heap.front().State();
        const QueueEntry last = heap.back();
        heap.pop_back();
        if (!heap.empty()) {
            SiftDown(0, last);
        }
        node[top].heapPlace = k_done;
        return top;
    }

    [[nodiscard]] std::int64_t RowCount() const noexcept
    {
        return static_cast<std::int64_t>(firstColumn.size());
    }

    // The cell at `place`, or nothing outside the window.
    [[nodiscard]] std::optional<std::size_t> CellAt(const Place place) const noexcept
    {
        const std::int64_t r = place.row - rowMin;
        if (r < 0 || r >= RowCount()) {
            return std::nullopt;
        }
        const auto i = static_cast<std::size_t>(r);
        if (place.column < firstColumn[i] || place.column > lastColumn[i]) {
            return std::nullopt;
        }
        return rowOffset[i] + static_cast<std::size_t>(place.column - firstColumn[i]);
    }

    // The place of `cell`, which is on window row `i` (from rowMin).
    [[nodiscard]] Place PlaceIn(const std::size_t cell, const std::size_t i) const noexcept
    {
        return {rowMin + static_cast<std::int64_t>(i),
                firstColumn[i] + static_cast<std::int64_t>(cell - rowOffset[i])};
    }

    [[nodiscard]] Place PlaceOf(const std::size_t cell) const noexcept
    {
        const auto after = std::upper_bound(rowOffset.begin(), rowOffset.end(), cell);
        return PlaceIn(cell, static_cast<std::size_t>(after - rowOffset.begin()) - 1);
    }

    [[nodiscard]] model::Point CentreOf(const std::size_t cell) const noexcept
    {
        return CentreAt(PlaceOf(cell));
    }

    [[nodiscard]] model::Point CentreAt(const Place place) const noexcept
    {
        return {core::Nm((place.column * cellNm) + (cellNm / 2)),
                core::Nm((place.row * cellNm) + (cellNm / 2))};
    }

    // Sets the cells' count and each row's first cell from the rows' first and last columns.
    void CountCells()
    {
        rowOffset.assign(firstColumn.size() + 1, 0);
        for (std::size_t i = 0; i < firstColumn.size(); ++i) {
            const std::int64_t width =
                firstColumn[i] <= lastColumn[i] ? lastColumn[i] - firstColumn[i] + 1 : 0; // an empty row
            rowOffset[i + 1] = rowOffset[i] + static_cast<std::size_t>(width);
        }
        cells = rowOffset.back();
    }

    // Before a search: no state reached, the queue empty and sized for every state. M7b-T13: only the states
    // the last search queued are reset; the rest are still as a clear left them. The records never shrink, so
    // a smaller window after a larger one costs nothing more.
    void ClearSearch()
    {
        for (const std::uint32_t state : touched) {
            node[state] = StateRecord{};
        }
        touched.clear();
        if (node.size() < code.size()) {
            node.resize(code.size());
        }
        heap.clear();
        heap.reserve(code.size()); // each state at most once: the search itself allocates nothing
        touched.reserve(code.size());
        closed = 0;
    }
};

// Calls `visit(row index from rowMin, first column, last column)` for each window row the shape covers, with
// the shape's columns there (clipped to the row's). M7b-T13: a row whose columns all lie more than a cell
// beyond the shape's x span gets no cell from it, so its slice isn't worked out (a slice reaches past that
// span by a rounding at most, far less than a cell).
template <typename TVisit> void ForEachRowOf(const Grid& grid, const Shape& shape, const TVisit& visit)
{
    const auto [y0, y1] = SpanY(shape);
    const auto [x0, x1] = SpanX(shape);
    const std::int64_t columnFrom = FirstIndexFrom(x0 - static_cast<double>(k_searchCellNm));
    const std::int64_t columnTo = LastIndexTo(x1 + static_cast<double>(k_searchCellNm));
    const std::int64_t rowFrom = std::max(FirstIndexFrom(y0), grid.rowMin);
    const std::int64_t rowTo = std::min(LastIndexTo(y1), grid.rowMin + grid.RowCount() - 1);
    for (std::int64_t row = rowFrom; row <= rowTo; ++row) {
        const auto i = static_cast<std::size_t>(row - grid.rowMin);
        if (columnTo < grid.firstColumn[i] || grid.lastColumn[i] < columnFrom) {
            continue; // an empty row too
        }
        const std::optional<Slice> slice = SliceAt(shape, static_cast<double>(CentreNm(row)));
        if (!slice) {
            continue;
        }
        const std::int64_t from = std::max(FirstIndexFrom(slice->x0Nm), grid.firstColumn[i]);
        const std::int64_t to = std::min(LastIndexTo(slice->x1Nm), grid.lastColumn[i]);
        if (from <= to) {
            visit(i, from, to);
        }
    }
}

// Makes the cells of `run` (not empty) free on every slot and for a via.
void MakeFree(Grid& grid, const WindowRun& run, const std::size_t slots)
{
    const auto i = static_cast<std::size_t>(run.row);
    const std::size_t first = grid.rowOffset[i] + static_cast<std::size_t>(run.first - grid.firstColumn[i]);
    const auto count = static_cast<std::size_t>(run.last - run.first + 1);
    for (std::size_t slot = 0; slot < slots; ++slot) {
        std::fill_n(grid.code.begin() + static_cast<std::ptrdiff_t>((slot * grid.cells) + first), count,
                    k_free);
    }
    std::fill_n(grid.viaCode.begin() + static_cast<std::ptrdiff_t>(first), count, k_free);
}

// The window (the rule's point 2): the rows and columns `corridor`'s shapes cover. Every cell starts as a
// wall on every slot and for a via; the corridor's own cells are then made free. M7b-T13: each shape's
// columns on each of its rows are found once (`grid.windowRuns`), and on each row the overlapping ones are
// joined first, so each cell is made free once, not once for every shape over it (the shapes of a planned
// way overlap a lot).
void MakeWindow(Grid& grid, const std::span<const Shape> corridor, const std::size_t slots)
{
    double low = std::numeric_limits<double>::max();
    double high = std::numeric_limits<double>::lowest();
    for (const Shape& shape : corridor) {
        const auto [y0, y1] = SpanY(shape);
        low = std::min(low, y0);
        high = std::max(high, y1);
    }
    grid.rowMin = FirstIndexFrom(low);
    const std::int64_t rows = std::max<std::int64_t>(LastIndexTo(high) - grid.rowMin + 1, 0);
    grid.firstColumn.assign(static_cast<std::size_t>(rows), std::numeric_limits<std::int64_t>::max());
    grid.lastColumn.assign(static_cast<std::size_t>(rows), std::numeric_limits<std::int64_t>::lowest());
    std::vector<WindowRun>& runs = grid.windowRuns;
    runs.clear();
    for (const Shape& shape : corridor) {
        const auto [y0, y1] = SpanY(shape);
        for (std::int64_t row = std::max(FirstIndexFrom(y0), grid.rowMin); row <= LastIndexTo(y1); ++row) {
            if (const std::optional<Slice> slice = SliceAt(shape, static_cast<double>(CentreNm(row)))) {
                // A slice narrower than a cell gives first > last: it widens the row's span all the same.
                runs.push_back({row - grid.rowMin, FirstIndexFrom(slice->x0Nm), LastIndexTo(slice->x1Nm)});
            }
        }
    }
    for (const WindowRun& run : runs) {
        const auto i = static_cast<std::size_t>(run.row);
        grid.firstColumn[i] = std::min(grid.firstColumn[i], run.first);
        grid.lastColumn[i] = std::max(grid.lastColumn[i], run.last);
    }
    grid.CountCells();
    grid.code.assign(slots * grid.cells, k_wall);
    grid.viaCode.assign(grid.cells, k_wall);
    std::ranges::sort(runs);
    std::optional<WindowRun> joined; // the run being joined: every run on its row that overlaps or touches it
    for (const WindowRun& run : runs) {
        if (run.first > run.last) {
            continue; // no cell's centre in it
        }
        if (joined && joined->row == run.row && run.first <= joined->last + 1) {
            joined->last = std::max(joined->last, run.last);
            continue;
        }
        if (joined) {
            MakeFree(grid, *joined, slots);
        }
        joined = run;
    }
    if (joined) {
        MakeFree(grid, *joined, slots);
    }
}

// Marks the cells `shape` covers in `codes` (one slot's, or the via codes): a wall everywhere it reaches, or,
// for a passable item, the item where the cell is still free (items go in their order, so the lowest wins).
void Mark(const Grid& grid, const std::span<std::uint32_t> codes, const Shape& shape,
          const std::uint32_t code)
{
    ForEachRowOf(grid, shape, [&](const std::size_t i, const std::int64_t from, const std::int64_t to) {
        const std::size_t first = grid.rowOffset[i] + static_cast<std::size_t>(from - grid.firstColumn[i]);
        const auto count = static_cast<std::size_t>(to - from + 1);
        for (std::uint32_t& cell : codes.subspan(first, count)) {
            if (code == k_wall) {
                cell = k_wall;
            } else if (cell == k_free) {
                cell = code;
            }
        }
    });
}

// Marks the inside of closed `rings` (the even-odd rule, as KiCad's) as walls in `codes`. M7b-T13: only the
// window rows between the rings' lowest and highest points are looked at; no line crosses another row.
void MarkInside(const Grid& grid, const std::span<std::uint32_t> codes,
                const std::span<const std::vector<model::Point>> rings)
{
    double low = std::numeric_limits<double>::max();
    double high = std::numeric_limits<double>::lowest();
    for (const std::vector<model::Point>& ring : rings) {
        for (const model::Point& p : ring) {
            low = std::min(low, ToDouble(p.y));
            high = std::max(high, ToDouble(p.y));
        }
    }
    if (low > high) {
        return; // no ring has a point
    }
    std::vector<double> crossings;
    const std::int64_t rowTo = std::min(LastIndexTo(high) - grid.rowMin, grid.RowCount() - 1);
    for (std::int64_t r = std::max(FirstIndexFrom(low) - grid.rowMin, std::int64_t{0}); r <= rowTo; ++r) {
        const auto y = static_cast<double>(CentreNm(grid.rowMin + r));
        crossings.clear();
        for (const std::vector<model::Point>& ring : rings) {
            for (std::size_t k = 0; k < ring.size(); ++k) {
                const model::Point p = ring[k];
                const model::Point q = ring[(k + 1) % ring.size()];
                const double py = ToDouble(p.y);
                const double qy = ToDouble(q.y);
                if ((py <= y && y < qy) || (qy <= y && y < py)) {
                    crossings.push_back(ToDouble(p.x) +
                                        ((y - py) * (ToDouble(q.x) - ToDouble(p.x)) / (qy - py)));
                }
            }
        }
        std::ranges::sort(crossings);
        const auto i = static_cast<std::size_t>(r);
        for (std::size_t k = 0; k + 1 < crossings.size(); k += 2) {
            const std::int64_t from = std::max(FirstIndexFrom(crossings[k]), grid.firstColumn[i]);
            const std::int64_t to = std::min(LastIndexTo(crossings[k + 1]), grid.lastColumn[i]);
            if (from <= to) {
                const std::size_t first =
                    grid.rowOffset[i] + static_cast<std::size_t>(from - grid.firstColumn[i]);
                std::ranges::fill(codes.subspan(first, static_cast<std::size_t>(to - from + 1)), k_wall);
            }
        }
    }
}

// Every closed ring's lines as shapes grown by `radiusNm`.
void AddRingLines(const std::span<const std::vector<model::Point>> rings, const std::int64_t radiusNm,
                  std::vector<Shape>& shapes)
{
    for (const std::vector<model::Point>& ring : rings) {
        for (std::size_t k = 0; k < ring.size(); ++k) {
            shapes.push_back(GrownLine(ring[k], ring[(k + 1) % ring.size()], radiusNm));
        }
    }
}

// The whole part of `value` over `by` (rounded down, for negative values too).
constexpr std::int64_t FloorDiv(const std::int64_t value, const std::int64_t by) noexcept
{
    return (value >= 0 ? value : value - (by - 1)) / by;
}

// The fine grid, the coarse grid made from it (M7-T12i), and the corridor: the coarse cells the fine search
// may use after a coarse search found a path.
struct Grids
{
    Grid fine;
    Grid coarse;
    std::vector<std::uint8_t> isInCorridor; // by coarse cell
};

} // namespace

// The search's memory (the header): the grids, kept between searches.
struct PathSearch::Memory
{
    Grids grids;
};

namespace {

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

// What is being fitted among the copper: a track (its half width, no drill) or a via (its radius and its
// drill's).
struct Probe
{
    std::int64_t radiusNm = 0;
    std::int64_t drillRadiusNm = 0;
};

// The box round a grid's window, a cell more on each side.
model::Box WindowBox(const Grid& grid) noexcept
{
    std::int64_t first = std::numeric_limits<std::int64_t>::max();
    std::int64_t last = std::numeric_limits<std::int64_t>::min();
    for (std::size_t i = 0; i < grid.firstColumn.size(); ++i) {
        if (grid.firstColumn[i] <= grid.lastColumn[i]) {
            first = std::min(first, grid.firstColumn[i]);
            last = std::max(last, grid.lastColumn[i]);
        }
    }
    if (first > last) {
        return {}; // an empty window
    }
    return {{core::Nm(CentreNm(first) - grid.cellNm), core::Nm(CentreNm(grid.rowMin) - grid.cellNm)},
            {core::Nm(CentreNm(last) + grid.cellNm),
             core::Nm(CentreNm(grid.rowMin + grid.RowCount() - 1) + grid.cellNm)}};
}

// M7b-T10: a state (a cell on a slot) a search may start or end at, and what it belongs to: the pad, or the
// item of the copper list the path joins there.
struct EndState
{
    std::size_t state = 0;
    std::optional<std::uint32_t> copper; // none: the pad's own

    auto operator<=>(const EndState&) const = default; // by state, the pad's own first
};

// M7b-T13: the state a search has just closed and now steps from, read once for its nine moves (Search::Step,
// Search::Via): a queued state's record may change with every move, this one's never does (it is closed).
struct Expanded
{
    std::size_t slot = 0;
    std::size_t cell = 0;
    Place place;
    std::uint64_t gNm = 0;
    std::uint16_t how = 0; // its parent word
    std::uint32_t code = 0;
};

// What one search knows about the board: the board, the facts, the query, and the sizes it routes with.
class Search
{
public:
    Search(const model::Board& board, const model::RoutingFacts& facts, const PathQuery& query,
           const std::span<const SearchCopper> copper, Grids& grids)
        : m_board(&board), m_facts(&facts), m_query(&query), m_copper(copper), m_grids(&grids),
          m_grid(&grids.fine), m_canHaveVias(facts.netCanHaveVias[query.net.value] != 0)
    {
    }

    // The path: by a coarse search and then a fine one in its corridor (the header), or, if not
    // `isCoarseFirst`, by the fine search in the whole window alone.
    [[nodiscard]] std::optional<FoundPath> Run(bool isCoarseFirst);

private:
    [[nodiscard]] model::Box PadBox(model::PadIndex pad) const noexcept;
    [[nodiscard]] std::uint64_t PadLayers(model::PadIndex pad) const noexcept;
    [[nodiscard]] bool IsOwnNet(std::optional<model::NetIndex> net) const noexcept;
    [[nodiscard]] std::int64_t ClearanceWithNm(std::optional<model::NetIndex> other,
                                               std::size_t layer) const noexcept;
    [[nodiscard]] std::vector<Shape> Corridor() const;
    [[nodiscard]] bool IsOwnHole(model::PartIndex part, const model::Box& holeBox) const noexcept;
    void MarkSlot(std::size_t slot);
    void AddModelWalls(std::span<std::uint32_t> codes, std::size_t layer, std::vector<Shape>& walls);
    void MarkWalls(std::span<std::uint32_t> codes, std::optional<std::size_t> layer);
    void MarkCopper(std::span<std::uint32_t> codes, std::optional<std::size_t> layer, const Probe& probe);
    void MarkVias();
    void MarkOwnVias(std::int64_t drillRadiusNm);
    [[nodiscard]] std::uint32_t Price(std::uint32_t code) const noexcept;
    [[nodiscard]] std::uint64_t EnterNm(std::uint32_t code, Place place, std::size_t slot) const noexcept;
    [[nodiscard]] std::uint64_t EnterByViaNm(std::uint32_t code, Place place) const noexcept;
    [[nodiscard]] std::vector<std::size_t> CellsIn(const model::Box& box) const;
    [[nodiscard]] std::optional<std::size_t> CentreCellOf(model::PadIndex pad) const;
    [[nodiscard]] std::uint64_t SlotsOf(model::PadIndex pad) const noexcept;
    [[nodiscard]] std::vector<std::size_t> EndCellsOf(model::PadIndex pad, bool& isCentre) const;
    void AddLineCells(const SearchCopper& track, std::vector<std::size_t>& cells) const;
    void AddInsideCells(const SearchCopper& track, std::vector<std::size_t>& cells) const;
    [[nodiscard]] std::vector<EndState> EndStatesOf(model::PadIndex pad, std::uint8_t mark,
                                                    bool& isCentre) const;
    [[nodiscard]] std::vector<std::size_t> StatesOn(const Grid& grid, std::span<const EndState> ends) const;
    [[nodiscard]] model::Box BoxRound(model::Box box, std::span<const EndState> ends) const;
    [[nodiscard]] std::uint32_t EstimateNm(model::Point at) const noexcept;
    void Push(std::size_t state, Place place, std::uint64_t gNm, std::uint16_t how) noexcept;
    void Seed(std::span<const std::size_t> states);
    [[nodiscard]] bool MarkWindow();
    void MakeCoarse();
    [[nodiscard]] std::uint32_t Cheaper(std::uint32_t a, std::uint32_t b) const noexcept;
    [[nodiscard]] std::uint32_t BlockCode(std::span<const std::uint32_t> fineCodes,
                                          Place place) const noexcept;
    [[nodiscard]] std::uint32_t CodeAt(std::size_t state, Place place) noexcept;
    [[nodiscard]] std::uint32_t ViaCodeAt(std::size_t cell, Place place) noexcept;
    [[nodiscard]] std::size_t CoarseCellOf(Place finePlace) const noexcept;
    void MarkCorridor(std::size_t coarseEnd);
    [[nodiscard]] std::optional<std::size_t> RunOn(Grid& grid, std::span<const std::size_t> fromStates,
                                                   std::vector<std::size_t> toStates);
    [[nodiscard]] std::vector<std::size_t> StatesTo(std::size_t end) const;
    [[nodiscard]] bool IsEnd(std::size_t state) const noexcept;
    void Step(const Expanded& from, unsigned direction) noexcept;
    void Via(const Expanded& from) noexcept;
    [[nodiscard]] std::size_t Before(std::size_t state) const noexcept;
    [[nodiscard]] FoundPath Trace(std::size_t end) const;

    const model::Board* m_board;
    const model::RoutingFacts* m_facts;
    const PathQuery* m_query;
    std::span<const SearchCopper> m_copper;
    Grids* m_grids;
    Grid* m_grid; // the grid being marked or searched: the fine one, or the coarse one during its search
    bool m_canHaveVias;
    bool m_isCorridorOnly = false; // the fine search may enter only cells of the corridor
    // The search under way dropped a way because its cost was too large to store (2^32 nm or more).
    bool m_isCostCapped = false;
    model::Box m_endBox;                  // round every end cell: the distance estimate's goal
    std::vector<std::size_t> m_endStates; // the ends of the search under way (RunOn), sorted
    std::vector<EndState> m_fromStates;   // the fine search's starts, with what each belongs to, sorted
    std::vector<EndState> m_toStates;     // and its ends
    bool m_isFromCentre = false;          // the first pad's own starts are its centre cell (EndCellsOf)
    bool m_isToCentre = false;            // the last pad's own ends are its centre cell
};

model::Box Search::PadBox(const model::PadIndex pad) const noexcept
{
    return model::BoxAt(m_facts->padLibCopper[pad.value], m_board->GetPose(m_board->GetPart(pad)));
}

std::uint64_t Search::PadLayers(const model::PadIndex pad) const noexcept
{
    return IndexMask(m_facts->padCopperLayers[pad.value], *m_facts);
}

bool Search::IsOwnNet(const std::optional<model::NetIndex> net) const noexcept
{
    return net && net->value == m_query->net.value;
}

// The clearance between the query's net and `other` (none: no net) on `layer`: the larger of theirs and the
// board's minimum.
std::int64_t Search::ClearanceWithNm(const std::optional<model::NetIndex> other,
                                     const std::size_t layer) const noexcept
{
    const std::int64_t own = m_facts->SizesFor(m_query->net, layer).clearance.GetValue();
    const std::int64_t theirs = other ? m_facts->SizesFor(*other, layer).clearance.GetValue() : 0;
    return std::max({own, theirs, m_facts->minimums.clearance.GetValue()});
}

// The corridor's shapes (the rule's window): the planned way's lines and both pads, grown by the reach; with
// no way, the box round both pads, grown by the reach.
std::vector<Shape> Search::Corridor() const
{
    const std::int64_t reachNm = m_query->reachNm.GetValue();
    const model::Box from = PadBox(m_query->from);
    const model::Box to = PadBox(m_query->to);
    std::vector<Shape> corridor;
    if (m_query->way.empty()) {
        const model::Box both{{std::min(from.min.x, to.min.x) - core::Nm(reachNm),
                               std::min(from.min.y, to.min.y) - core::Nm(reachNm)},
                              {std::max(from.max.x, to.max.x) + core::Nm(reachNm),
                               std::max(from.max.y, to.max.y) + core::Nm(reachNm)}};
        corridor.push_back(GrownBox(both, 0));
        return corridor;
    }
    corridor.push_back(GrownBox(from, reachNm));
    corridor.push_back(GrownBox(to, reachNm));
    for (std::size_t i = 0; i < m_query->way.size(); ++i) {
        const model::Point next = m_query->way[std::min(i + 1, m_query->way.size() - 1)];
        corridor.push_back(GrownLine(m_query->way[i], next, reachNm));
    }
    return corridor;
}

// Whether a hole of `part` holds the centre of one of that part's pads on the query's net: then it is that
// pad's own (a hole's box is its pad's copper and the hole together), and the route may go there.
bool Search::IsOwnHole(const model::PartIndex part, const model::Box& holeBox) const noexcept
{
    const model::PadIndex first = m_board->GetFirstPad(part);
    for (std::uint32_t k = 0; k < m_board->GetPadCount(part); ++k) {
        const model::PadIndex pad{first.value + k};
        const model::Point at = m_board->GetBoardPosition(pad);
        const bool isInside =
            at.x >= holeBox.min.x && at.x <= holeBox.max.x && at.y >= holeBox.min.y && at.y <= holeBox.max.y;
        if (isInside && IsOwnNet(m_board->GetNet(pad))) {
            return true;
        }
    }
    return false;
}

// M7b-T8: marks the query's walls (KiCad's router's own shapes) in `codes`: one layer's, for a track's centre
// there, or (no layer) every layer's, for a via. How far the centre must stay from each wall, and whether it
// is a wall for this net at all, is solvers::CentreReachNm's answer: the same function the exact check uses
// (WallShapes.hpp's point 2), so the two can't drift apart. Each wall is grown by that reach and the search's
// corner margin; a wall whose box, so grown, lies outside the window is passed over.
void Search::MarkWalls(const std::span<std::uint32_t> codes, const std::optional<std::size_t> layer)
{
    const Grid& grid = *m_grid;
    const model::Box window = WindowBox(grid);
    const model::NetSizes& sizes = m_facts->SizesFor(m_query->net, layer.value_or(0));
    SearchCopper probe; // a piece of the net, as the search would lay it: its ends don't matter
    probe.net = m_query->net;
    probe.kind = layer ? CopperKind::k_Track : CopperKind::k_Via;
    probe.layer = layer.value_or(0);
    probe.widthNm = layer ? sizes.trackWidth : sizes.viaDiameter;
    probe.drillNm = layer ? core::Nm(0) : sizes.viaDrill;
    std::vector<MarkShape> marks;
    for (const model::Wall& wall : m_query->walls->walls) {
        const std::optional<std::int64_t> reach = CentreReachNm(wall, probe, *m_facts);
        if (!reach) {
            continue;
        }
        const std::int64_t grownNm = WithMarginNm(*reach);
        model::Box bounds = model::BoundsOf(wall.shape);
        bounds.min.x = bounds.min.x - core::Nm(grownNm);
        bounds.min.y = bounds.min.y - core::Nm(grownNm);
        bounds.max.x = bounds.max.x + core::Nm(grownNm);
        bounds.max.y = bounds.max.y + core::Nm(grownNm);
        if (bounds.max.x < window.min.x || window.max.x < bounds.min.x || bounds.max.y < window.min.y ||
            window.max.y < bounds.min.y) {
            continue;
        }
        marks.clear();
        MarksOf(wall.shape, grownNm, marks);
        for (const MarkShape& mark : marks) {
            switch (mark.kind) {
            case MarkKind::k_GrownBox:
                Mark(grid, codes, GrownBox(mark.box, mark.radiusNm), k_wall);
                break;
            case MarkKind::k_GrownLine:
                Mark(grid, codes, GrownLine(mark.a, mark.b, mark.radiusNm), k_wall);
                break;
            case MarkKind::k_Inside:
                MarkInside(grid, codes, std::span<const std::vector<model::Point>>(mark.ring, 1));
                break;
            }
        }
    }
}

// The board's fixed walls for a track's centre on `layer`, from the model's own boxes (a query with no walls
// of KiCad's router's, as before M7b): other nets' pad boxes, holes, the outline and the areas closed to
// tracks, each grown by what a track must keep from it; the inside of such an area is marked in `codes` here.
void Search::AddModelWalls(const std::span<std::uint32_t> codes, const std::size_t layer,
                           std::vector<Shape>& walls)
{
    const std::int64_t halfWidthNm = m_facts->SizesFor(m_query->net, layer).trackWidth.GetValue() / 2;
    const model::BoardMinimums& minimums = m_facts->minimums;
    for (std::uint32_t pad = 0; pad < m_board->PadCount(); ++pad) {
        const std::optional<model::NetIndex> net = m_board->GetNet({pad});
        if (!IsOwnNet(net) && ((PadLayers({pad}) >> layer) & 1U) != 0) {
            walls.push_back(GrownBox(PadBox({pad}), WithMarginNm(halfWidthNm + ClearanceWithNm(net, layer))));
        }
    }
    for (std::uint32_t part = 0; part < m_board->PartCount(); ++part) {
        const model::HoleIndex first = m_board->GetFirstHole({part});
        for (std::uint32_t k = 0; k < m_board->GetHoleCount({part}); ++k) {
            const model::Box box =
                model::BoxAt(m_board->GetHoleLibBox({first.value + k}), m_board->GetPose({part}));
            if (!IsOwnHole({part}, box)) {
                walls.push_back(GrownBox(box, WithMarginNm(halfWidthNm + minimums.holeClearance.GetValue())));
            }
        }
    }
    AddRingLines(m_board->GetOutlineRings(),
                 WithMarginNm(halfWidthNm + minimums.copperEdgeClearance.GetValue()), walls);
    for (const model::RuleArea& area : m_board->GetDesignConst().ruleAreas) {
        if (area.noTracks && ((IndicesNamed(area.layers, *m_facts) >> layer) & 1U) != 0) {
            AddRingLines(area.outlines, WithMarginNm(halfWidthNm), walls);
            MarkInside(*m_grid, codes, area.outlines);
        }
    }
}

// One slot's walls and passable items, for the track's centre (the header's "Free").
void Search::MarkSlot(const std::size_t slot)
{
    Grid& grid = *m_grid;
    const std::size_t layer = grid.slotLayer[slot];
    const std::span<std::uint32_t> codes = std::span(grid.code).subspan(slot * grid.cells, grid.cells);
    const std::int64_t halfWidthNm = m_facts->SizesFor(m_query->net, layer).trackWidth.GetValue() / 2;
    std::vector<Shape> walls;
    if (m_query->walls != nullptr) {
        MarkWalls(codes, layer);
    } else {
        AddModelWalls(codes, layer, walls);
    }
    for (const SearchCopper& refused : m_query->closed) { // M7b-T8: the cells its centre line passes
        if (refused.kind == CopperKind::k_Track && refused.layer == layer) {
            walls.push_back(GrownLine(refused.a, refused.b, k_searchCellNm / 2));
        }
    }
    for (const Shape& wall : walls) {
        Mark(grid, codes, wall, k_wall);
    }
    MarkCopper(codes, layer, {halfWidthNm, 0});
}

// The copper of other nets in `codes`: on `layer` (tracks there, and every via) or, with no layer, every
// item (for a via). Each item reaches its own half width plus the probe's radius plus the clearance; for a
// via probe, another via's hole also keeps the board's hole-to-hole distance from the probe's hole.
void Search::MarkCopper(const std::span<std::uint32_t> codes, const std::optional<std::size_t> layer,
                        const Probe& probe)
{
    for (std::uint32_t i = 0; i < m_copper.size(); ++i) {
        const SearchCopper& item = m_copper[i];
        const bool isOnLayer = item.kind == CopperKind::k_Via || !layer || item.layer == *layer;
        if (IsOwnNet(item.net) || !isOnLayer) {
            continue;
        }
        // A track's on its own layer; a via's on the layer being marked (a via probe: the first).
        const std::size_t clearanceLayer = item.kind == CopperKind::k_Via ? layer.value_or(0) : item.layer;
        std::int64_t grownNm =
            (item.widthNm.GetValue() / 2) + probe.radiusNm + ClearanceWithNm(item.net, clearanceLayer);
        if (probe.drillRadiusNm > 0 && item.kind == CopperKind::k_Via) {
            grownNm = std::max(grownNm, (item.drillNm.GetValue() / 2) + probe.drillRadiusNm +
                                            m_facts->minimums.holeToHole.GetValue());
        }
        const bool isWall = item.isLocked || m_query->pricesNm[i] < 0;
        Mark(*m_grid, codes, GrownLine(item.a, item.b, WithMarginNm(grownNm)), isWall ? k_wall : i);
    }
}

// Where a through via of the net fits (the header): clear of every pad, hole, the outline, keepouts that
// forbid vias, and other nets' copper (passable for its price).
void Search::MarkVias()
{
    Grid& grid = *m_grid;
    if (!m_canHaveVias) {
        std::ranges::fill(grid.viaCode, k_wall);
        return;
    }
    const model::NetSizes& sizes = m_facts->SizesFor(m_query->net, 0);
    const std::int64_t radiusNm = sizes.viaDiameter.GetValue() / 2;
    const std::int64_t drillRadiusNm = sizes.viaDrill.GetValue() / 2;
    const model::BoardMinimums& minimums = m_facts->minimums;
    std::vector<Shape> walls;
    if (m_query->walls != nullptr) {
        MarkWalls(grid.viaCode, std::nullopt);
    } else {
        for (std::uint32_t pad = 0; pad < m_board->PadCount(); ++pad) {
            const std::optional<model::NetIndex> net = m_board->GetNet({pad});
            const std::int64_t theirsNm = net ? m_facts->SizesFor(*net, 0).clearance.GetValue() : 0;
            const std::int64_t clearanceNm =
                std::max({sizes.clearance.GetValue(), theirsNm, minimums.clearance.GetValue()});
            walls.push_back(GrownBox(PadBox({pad}), WithMarginNm(radiusNm + clearanceNm)));
        }
        const std::int64_t holeReachNm = std::max(radiusNm + minimums.holeClearance.GetValue(),
                                                  drillRadiusNm + minimums.holeToHole.GetValue());
        for (std::uint32_t part = 0; part < m_board->PartCount(); ++part) {
            const model::HoleIndex first = m_board->GetFirstHole({part});
            for (std::uint32_t k = 0; k < m_board->GetHoleCount({part}); ++k) {
                const model::Box box =
                    model::BoxAt(m_board->GetHoleLibBox({first.value + k}), m_board->GetPose({part}));
                walls.push_back(GrownBox(box, WithMarginNm(holeReachNm)));
            }
        }
        AddRingLines(m_board->GetOutlineRings(),
                     WithMarginNm(radiusNm + minimums.copperEdgeClearance.GetValue()), walls);
        for (const model::RuleArea& area : m_board->GetDesignConst().ruleAreas) {
            if (area.noVias) {
                AddRingLines(area.outlines, WithMarginNm(radiusNm), walls);
                MarkInside(grid, grid.viaCode, area.outlines);
            }
        }
    }
    for (const SearchCopper& refused : m_query->closed) { // M7b-T8: a refused via's cell
        if (refused.kind == CopperKind::k_Via) {
            walls.push_back(GrownLine(refused.a, refused.a, k_searchCellNm / 2));
        }
    }
    for (const Shape& wall : walls) {
        Mark(grid, grid.viaCode, wall, k_wall);
    }
    MarkCopper(grid.viaCode, std::nullopt, {radiusNm, drillRadiusNm});
    MarkOwnVias(drillRadiusNm);
}

// M7b-T8 (BACKLOG B379): no new via nearer to a via of the net's own than the board's hole-to-hole distance
// (two holes never overlap, also where that distance is 0). On the very spot of such a via a path may still
// change layer: that is the same via, which is not written twice. So the cells round each own via are closed
// to vias, and its own cell is put back as it was.
void Search::MarkOwnVias(const std::int64_t drillRadiusNm)
{
    Grid& grid = *m_grid;
    std::vector<std::pair<std::size_t, std::uint32_t>> ownSpots; // a cell, and its code before
    std::vector<Shape> rings;
    for (const SearchCopper& item : m_copper) {
        if (item.kind != CopperKind::k_Via || !IsOwnNet(item.net)) {
            continue;
        }
        for (const std::size_t cell : CellsIn({item.a, item.a})) {
            ownSpots.emplace_back(cell, grid.viaCode[cell]);
        }
        rings.push_back(GrownLine(item.a, item.a,
                                  WithMarginNm((item.drillNm.GetValue() / 2) + drillRadiusNm +
                                               m_facts->minimums.holeToHole.GetValue())));
    }
    for (const Shape& ring : rings) {
        Mark(grid, grid.viaCode, ring, k_wall);
    }
    for (const auto& [cell, code] : ownSpots) {
        grid.viaCode[cell] = code;
    }
}

// What entering a cell of `code` costs, beyond the step: an item's price, or nothing.
std::uint32_t Search::Price(const std::uint32_t code) const noexcept
{
    if (code == k_free || code == k_wall) {
        return 0;
    }
    return static_cast<std::uint32_t>(std::min<std::int64_t>(m_query->pricesNm[code], k_unreached - 1));
}

// What a track pays to enter a cell of `code` at `place` on `slot`, beyond the step: an item's price, and
// with a memory (M7b-T12, PathQuery::memory) its price for each time copper was taken out in that place on
// that layer. Nothing for a free cell: the memory is paid only where copper must be taken out.
std::uint64_t Search::EnterNm(const std::uint32_t code, const Place place,
                              const std::size_t slot) const noexcept
{
    if (code == k_free || code == k_wall) {
        return 0;
    }
    std::uint64_t priceNm = Price(code);
    if (m_query->memory != nullptr) {
        priceNm += static_cast<std::uint64_t>(m_query->memoryPriceNm) *
                   m_query->memory->CountAt(m_grid->CentreAt(place), m_grid->slotLayer[slot]);
    }
    return priceNm;
}

// The same for a via that enters an item: a via is on every layer, so it pays the place's highest count.
std::uint64_t Search::EnterByViaNm(const std::uint32_t code, const Place place) const noexcept
{
    if (code == k_free || code == k_wall) {
        return 0;
    }
    std::uint64_t priceNm = Price(code);
    if (m_query->memory != nullptr) {
        priceNm += static_cast<std::uint64_t>(m_query->memoryPriceNm) *
                   m_query->memory->HighestAt(m_grid->CentreAt(place));
    }
    return priceNm;
}

// The window's cells whose centres are in `box`; if none (a pad smaller than a cell), the cell its centre is
// in, if the window has it.
std::vector<std::size_t> Search::CellsIn(const model::Box& box) const
{
    std::vector<std::size_t> cells;
    for (std::int64_t row = FirstIndexFrom(ToDouble(box.min.y)); row <= LastIndexTo(ToDouble(box.max.y));
         ++row) {
        for (std::int64_t column = FirstIndexFrom(ToDouble(box.min.x));
             column <= LastIndexTo(ToDouble(box.max.x)); ++column) {
            if (const std::optional<std::size_t> cell = m_grid->CellAt({row, column})) {
                cells.push_back(*cell);
            }
        }
    }
    if (cells.empty()) {
        const double x = (ToDouble(box.min.x) + ToDouble(box.max.x)) / 2.0;
        const double y = (ToDouble(box.min.y) + ToDouble(box.max.y)) / 2.0;
        const auto cellOf = [](const double v) {
            return static_cast<std::int64_t>(std::floor(v / static_cast<double>(k_searchCellNm)));
        };
        if (const std::optional<std::size_t> cell = m_grid->CellAt({cellOf(y), cellOf(x)})) {
            cells.push_back(*cell);
        }
    }
    return cells;
}

// The cell that holds `pad`'s centre point (its board position), if the window has it.
std::optional<std::size_t> Search::CentreCellOf(const model::PadIndex pad) const
{
    const model::Point at = m_board->GetBoardPosition(pad);
    const auto indexOf = [](const core::Nm v) {
        return static_cast<std::int64_t>(std::floor(ToDouble(v) / static_cast<double>(k_searchCellNm)));
    };
    return m_grid->CellAt({indexOf(at.y), indexOf(at.x)});
}

// Bit s: slot s is a layer `pad` has copper on.
std::uint64_t Search::SlotsOf(const model::PadIndex pad) const noexcept
{
    const std::uint64_t layers = PadLayers(pad);
    std::uint64_t slots = 0;
    for (std::size_t slot = 0; slot < m_grid->slotLayer.size(); ++slot) {
        slots |= ((layers >> m_grid->slotLayer[slot]) & 1U) << slot;
    }
    return slots;
}

// Where a path may start or end at `pad` (the header, M7-T12i): the cell that holds its centre point, if
// that cell isn't a wall on one of the pad's slots (`isCentre`); otherwise every cell in its copper
// (CellsIn).
std::vector<std::size_t> Search::EndCellsOf(const model::PadIndex pad, bool& isCentre) const
{
    const Grid& grid = *m_grid;
    const std::uint64_t slots = SlotsOf(pad);
    isCentre = false;
    if (const std::optional<std::size_t> centre = CentreCellOf(pad)) {
        for (std::size_t slot = 0; slot < grid.slotLayer.size(); ++slot) {
            if (((slots >> slot) & 1U) != 0 && grid.code[(slot * grid.cells) + *centre] != k_wall) {
                isCentre = true;
                return {*centre};
            }
        }
    }
    return CellsIn(PadBox(pad));
}

// The 8-direction distance from `at` to the box round the end cells (the last pad's box, and with join
// anywhere every end cell on copper joined to it): never more than the path's cost from there.
std::uint32_t Search::EstimateNm(const model::Point at) const noexcept
{
    const std::int64_t dx = std::max({m_endBox.min.x.GetValue() - at.x.GetValue(), std::int64_t{0},
                                      at.x.GetValue() - m_endBox.max.x.GetValue()});
    const std::int64_t dy = std::max({m_endBox.min.y.GetValue() - at.y.GetValue(), std::int64_t{0},
                                      at.y.GetValue() - m_endBox.max.y.GetValue()});
    const std::int64_t shorter = std::min(dx, dy);
    const std::int64_t estimateNm =
        (std::max(dx, dy) - shorter) + (shorter * k_diagonalStepCostNm / k_stepCostNm);
    return static_cast<std::uint32_t>(std::min<std::int64_t>(estimateNm, k_unreached - 1));
}

// `state` (whose cell is at `place`) reached for `gNm`, by `how`.
// NOLINTBEGIN(bugprone-easily-swappable-parameters): the cost, then how it came; the tests check both
void Search::Push(const std::size_t state, const Place place, const std::uint64_t gNm,
                  const std::uint16_t how) noexcept
// NOLINTEND(bugprone-easily-swappable-parameters)
{
    Grid& grid = *m_grid;
    StateRecord& record = grid.node[state];
    record.gNm = static_cast<std::uint32_t>(gNm);
    record.parent = how;
    record.row = static_cast<std::uint16_t>(place.row - grid.rowMin); // read if it fits (RunOn)
    // M7b-T13: a queued state keeps its estimate, so it isn't worked out again.
    if (record.heapPlace == k_absent) {
        record.hNm = EstimateNm(grid.CentreAt(place));
    }
    grid.Queue(static_cast<std::uint32_t>(state));
}

// The starts: each of `states` (the first pad's cells on its layers, and with join anywhere the cells of
// copper joined to it) that isn't a wall.
void Search::Seed(const std::span<const std::size_t> states)
{
    const Grid& grid = *m_grid;
    for (const std::size_t state : states) {
        const Place place = grid.PlaceOf(state % grid.cells);
        const std::uint32_t code = CodeAt(state, place);
        if (code != k_wall) {
            Push(state, place, EnterNm(code, place, state / grid.cells), k_isStart | k_hasNoDirection);
        }
    }
}

// One of the search's end states: in the last pad on one of its layers, or on copper joined to it.
bool Search::IsEnd(const std::size_t state) const noexcept
{
    return std::ranges::binary_search(m_endStates, state);
}

// M7b-T10: the window's cells whose centres lie exactly on `track`'s centre line, in its order, into `cells`.
// A track our own writer made runs through cell centres; a leg to a pad's centre point mostly doesn't, and
// gives none. Sampled every half cell along the longer axis, so no such cell is passed over.
void Search::AddLineCells(const SearchCopper& track, std::vector<std::size_t>& cells) const
{
    const Grid& grid = *m_grid;
    const std::int64_t ax = track.a.x.GetValue();
    const std::int64_t ay = track.a.y.GetValue();
    const std::int64_t dx = track.b.x.GetValue() - ax;
    const std::int64_t dy = track.b.y.GetValue() - ay;
    const std::int64_t steps = (std::max(std::abs(dx), std::abs(dy)) / (k_searchCellNm / 2)) + 1;
    const auto indexOf = [](const std::int64_t v) {
        return static_cast<std::int64_t>(
            std::floor(static_cast<double>(v) / static_cast<double>(k_searchCellNm)));
    };
    std::optional<std::size_t> last;
    for (std::int64_t k = 0; k <= steps; ++k) {
        const Place place{indexOf(ay + (dy * k / steps)), indexOf(ax + (dx * k / steps))};
        const std::optional<std::size_t> cell = grid.CellAt(place);
        if (!cell || cell == last) {
            continue;
        }
        const model::Point centre = grid.CentreAt(place);
        const std::int64_t cx = centre.x.GetValue() - ax;
        const std::int64_t cy = centre.y.GetValue() - ay;
        const bool isOnLine =
            cx * dy == cy * dx && cx * dx + cy * dy >= 0 && cx * dx + cy * dy <= dx * dx + dy * dy;
        if (isOnLine) {
            cells.push_back(*cell);
            last = cell;
        }
    }
}

// M7b-T11 (the M7b plan's T11 rule, point 6): for a fixed track (the board's own copper, not on our grid),
// the window's cells whose centres lie within a quarter of its width of its centre line, between its ends,
// into `cells`, each once. A path that ends there ends inside the track's copper, so KiCad joins the two.
// Every cell of the track's box, grown by that reach, is looked at once.
void Search::AddInsideCells(const SearchCopper& track, std::vector<std::size_t>& cells) const
{
    const Grid& grid = *m_grid;
    const double ax = ToDouble(track.a.x);
    const double ay = ToDouble(track.a.y);
    const double dx = ToDouble(track.b.x) - ax;
    const double dy = ToDouble(track.b.y) - ay;
    const double lengthSq = (dx * dx) + (dy * dy);
    const double reachNm = ToDouble(track.widthNm) / 4.0;
    // The box's rows and columns, clipped to the window's (a long track may cross far more than the window).
    const std::int64_t rowFrom = std::max(FirstIndexFrom(std::min(ay, ay + dy) - reachNm), grid.rowMin);
    const std::int64_t rowTo =
        std::min(LastIndexTo(std::max(ay, ay + dy) + reachNm), grid.rowMin + grid.RowCount() - 1);
    for (std::int64_t row = rowFrom; row <= rowTo; ++row) {
        const auto i = static_cast<std::size_t>(row - grid.rowMin);
        const std::int64_t columnTo =
            std::min(LastIndexTo(std::max(ax, ax + dx) + reachNm), grid.lastColumn[i]);
        for (std::int64_t column =
                 std::max(FirstIndexFrom(std::min(ax, ax + dx) - reachNm), grid.firstColumn[i]);
             column <= columnTo; ++column) {
            const std::optional<std::size_t> cell = grid.CellAt({row, column});
            if (!cell) {
                continue;
            }
            const model::Point centre = grid.CentreAt({row, column});
            const double cx = ToDouble(centre.x) - ax;
            const double cy = ToDouble(centre.y) - ay;
            const double along = (cx * dx) + (cy * dy);
            const double cross = (cx * dy) - (cy * dx);
            const bool isBetween = along >= 0.0 && along <= lengthSq;
            // |cross| / length <= reach, without a square root (a track of no length: its end point).
            const bool isNear = lengthSq > 0.0 ? cross * cross <= reachNm * reachNm * lengthSq
                                               : (cx * cx) + (cy * cy) <= reachNm * reachNm;
            if (isBetween && isNear) {
                cells.push_back(*cell);
            }
        }
    }
}

// Where a path may start (`mark` k_joinedToFrom) or end (k_joinedToTo) at `pad`, on the fine grid, sorted,
// each state once: the pad's own cells (EndCellsOf) on its layers, and with join anywhere
// (PathQuery::joined) the cells on the centre lines of the marked tracks, each on its track's layer, and the
// cells that hold the marked vias' centres, on every layer.
std::vector<EndState> Search::EndStatesOf(const model::PadIndex pad, const std::uint8_t mark,
                                          bool& isCentre) const
{
    const Grid& grid = *m_grid;
    std::vector<EndState> ends;
    const std::uint64_t padSlots = SlotsOf(pad);
    for (const std::size_t cell : EndCellsOf(pad, isCentre)) {
        for (std::size_t slot = 0; slot < grid.slotLayer.size(); ++slot) {
            if (((padSlots >> slot) & 1U) != 0) {
                ends.push_back({(slot * grid.cells) + cell, std::nullopt});
            }
        }
    }
    std::vector<std::size_t> cells;
    const model::Box window = WindowBox(grid);
    for (std::uint32_t i = 0; i < m_query->joined.size(); ++i) {
        const SearchCopper& item = m_copper[i];
        const bool isOutside =
            std::max(item.a.x, item.b.x) < window.min.x || window.max.x < std::min(item.a.x, item.b.x) ||
            std::max(item.a.y, item.b.y) < window.min.y || window.max.y < std::min(item.a.y, item.b.y);
        if (m_query->joined[i] != mark || isOutside) { // a net's copper far from the window gives no cell
            continue;
        }
        cells.clear();
        if (item.kind == CopperKind::k_Via) {
            cells = CellsIn({item.a, item.a});
        } else if (item.isLocked) {
            AddInsideCells(item, cells); // M7b-T11: the board's own copper, off our grid
        } else {
            AddLineCells(item, cells);
        }
        for (std::size_t slot = 0; slot < grid.slotLayer.size(); ++slot) {
            if (item.kind == CopperKind::k_Via || grid.slotLayer[slot] == item.layer) {
                for (const std::size_t cell : cells) {
                    ends.push_back({(slot * grid.cells) + cell, i});
                }
            }
        }
    }
    std::ranges::sort(ends);
    const auto [first, last] =
        std::ranges::unique(ends, {}, &EndState::state); // the pad's own, else the lowest item
    ends.erase(first, last);
    return ends;
}

// `ends` (states of the fine grid) as states of `grid` (the fine one, or the coarse one: each fine cell's
// coarse cell on the same slot), sorted, each once.
std::vector<std::size_t> Search::StatesOn(const Grid& grid, const std::span<const EndState> ends) const
{
    const Grid& fine = m_grids->fine;
    std::vector<std::size_t> states;
    states.reserve(ends.size());
    for (const EndState& end : ends) {
        const std::size_t slot = end.state / fine.cells;
        const std::size_t cell = end.state % fine.cells;
        states.push_back(&grid == &fine ? end.state : (slot * grid.cells) + CoarseCellOf(fine.PlaceOf(cell)));
    }
    std::ranges::sort(states);
    const auto [first, last] = std::ranges::unique(states);
    states.erase(first, last);
    return states;
}

// `box` grown to hold the cell of every end that belongs to copper (a cell: its centre and half a cell each
// way).
model::Box Search::BoxRound(model::Box box, const std::span<const EndState> ends) const
{
    const Grid& fine = m_grids->fine;
    const core::Nm half(k_searchCellNm / 2);
    for (const EndState& end : ends) {
        if (end.copper) {
            const model::Point centre = fine.CentreOf(end.state % fine.cells);
            box.min.x = std::min(box.min.x, centre.x - half);
            box.min.y = std::min(box.min.y, centre.y - half);
            box.max.x = std::max(box.max.x, centre.x + half);
            box.max.y = std::max(box.max.y, centre.y + half);
        }
    }
    return box;
}

// A step from `from` in `direction`, if it is a move (the header's "Moves").
void Search::Step(const Expanded& from, const unsigned direction) noexcept
{
    Grid& grid = *m_grid;
    const std::uint16_t how = from.how;
    const Place place = from.place;
    std::uint64_t turnNm = 0;
    if ((how & k_hasNoDirection) == 0) {
        const auto arrived = static_cast<unsigned>(how & k_directionBits);
        const unsigned diff = (direction + k_directionCount - arrived) % k_directionCount;
        const unsigned turn = std::min(diff, k_directionCount - diff);
        if (turn > 2 && grid.scale == 1) {
            return; // sharper than 90°: not a move on the fine grid (the coarse search allows it, the header)
        }
        turnNm = TurnNm(turn);
    }
    const Place step = StepOf(direction);
    const Place to{place.row + step.row, place.column + step.column};
    const std::optional<std::size_t> next = grid.CellAt(to);
    if (!next) {
        return;
    }
    const std::size_t nextState = (from.slot * grid.cells) + next.value_or(0);
    const std::uint32_t nextCode = CodeAt(nextState, to);
    if (nextCode == k_wall || grid.node[nextState].heapPlace == k_done) {
        return;
    }
    if (m_isCorridorOnly && m_grids->isInCorridor[CoarseCellOf(to)] == 0) {
        return;
    }
    const std::uint64_t enterNm = nextCode != from.code ? EnterNm(nextCode, to, from.slot) : 0;
    const std::uint64_t stepNm = (direction % 2 == 0 ? k_stepNm : k_diagonalStepNm) * grid.scale;
    const std::uint64_t gNm = from.gNm + stepNm + turnNm + enterNm;
    m_isCostCapped = m_isCostCapped || gNm >= k_unreached;
    if (gNm < grid.node[nextState].gNm) {
        Push(nextState, to, gNm, static_cast<std::uint16_t>(direction));
    }
}

// A through via at `from`'s cell, to every other slot, if one fits there.
void Search::Via(const Expanded& from) noexcept
{
    Grid& grid = *m_grid;
    const std::size_t slot = from.slot;
    const std::size_t cell = from.cell;
    const Place place = from.place;
    const std::uint32_t via = ViaCodeAt(cell, place);
    if (via == k_wall) {
        return;
    }
    const auto how = static_cast<std::uint16_t>(k_byVia | k_hasNoDirection | (slot << k_fromSlotShift));
    const std::uint64_t viaGNm =
        from.gNm + static_cast<std::uint64_t>(m_query->viaCostNm) + EnterByViaNm(via, place);
    for (std::size_t other = 0; other < grid.slotLayer.size(); ++other) {
        const std::size_t nextState = (other * grid.cells) + cell;
        const std::uint32_t landed = CodeAt(nextState, place);
        const bool isOpen = other != slot && landed != k_wall && grid.node[nextState].heapPlace != k_done;
        // The item the via lands in on the new layer, if it isn't the one the via itself enters.
        const std::uint64_t gNm = viaGNm + (landed != via ? EnterNm(landed, place, other) : 0);
        m_isCostCapped = m_isCostCapped || (isOpen && gNm >= k_unreached);
        if (isOpen && gNm < grid.node[nextState].gNm) {
            Push(nextState, place, gNm, how);
        }
    }
}

// The state the path came from to `state` (not a start).
std::size_t Search::Before(const std::size_t state) const noexcept
{
    const Grid& grid = *m_grid;
    const std::uint16_t how = grid.node[state].parent;
    const std::size_t cell = state % grid.cells;
    if ((how & k_byVia) != 0) {
        return (static_cast<std::size_t>(how >> k_fromSlotShift) * grid.cells) + cell;
    }
    const Place place = grid.PlaceOf(cell);
    const Place step = StepOf(how & k_directionBits);
    const std::optional<std::size_t> before = grid.CellAt({place.row - step.row, place.column - step.column});
    PB_INVARIANT(before.has_value(), "PathSearch: a step from outside the window");
    return ((state / grid.cells) * grid.cells) + before.value_or(cell);
}

// The states of the path to `end`, from its start.
std::vector<std::size_t> Search::StatesTo(const std::size_t end) const
{
    const Grid& grid = *m_grid;
    std::vector<std::size_t> states{end};
    while ((grid.node[states.back()].parent & k_isStart) == 0) {
        states.push_back(Before(states.back()));
    }
    std::ranges::reverse(states);
    return states;
}

// The path to `end` as the header's FoundPath: a corner where it starts, at each turn and via, and where it
// ends; the items it enters.
FoundPath Search::Trace(const std::size_t end) const
{
    const Grid& grid = *m_grid;
    const std::vector<std::size_t> states = StatesTo(end);
    FoundPath path;
    path.costNm = grid.node[end].gNm;
    // What the path starts and ends on: the pad (then whether at its centre cell), or an item of the copper.
    const auto ownerOf = [](const std::vector<EndState>& ends, const std::size_t state) {
        const auto found = std::ranges::lower_bound(ends, state, {}, &EndState::state);
        return found != ends.end() && found->state == state ? found->copper : std::nullopt;
    };
    path.fromCopper = ownerOf(m_fromStates, states.front());
    path.toCopper = ownerOf(m_toStates, states.back());
    path.isFromCentre = m_isFromCentre && !path.fromCopper;
    path.isToCentre = m_isToCentre && !path.toCopper;
    const auto corner = [&](const std::size_t state) {
        return PathCorner{grid.CentreOf(state % grid.cells), grid.slotLayer[state / grid.cells]};
    };
    const auto enter = [&](const std::uint32_t code) {
        if (code != k_free && code != k_wall) {
            path.entered.push_back(code);
        }
    };
    path.corners.push_back(corner(states.front()));
    enter(grid.code[states.front()]);
    std::optional<std::uint16_t> lastDirection;
    for (std::size_t i = 1; i < states.size(); ++i) {
        const std::uint16_t how = grid.node[states[i]].parent;
        if ((how & k_byVia) != 0) {
            path.corners.push_back(corner(states[i]));
            ++path.vias;
            enter(grid.viaCode[states[i] % grid.cells]);
        } else {
            const std::uint16_t direction = how & k_directionBits;
            const PathCorner turn = corner(states[i - 1]);
            if (lastDirection.value_or(direction) != direction && path.corners.back().at != turn.at) {
                path.corners.push_back(turn);
            }
            lastDirection = direction;
        }
        if (grid.code[states[i]] != grid.code[states[i - 1]]) {
            enter(grid.code[states[i]]);
        }
    }
    if (const PathCorner last = corner(states.back()); path.corners.back() != last) {
        path.corners.push_back(last);
    }
    std::ranges::sort(path.entered);
    const auto [first, last] = std::ranges::unique(path.entered);
    path.entered.erase(first, last);
    return path;
}

// The fine grid's window, walls, passable items and via places. False if the net has no layer to search on.
bool Search::MarkWindow()
{
    Grid& grid = m_grids->fine;
    m_grid = &grid;
    const std::uint64_t layers =
        m_query->layers & IndexMask(m_facts->netTrackLayers[m_query->net.value], *m_facts);
    grid.slotLayer.clear();
    for (std::size_t layer = 0; layer < m_facts->copperLayers.size(); ++layer) {
        if (((layers >> layer) & 1U) != 0) {
            grid.slotLayer.push_back(layer);
        }
    }
    grid.closed = 0;
    if (grid.slotLayer.empty()) {
        grid.cells = 0;
        return false;
    }
    MakeWindow(grid, Corridor(), grid.slotLayer.size());
    PB_ASSERT_ALWAYS(grid.slotLayer.size() * grid.cells < k_unreached, "PathSearch: a window too large");
    for (std::size_t slot = 0; slot < grid.slotLayer.size(); ++slot) {
        MarkSlot(slot);
    }
    MarkVias();
    return true;
}

// The cheaper of two cells' codes to enter: free, then the item with the lower price (then the lower
// number), then a wall.
std::uint32_t Search::Cheaper(const std::uint32_t a, const std::uint32_t b) const noexcept
{
    if (a == k_wall || b == k_wall) {
        return a == k_wall ? b : a;
    }
    if (a == k_free || b == k_free) {
        return k_free;
    }
    const std::uint32_t priceA = Price(a);
    const std::uint32_t priceB = Price(b);
    if (priceA != priceB) {
        return priceA < priceB ? a : b;
    }
    return std::min(a, b);
}

// The cheapest code among the fine cells of the coarse cell at `place` (Cheaper), from `fineCodes` (one fine
// slot's codes, or the fine via codes): a wall only if all of them are walls, or if the window has none.
std::uint32_t Search::BlockCode(const std::span<const std::uint32_t> fineCodes,
                                const Place place) const noexcept
{
    const Grid& fine = m_grids->fine;
    std::uint32_t code = k_wall;
    const std::int64_t rowFrom = std::max(place.row * k_coarseScale, fine.rowMin);
    const std::int64_t rowTo =
        std::min(((place.row + 1) * k_coarseScale) - 1, fine.rowMin + fine.RowCount() - 1);
    for (std::int64_t row = rowFrom; row <= rowTo; ++row) {
        const auto i = static_cast<std::size_t>(row - fine.rowMin);
        const std::int64_t from = std::max(place.column * k_coarseScale, fine.firstColumn[i]);
        const std::int64_t to = std::min(((place.column + 1) * k_coarseScale) - 1, fine.lastColumn[i]);
        for (std::int64_t column = from; column <= to; ++column) {
            code = Cheaper(
                code, fineCodes[fine.rowOffset[i] + static_cast<std::size_t>(column - fine.firstColumn[i])]);
            if (code == k_free) {
                return code; // nothing is cheaper
            }
        }
    }
    return code;
}

// The code of `state` (a cell at `place` on a slot) on the grid being searched. M7b-T13: a coarse cell's code
// is worked out from its fine cells when it is first read, and kept (MakeCoarse); a fine cell's is always
// known.
std::uint32_t Search::CodeAt(const std::size_t state, const Place place) noexcept
{
    std::uint32_t& code = m_grid->code[state];
    if (code == k_unknown) {
        const Grid& fine = m_grids->fine;
        const std::size_t slot = state / m_grid->cells;
        code = BlockCode(std::span<const std::uint32_t>(fine.code).subspan(slot * fine.cells, fine.cells),
                         place);
    }
    return code;
}

// The same for a via in `cell` (at `place`).
std::uint32_t Search::ViaCodeAt(const std::size_t cell, const Place place) noexcept
{
    std::uint32_t& code = m_grid->viaCode[cell];
    if (code == k_unknown) {
        code = BlockCode(m_grids->fine.viaCode, place);
    }
    return code;
}

// The coarse cell that holds the fine cell at `finePlace` (a cell of the fine window).
std::size_t Search::CoarseCellOf(const Place finePlace) const noexcept
{
    const Grid& coarse = m_grids->coarse;
    const auto i = static_cast<std::size_t>(FloorDiv(finePlace.row, k_coarseScale) - coarse.rowMin);
    return coarse.rowOffset[i] +
           static_cast<std::size_t>(FloorDiv(finePlace.column, k_coarseScale) - coarse.firstColumn[i]);
}

// The coarse grid from the fine one (the header): each coarse cell is the block of k_coarseScale x
// k_coarseScale fine cells on the same grid lines, as far as the window has them. On each slot, and for a
// via, it takes the cheapest code among its fine cells: a wall only if all of them are walls. M7b-T13: here
// only its rows and columns are set, and every code is "not known yet": the search works out the codes of
// the cells it reads (CodeAt), so the fine cells far from where it looks are never read.
void Search::MakeCoarse()
{
    const Grid& fine = m_grids->fine;
    Grid& coarse = m_grids->coarse;
    coarse.cellNm = k_coarseCellNm;
    coarse.scale = static_cast<std::uint64_t>(k_coarseScale);
    coarse.slotLayer = fine.slotLayer;
    coarse.rowMin = FloorDiv(fine.rowMin, k_coarseScale);
    const std::int64_t rows =
        fine.RowCount() > 0 ? FloorDiv(fine.rowMin + fine.RowCount() - 1, k_coarseScale) - coarse.rowMin + 1
                            : 0;
    coarse.firstColumn.assign(static_cast<std::size_t>(rows), std::numeric_limits<std::int64_t>::max());
    coarse.lastColumn.assign(static_cast<std::size_t>(rows), std::numeric_limits<std::int64_t>::lowest());
    for (std::int64_t r = 0; r < fine.RowCount(); ++r) {
        const auto i = static_cast<std::size_t>(r);
        if (fine.firstColumn[i] > fine.lastColumn[i]) {
            continue; // an empty row
        }
        const auto to = static_cast<std::size_t>(FloorDiv(fine.rowMin + r, k_coarseScale) - coarse.rowMin);
        coarse.firstColumn[to] =
            std::min(coarse.firstColumn[to], FloorDiv(fine.firstColumn[i], k_coarseScale));
        coarse.lastColumn[to] = std::max(coarse.lastColumn[to], FloorDiv(fine.lastColumn[i], k_coarseScale));
    }
    coarse.CountCells();
    coarse.code.assign(fine.slotLayer.size() * coarse.cells, k_unknown);
    coarse.viaCode.assign(coarse.cells, k_unknown);
}

// The corridor (the header): every coarse cell within k_corridorCells of a cell of the coarse path to
// `coarseEnd`, along both axes. The path starts and ends in the pads' own coarse cells, so those are in it.
void Search::MarkCorridor(const std::size_t coarseEnd)
{
    const Grid& coarse = m_grids->coarse;
    std::vector<std::uint8_t>& isIn = m_grids->isInCorridor;
    isIn.assign(coarse.cells, 0);
    std::optional<std::size_t> lastCell;
    for (const std::size_t state : StatesTo(coarseEnd)) {
        const std::size_t cell = state % coarse.cells;
        if (lastCell == cell) {
            continue; // a via: the same cell again
        }
        lastCell = cell;
        const Place place = coarse.PlaceOf(cell);
        for (std::int64_t row = place.row - k_corridorCells; row <= place.row + k_corridorCells; ++row) {
            for (std::int64_t column = place.column - k_corridorCells;
                 column <= place.column + k_corridorCells; ++column) {
                if (const std::optional<std::size_t> near = coarse.CellAt({row, column})) {
                    isIn[*near] = 1;
                }
            }
        }
    }
}

// One search on `grid` (the fine one or the coarse one), from `fromStates` to `toStates` (states of that
// grid): the end state it reached, or nothing. `grid.closed` then says how many states it closed.
std::optional<std::size_t> Search::RunOn(Grid& grid, const std::span<const std::size_t> fromStates,
                                         std::vector<std::size_t> toStates)
{
    m_grid = &grid;
    grid.ClearSearch();
    m_isCostCapped = false;
    m_endStates = std::move(toStates); // sorted (StatesOn)
    Seed(fromStates);
    while (!grid.heap.empty()) {
        const std::size_t state = grid.PopEarliest();
        ++grid.closed;
        if (IsEnd(state)) {
            return state;
        }
        // The state's slot, cell, cost and code, worked out once here for its nine moves (M7b-T13: a division
        // is slow, and each move queues states, after which its record would be read again).
        Expanded from;
        from.slot = state / grid.cells;
        from.cell = state - (from.slot * grid.cells);
        const StateRecord& record = grid.node[state];
        from.place =
            grid.RowCount() <= k_rowsInRecord ? grid.PlaceIn(from.cell, record.row) : grid.PlaceOf(from.cell);
        from.gNm = record.gNm;
        from.how = record.parent;
        // Known: it was read (CodeAt) before the state was queued.
        from.code = grid.code[state];
        for (unsigned direction = 0; direction < k_directionCount; ++direction) {
            Step(from, direction);
        }
        Via(from);
    }
    return std::nullopt;
}

std::optional<FoundPath> Search::Run(const bool isCoarseFirst)
{
    if (!MarkWindow()) {
        return std::nullopt;
    }
    Grid& fine = m_grids->fine;
    m_fromStates = EndStatesOf(m_query->from, k_joinedToFrom, m_isFromCentre);
    m_toStates = EndStatesOf(m_query->to, k_joinedToTo, m_isToCentre);
    m_endBox = BoxRound(PadBox(m_query->to), m_toStates);
    const std::vector<std::size_t> fromStates = StatesOn(fine, m_fromStates);
    const std::vector<std::size_t> toStates = StatesOn(fine, m_toStates);
    std::size_t closed = 0;
    std::optional<std::size_t> end;
    if (isCoarseFirst) {
        MakeCoarse();
        const std::optional<std::size_t> coarseEnd = RunOn(
            m_grids->coarse, StatesOn(m_grids->coarse, m_fromStates), StatesOn(m_grids->coarse, m_toStates));
        closed += m_grids->coarse.closed;
        if (!coarseEnd && !m_isCostCapped) {
            // Every fine path lies in coarse cells that aren't walls, one next to the other (the header), so
            // with no coarse path there is no fine one. (Unless the coarse search dropped a way for its cost:
            // a coarse path can pay for an item again and again where the fine path pays once. Then the fine
            // search below decides.)
            m_grid = &fine;
            fine.closed = closed;
            return std::nullopt;
        }
        if (coarseEnd) {
            MarkCorridor(*coarseEnd);
            m_isCorridorOnly = true;
            end = RunOn(fine, fromStates, toStates);
            closed += fine.closed;
            m_isCorridorOnly = false;
        }
    }
    if (!end) {
        end = RunOn(fine, fromStates, toStates);
        closed += fine.closed;
    }
    fine.closed = closed;
    return end ? std::optional<FoundPath>(Trace(*end)) : std::nullopt;
}

} // namespace

PathSearch::PathSearch(const model::Board& board, const model::RoutingFacts& facts)
    : m_board(&board), m_facts(&facts), m_memory(std::make_unique<Memory>())
{
}

PathSearch::~PathSearch() = default;
PathSearch::PathSearch(PathSearch&&) noexcept = default;
PathSearch& PathSearch::operator=(PathSearch&&) noexcept = default;

std::optional<FoundPath> PathSearch::Find(const PathQuery& query, const std::span<const SearchCopper> copper)
{
    return FindBy(query, copper, true);
}

std::optional<FoundPath> PathSearch::FindFineOnly(const PathQuery& query,
                                                  const std::span<const SearchCopper> copper)
{
    return FindBy(query, copper, false);
}

std::optional<FoundPath> PathSearch::FindBy(const PathQuery& query,
                                            const std::span<const SearchCopper> copper,
                                            const bool isCoarseFirst)
{
    PB_PRECONDITION(query.pricesNm.size() == copper.size(), "PathSearch::Find: one price per copper item");
    PB_PRECONDITION(copper.size() < k_unknown,
                    "PathSearch::Find: more copper items than a cell's code holds");
    PB_PRECONDITION(query.memoryPriceNm >= 0, "PathSearch::Find: a memory price below nothing");
    PB_PRECONDITION(query.net.value < m_board->NetCount(), "PathSearch::Find: no such net");
    PB_PRECONDITION(query.from.value < m_board->PadCount() && query.to.value < m_board->PadCount(),
                    "PathSearch::Find: no such pad");
    PB_PRECONDITION(query.reachNm.GetValue() > 0, "PathSearch::Find: a window of no reach");
    PB_PRECONDITION(query.viaCostNm >= 0, "PathSearch::Find: a via's price below nothing");
    PB_PRECONDITION(query.joined.empty() || query.joined.size() == copper.size(),
                    "PathSearch::Find: one join mark per copper item, or none");
    for (std::size_t i = 0; i < query.joined.size(); ++i) {
        PB_PRECONDITION(query.joined[i] == 0 || copper[i].net == std::optional<model::NetIndex>(query.net),
                        "PathSearch::Find: only the query's own net's copper can be joined to its pads");
    }
    Search search(*m_board, *m_facts, query, copper, m_memory->grids);
    return search.Run(isCoarseFirst);
}

std::size_t PathSearch::GetLastWindowCells() const noexcept
{
    return m_memory->grids.fine.cells;
}

std::size_t PathSearch::GetLastClosedStates() const noexcept
{
    return m_memory->grids.fine.closed;
}

} // namespace perfboard::solvers
