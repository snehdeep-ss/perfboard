// PathSearch (M7-T12h, the M7 plan's "M7-T12h rule", point 2): our own search for one connection's path, on a
// fine grid, on exact clearances, no KiCad. KiCad's walk-around searches nothing: it follows outlines toward
// one point, and in crowded places it is slow and gives up (the M7-T12h design's first look: 13.3 of 14.6 s
// of T12g's passes went to its redraws). Since Loom 2.0 (M7b-T8) every path Loom draws is one it found
// (solvers::RoutePasses), written on its own copper (solvers::RouteCopper).
//
// - Grid: square cells of k_searchCellNm, their edges on multiples of it, so a board always gives the same
//   cells. A cell is a place for the track's centre, on one copper layer.
// - Window: the cells within `reachNm` of the planned way or of either pad (with no way: the box round both
//   pads, grown by `reachNm`). Nothing outside it is looked at.
// - Free: a cell is free on a layer if a track of the net's width there, centred on it, keeps its clearance:
//   from all copper of another net (the larger of the two nets' clearances and the board's minimum); from
//   every hole but its own net's (the board's hole clearance; the model's hole box is its pad's copper and
//   the hole together, so it belongs to the pads whose centres it holds, and another net's through-hole pad
//   keeps the hole clearance from its copper too: safe, if a little wider than KiCad asks, BACKLOG B353);
//   from the outline (the copper-to-edge clearance); and from every keepout that forbids tracks on that
//   layer. Each obstacle is grown by a small margin as well: a straight step between two free cell centres
//   can cut into a grown obstacle only at a rounded corner, and by at most s²/(8r) (s a diagonal step, r that
//   obstacle's grown radius), so the margin is that, rounded up, plus 1 nm. Copper pours are not obstacles
//   (they are filled again after the import), and the net's own copper never is.
// - Walls: pads, holes, the outline, keepouts and copper marked locked. Copper Loom drew for other nets is
//   passable for the price the query gives each item (or a wall, if it gives k_wallPrice). Where such items
//   overlap, a cell keeps the lowest-numbered one, so only its price is charged there and only it is listed
//   as entered (the drawing takes out what is really in the way by its own geometry).
// - A through via may go in a cell if the net may have vias and the via fits there on every layer: clear of
//   every pad (its own net's too: no via in a pad), every hole (hole clearance, and hole to hole), the
//   outline, keepouts that forbid vias, and copper of another net (passable for its price, as for a track).
//   M7b-T8 (BACKLOG B379): and not nearer to a via of its own net than the board's hole-to-hole distance
//   (never overlapping one), but on the very spot of such a via, where the path uses that via.
// - Moves: 8 directions (KiCad's 45° routing), each to a free cell of the window; turns of 45° and 90° only.
// - Cost, in nm of track: the step's length, a turn's price, a via's price, and the price of each passable
//   item the path enters (as it enters; M7b-T12: plus the memory's price for that place, PathQuery::memory).
//   A* from the first pad to the last. M7-T12i (the M7 plan's rule, point 2): it starts at the cell that
//   holds the first pad's centre point (the pad's board position: KiCad's anchor, where its router joins a
//   pad) and ends at the cell that holds the last pad's, on the pad's layers where that cell isn't a wall, so
//   Loom can write the path as it stands (the cell's centre is at most 18 µm from the point). A pad whose
//   centre cell is a wall on all its layers keeps M7-T12h's rule: the cells whose centres are in its copper
//   (for a pad smaller than a cell, the cell its box's centre is in). FoundPath says which it was at each
//   end. The distance estimate is the 8-direction distance to the last pad's box. A turn's price is charged
//   on the way each cell was first reached most cheaply, so the path is the cheapest up to the turn prices
//   (and a way through a channel one cell wide that needs a sharp turn can be missed); after a via the next
//   step may go any way, free. Ties go by the lower distance estimate, then by the lower state (cell and
//   layer). M7b-T10, join anywhere (PathQuery::joined): a path may also start on copper joined to its first
//   pad and end on copper joined to its last; the distance estimate is then to the box round all its end
//   cells, so it is never too high. Costs are whole numbers, and the queue holds each state at most once, so
//   its memory is sized when a search starts and the search itself allocates nothing. The window and the
//   obstacles are cut from the board in doubles, so the same input gives the same path in every process of
//   the same build (across builds and machines: BACKLOG B92, as for the placement search).
//
// - Coarse first, then fine (M7-T12i, the M7 plan's rule, point 5; BACKLOG B350): most of a search's time
//   is its loop, and a wide window has about a million fine cells a layer. So a search first runs on a coarse
//   grid: cells of k_coarseCellNm, each a block of fine cells on the same grid lines. A coarse cell on a
//   layer (and for a via) takes the cheapest of its fine cells: free, else the item with the lowest price,
//   and a wall only if all of them are walls. The coarse search is the same search with steps of a coarse
//   cell, starting and ending at the coarse cells that hold the fine search's starts and ends; it may turn
//   any way (a sharper turn costs what a 90° turn does), so every fine path has a coarse path along it: if
//   the coarse search finds nothing, no fine path exists, and the search ends there. Otherwise the fine
//   search runs only in the corridor, the fine cells of every coarse cell within k_corridorReachNm of the
//   coarse path's cells (along both axes: a square reach), and its path is the result. If it finds none
//   there (the coarse grid is the kinder one), the fine search runs in the whole window, as before. So a
//   path is found wherever the fine search alone finds one, though not always the same path: a cheaper one
//   outside the corridor isn't seen. (The corridor search can even find a path the whole-window search
//   misses, since the fine search keeps one way into each cell: the header's turn prices.) One limit: a cost
//   of 2^32 nm or more is never stored, and a coarse path can pay for an item again where the fine path pays
//   once; if the coarse search dropped a way for that and found nothing, the fine search still runs in the
//   whole window.
//
// One search at a time per PathSearch (it keeps its memory between searches); the board and the facts must
// outlive it. Errors: a bad query is a bug (PB_PRECONDITION).

#pragma once

#include "perfboard/core/Units.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/model/Routing.hpp"
#include "perfboard/model/RoutingWalls.hpp"
#include "perfboard/solvers/PlaceMemory.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <span>
#include <vector>

namespace perfboard::solvers {

// The rule's numbers (its point 2), written before measuring, not tuned.
inline constexpr std::int64_t k_searchCellNm = 25'000;       // 0.025 mm
inline constexpr std::int64_t k_stepCostNm = 25'000;         // a straight step: its length
inline constexpr std::int64_t k_diagonalStepCostNm = 35'355; // a diagonal step: its length, rounded down
inline constexpr std::int64_t k_turn45CostNm = 25'000;       // one cell's length
inline constexpr std::int64_t k_turn90CostNm = 50'000;
// 12 mm of track since M7b-T14's tuning round (8 mm since M7-T12i's tuning round; it was 2 mm, written before
// measuring).
inline constexpr std::int64_t k_viaCostNm = 12'000'000;

// M7-T12i, the coarse search first (the header): its cell (4 x 4 fine cells), and how far the fine search's
// corridor reaches from the coarse path. Written before measuring, not tuned.
inline constexpr std::int64_t k_coarseCellNm = 100'000;      // 0.1 mm
inline constexpr std::int64_t k_corridorReachNm = 1'000'000; // 1 mm

// A price for an item the search may not enter at all.
inline constexpr std::int64_t k_wallPrice = -1;

// The search's corner margin (the header's "Free"): how far a straight step between two free cell centres can
// cut into an obstacle grown by `grownNm` (above 0), rounded up, plus 1 nm. The search grows every wall by
// its reach and this; L1-V2 (solvers::FindWalledInPads) asks the same, so the two can't drift apart.
[[nodiscard]] std::int64_t SearchMarginNm(std::int64_t grownNm) noexcept;

enum class CopperKind : std::uint8_t {
    k_Track, // from `a` to `b`, on one layer
    k_Via,   // a through via at `a`, on every layer
};

// One piece of copper already on the board that the search must see: a track or a via Loom drew, or the
// board's own locked copper.
struct SearchCopper
{
    CopperKind kind = CopperKind::k_Track;
    std::optional<model::NetIndex> net; // none: KiCad's net 0 (no net)
    std::size_t layer = 0;              // a track's: an index into the routing facts' copper layers
    model::Point a;
    model::Point b;        // a via: its centre again
    core::Nm widthNm;      // a track's width, a via's diameter
    core::Nm drillNm;      // a via's hole; 0 for a track
    bool isLocked = false; // the board's own: always a wall
    // L1-V2 (the M7c plan's T6a design, point 4): a power or ground join's stub or via, laid before the first
    // pass. Fixed like the board's own copper (`isLocked` is set too: never taken out by a pass, never split,
    // a wall for other nets, joined anywhere by its own net), but Loom's: it goes into the route's tracks.
    bool isPourJoin = false;
};

// One search: a connection's two pads (the model's), its net, the layers it may use, its planned way, the
// window's reach, and what entering each item of `copper` costs.
struct PathQuery
{
    model::PadIndex from;
    model::PadIndex to;
    model::NetIndex net;
    // The copper layers it may use (bit i: the facts' copper layer i); the search also keeps to the net's
    // own.
    std::uint64_t layers = 0;
    // The planned way (the global plan's cell centres, in order); empty: no plan.
    std::span<const model::Point> way;
    core::Nm reachNm;
    // By item of the search's `copper`: what entering it costs (nm of track), or k_wallPrice. Items of the
    // query's net and locked items ignore it.
    std::span<const std::int64_t> pricesNm;
    // What a via costs, in nm of track (M7-T12i: Loom's price is picked by a tuning round, so a query names
    // it).
    std::int64_t viaCostNm = k_viaCostNm;
    // M7b-T8 (the M7b plan's rule, point 3): copper the exact check refused for this connection. The cells a
    // refused track's centre line passes are walls on its layer for this query, and the cell of a refused
    // via is closed to vias. Nothing else about these pieces counts (not their width, not a clearance).
    // NOLINTNEXTLINE(readability-redundant-member-init): "{}" so a query needn't name it (GCC's warning)
    std::span<const SearchCopper> closed = {};
    // M7b-T8 (the M7b plan's rule, point 2): the board's fixed walls as KiCad's router holds them
    // (model/RoutingWalls.hpp: every pad's real shape on each layer, holes, text, drawn copper, keepouts, the
    // edge). Given: the search marks its walls from these, and not from the model's pad boxes, hole boxes,
    // outline and keepouts. The clearances are the same ones (solvers/WallShapes.hpp's point 2), and each
    // wall is grown by the search's corner margin as before. Null: the model's boxes, as before M7b.
    const model::RoutingWalls* walls = nullptr;
    // M7b-T10 (the M7b plan's rule, point 9: join anywhere): empty, or one mark per item of `copper`:
    // k_joinedToFrom for copper of the net that is joined to the first pad already, k_joinedToTo for copper
    // joined to the last pad, 0 for the rest. The path may then start on any cell of the window whose centre
    // lies on the centre line of a track marked for the first pad (on that track's layer) or holds such a
    // via's centre (on any layer), and end on such a cell of the last pad's copper; the pads' own cells stay
    // starts and ends. An item may not carry both marks: the pads would be joined already. M7b-T11: for a
    // locked track (the board's own copper, off our grid) the cells are those whose centres lie within a
    // quarter of its width of its centre line, between its ends: the path then ends inside its copper.
    // NOLINTNEXTLINE(readability-redundant-member-init): "{}" so a query needn't name it (GCC's warning)
    std::span<const std::uint8_t> joined = {};
    // M7b-T12 (the M7b plan's "T12 rule, part 1": the memory of crowded places): with a memory, entering a
    // passable item costs its price plus `memoryPriceNm` for each time copper was taken out in the cell of
    // the memory that the path enters it in, on the layer it is on (a via: the highest count of that cell
    // over all layers). Free cells, walls and the net's own copper pay nothing more. Null, or a price of 0:
    // the item's price alone, as before M7b-T12. The memory must outlive the search.
    const PlaceMemory* memory = nullptr;
    std::int64_t memoryPriceNm = 0;
};

inline constexpr std::uint8_t k_joinedToFrom = 1;
inline constexpr std::uint8_t k_joinedToTo = 2;

// A place the path passes: the path reaches `at` on the layer it is on and goes on from there on `layer` (an
// index into the facts' copper layers); another layer means a through via at `at`.
struct PathCorner
{
    model::Point at;
    std::size_t layer = 0;

    bool operator==(const PathCorner&) const = default;
};

struct FoundPath
{
    // Where it starts (in the first pad), every turn and via, and where it ends (in the last pad).
    std::vector<PathCorner> corners;
    std::int32_t vias = 0;
    // The items of `copper` it enters (passable ones only), ascending.
    std::vector<std::uint32_t> entered;
    std::int64_t costNm = 0;
    // M7-T12i: its first corner is the centre of the cell that holds the first pad's centre point (not just
    // some cell in that pad's copper), and its last corner the same for the last pad.
    bool isFromCentre = false;
    bool isToCentre = false;
    // M7b-T10: the item of `copper` the path starts on (its first corner lies on that track's centre line, or
    // in that via's cell), and the one it ends on; nothing: it starts, or ends, at the pad.
    std::optional<std::uint32_t> fromCopper;
    std::optional<std::uint32_t> toCopper;
};

class PathSearch
{
public:
    // `facts` must be checked for `board` (model::CheckRoutingFacts). Both must outlive the PathSearch.
    PathSearch(const model::Board& board, const model::RoutingFacts& facts);
    ~PathSearch();
    PathSearch(const PathSearch&) = delete;
    PathSearch& operator=(const PathSearch&) = delete;
    PathSearch(PathSearch&&) noexcept;
    PathSearch& operator=(PathSearch&&) noexcept;

    // The path for `query` among `copper` (`query.pricesNm` has one price per item), or nothing if the window
    // holds none.
    [[nodiscard]] std::optional<FoundPath> Find(const PathQuery& query, std::span<const SearchCopper> copper);

    // The same query by the fine search in the whole window alone, with no coarse search first (M7-T12h's
    // search): for tests, which check that Find finds a path wherever this does.
    [[nodiscard]] std::optional<FoundPath> FindFineOnly(const PathQuery& query,
                                                        std::span<const SearchCopper> copper);

    // How many cells the last search's window had (on each layer), and how many states it closed (the coarse
    // search's and the fine one's together).
    [[nodiscard]] std::size_t GetLastWindowCells() const noexcept;
    [[nodiscard]] std::size_t GetLastClosedStates() const noexcept;

private:
    [[nodiscard]] std::optional<FoundPath> FindBy(const PathQuery& query,
                                                  std::span<const SearchCopper> copper, bool isCoarseFirst);

    // The windows and the search's state, kept between searches so their memory is reused (PathSearch.cpp).
    // A search allocates while it builds its window, obstacles and coarse grid, between its coarse and fine
    // runs (their end cells, the corridor), and for the path it returns; each run's A* loop allocates
    // nothing.
    struct Memory;

    const model::Board* m_board; // never null
    const model::RoutingFacts* m_facts;
    std::unique_ptr<Memory> m_memory; // never null, except after a move
};

} // namespace perfboard::solvers
