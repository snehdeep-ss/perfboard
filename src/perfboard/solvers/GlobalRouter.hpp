// GlobalRouter (M7-T9, T10): the global router's paths on a RouteGrid, no KiCad.
//
// - A path goes from cell to neighbouring cell on one layer, or changes layer at a cell (a through via). It
//   starts in the first pad's cell, on a layer that pad has copper on, and ends in the second pad's cell, on
//   a layer that pad has copper on. The grid's walls (blocked cells, walled edges) stop it, except that its
//   own two end cells are never blocked to it (its pads sit there); a via never lands in a cell blocked on
//   its new layer.
// - Layers: only the net's own (model::RoutingFacts::netTrackLayers: planes and the board's "disallow" rules
//   already out) that the job allows. A via only on a net that may have vias, in a cell with a site for its
//   via (M7-T12e, ViaSites.hpp).
// - M7-T12f: a step into a cell that holds a tight pad of another net (one whose centre lies in it;
// PadAccess.hpp) costs
//   PathCosts::tightPad more, except in the path's own two end cells.
// - Costs, in whole numbers so every process sums them alike: a step to a neighbour; a via; and, across an
//   edge, a price for every track it would carry over its room (a net weighs its own pitch against the usual
//   one, rounded up: a 1 mm power net is more than one track). The edges of a path's own two end cells are
//   free to it (its own pads take that room).
// - M7-T11, measured on multichannel (the T11 note), tuned once in M7-T12 (its note): each layer open to
//   tracks has a preferred direction, alternating in stack order (the first across, east-west; the next down,
//   north-south), and a step across it costs more, so a path that turns changes layer and the layers share
//   the work, as on an engineer's two-layer board. And the plan fills only a share of an edge's room before
//   crowding costs, rounded down: the drawing doesn't pack tracks as tightly as the grid counts them, vias
//   take room the grid doesn't count, and a gap with room for one track (between two pins) is where the
//   drawing most often fails, so the plan crosses it only if it must.
// - Plan (T10, PathFinder): every connection is routed in order; then, each round, the connections that use
//   an edge over its room are routed again, in order, with the price of crowding higher than the round
//   before, and every edge that stayed over its room costing more for good (its history). It stops when no
//   edge is over its room, or after the round limit, and reports what is still over.
// - Ties: the lower node first (node = layer * cells + cell), so the same input gives the same paths.
//
// The search is Dijkstra's shortest-path search: the cheapest place not yet done is done next. Memory is
// sized when the router is made: the queue holds each place at most once and never grows. Paths are given
// room between rounds (twice their length and a trip across the board); a path longer than its room still
// grows inside a round, and the plan counts it (GlobalPlan::grownPaths: 0 means a round allocated nothing,
// CODING_STANDARD's Zone A). One router per thread.

#pragma once

#include "perfboard/model/Board.hpp"
#include "perfboard/model/Routing.hpp"
#include "perfboard/solvers/NetTrees.hpp"
#include "perfboard/solvers/RouteGrid.hpp"
#include "perfboard/solvers/ViaSites.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace perfboard::solvers {

// Every copper layer: a job that names none.
inline constexpr std::uint64_t k_anyLayer = ~std::uint64_t{0};

// One place on a path: a cell on a layer (an index into the routing facts' copper layers).
struct GridStep
{
    std::uint32_t cell = 0;
    std::uint32_t layer = 0;

    bool operator==(const GridStep&) const = default;
};

struct GlobalPath
{
    // From the first pad's cell to the second's; a layer change is a via; empty: none.
    std::vector<GridStep> steps;
    std::int64_t cost = 0;

    bool operator==(const GlobalPath&) const = default;
};

// The price of crowding stops doubling here: with tracks over and paths' lengths as on real boards, a path's
// cost stays far below int64's limit.
inline constexpr std::int64_t k_maxCrowdingPrice = 1'000'000'000;

// What a path pays. A cell is 100: the other costs are in hundredths of a cell. None below 0; `full` at most
// k_maxCrowdingPrice.
struct PathCosts
{
    std::int64_t step = 100;
    // Per track over an edge's room (Plan: in its first round; it doubles each round).
    std::int64_t full = 2'000;
    // 900 since M7-T12i's tuning round (was 300, a step across's price: paths then changed layer to turn).
    std::int64_t via = 900;
    // Added for good, per track over, to an edge still over its room after a round.
    std::int64_t history = 100;
    // M7-T11: a step across the layer's preferred direction (instead of `step`); 300 since M7-T12's tuning
    // round (was 200).
    std::int64_t across = 300;
    // M7-T11: the share of an edge's room, in percent (1 to 100, rounded down), the plan fills before
    // crowding costs; 50 since M7-T12's tuning round (was 60; on 2 mm cells of four tracks the two count
    // alike).
    std::int32_t roomSharePercent = 50;
    // M7-T12f: a step into a cell that holds a tight pad of another net (PadAccess.hpp), except the path's
    // own two end cells: 300 (a via's price when M7-T12f wrote it; not moved with the via in M7-T12i), so
    // passing paths go round fine-pitch fields when they can.
    std::int64_t tightPad = 300;
};

struct PlanOptions
{
    std::int32_t maxRounds = 30;
    std::uint64_t jobLayers = k_anyLayer; // a mask of KiCad's layer numbers
    // Told when each round starts (true) and ends (false), with its number from 1: for tests (counting
    // allocations inside a round). May be empty.
    std::function<void(std::int32_t round, bool isStarting)> onRound;
};

struct GlobalPlan
{
    std::vector<GlobalPath> paths; // by connection; a path with no steps: none found (walls or layers)
    std::int32_t rounds = 0;
    std::int32_t unrouted = 0; // connections with no path
    std::int64_t overflow = 0; // tracks over room, added up over every edge after the last round (0: settled)
    // Paths that outgrew the room given them inside a round, each one allocation (0: no round allocated).
    std::int64_t grownPaths = 0;
    // The congestion map: tracks on each edge (by layer * cells + cell, east and south edges, as the grid's
    // room), each net weighed by its pitch.
    std::vector<std::int32_t> usedEast;
    std::vector<std::int32_t> usedSouth;
    // By connection (M7-T11): the history on the edges its path crosses after the last round, added up (0: no
    // crowding stayed there). The drawing's order reads it (DrawOrder).
    std::vector<std::int64_t> history;

    bool operator==(const GlobalPlan&) const = default;
};

class GlobalRouter
{
public:
    // `grid` built from `board` and `facts`; all three must outlive the router.
    GlobalRouter(const model::Board& board, const model::RoutingFacts& facts, const RouteGrid& grid,
                 const PathCosts& costs = {});

    // The cheapest path for `connection` alone on the board (no other path counted) on the layers in
    // `jobLayers` (a mask of KiCad's layer numbers). Nothing if there is none.
    [[nodiscard]] std::optional<GlobalPath> RouteOne(const Connection& connection,
                                                     std::uint64_t jobLayers = k_anyLayer);

    // Every connection's path, crowding settled in rounds (T10).
    [[nodiscard]] GlobalPlan Plan(std::span<const Connection> connections, const PlanOptions& options = {});

    // M7-T11: whether the layers leave `connection` a way at all, walls aside: a layer of the net's own that
    // the job allows at each pad, and one both pads share if the net may have no via. False: no path on any
    // grid, so the drawing doesn't try it.
    [[nodiscard]] bool IsLayerRoutable(const Connection& connection,
                                       std::uint64_t jobLayers = k_anyLayer) const;

    // M7-T12f: by pad, 1 if tight (PadAccess.hpp): found once, when the router is made.
    [[nodiscard]] const std::vector<std::uint8_t>& GetTightPadsConst() const noexcept { return m_isTightPad; }

private:
    // One search's ends and what its net may use (layer masks over layer indices).
    struct Search
    {
        std::uint32_t startCell = 0;
        std::uint32_t endCell = 0;
        std::uint64_t starts = 0;
        std::uint64_t layers = 0;
        std::uint64_t ends = 0;
        std::int32_t demand = 1; // tracks the net counts as
        model::NetIndex net;     // the path's net (M7-T12f: another net's tight pads cost it)
        bool canVia = false;
        std::uint32_t viaSize = ViaSites::k_noVia; // the grid's via sites for the net's via (M7-T12e)
        bool isCounting = false;                   // other paths' tracks and the edges' history count (Plan)
    };

    // Masks over layer indices (bit i: the routing facts' copper layer i).
    [[nodiscard]] std::uint64_t IndexMask(std::uint64_t kicadLayers) const noexcept;
    [[nodiscard]] Search SearchFor(const Connection& connection, std::uint64_t jobLayers) const;
    // The search itself: the cheapest path into `path` (cleared first); false if there is none.
    bool Find(const Search& search, GlobalPath& path);
    void Relax(std::uint32_t node, std::uint32_t next, std::int64_t cost) noexcept;
    [[nodiscard]] std::uint32_t PopCheapest() noexcept;
    void SiftUp(std::size_t at) noexcept;
    void SiftDown(std::size_t at) noexcept;
    [[nodiscard]] bool IsBefore(std::uint32_t a, std::uint32_t b) const noexcept;
    void Expand(const Search& search, std::uint32_t from, std::int64_t cost) noexcept;
    // M7-T12f: what a step into `cell` costs the path for the tight pads of other nets there
    // (PathCosts::tightPad, none in the path's own two end cells).
    [[nodiscard]] std::int64_t TightCost(const Search& search, std::uint32_t cell) const noexcept;
    // Fills m_isTightPad and the per-cell lists of tight pads' nets.
    void FindTightCells();
    // Whether a move between cells `a` and `b` touches the path's own end cells (then its edge is free).
    [[nodiscard]] static bool IsFree(const Search& search, std::uint32_t a, std::uint32_t b) noexcept;
    // An edge a move crosses: which kind (east or south) and which (layer * cells + owning cell), its room,
    // and whether it touches the path's own end cells (then it is free).
    struct Crossing
    {
        bool isEast;
        std::size_t edge;
        std::int32_t room;
        bool isFree;
    };
    [[nodiscard]] std::int64_t EdgeCost(const Search& search, const Crossing& crossing) const noexcept;
    // The path into `path`; one longer than its room counts in m_grownPaths.
    void Walk(std::uint32_t end, GlobalPath& path);
    // The room the plan fills on an edge whose grid room is `room` (PathCosts::roomSharePercent).
    [[nodiscard]] std::int32_t Usable(std::int32_t room) const noexcept;
    // Plan's bookkeeping: a path's tracks on its edges (`sign` +1 to add, -1 to take off), whether one of its
    // edges is over its room, the total over, and the history.
    void AddUse(const GlobalPath& path, const Search& search, std::int32_t sign) noexcept;
    [[nodiscard]] bool IsOverAnywhere(const GlobalPath& path, const Search& search) const noexcept;
    [[nodiscard]] std::int64_t Overflow() const noexcept;
    void AddHistory() noexcept;
    // The edge a step from `a` to `b` crosses and counts on, or nothing (a via, or a free edge).
    [[nodiscard]] std::optional<Crossing> CountedEdge(const Search& search, GridStep a,
                                                      GridStep b) const noexcept;
    // Tracks over room on one edge (0 if none).
    [[nodiscard]] std::int32_t OverOn(std::size_t index, bool isEast) const noexcept;
    // One round of Plan after the first: each path over its room somewhere is taken off and found again.
    void RouteAgain(GlobalPlan& plan, const std::vector<Search>& searches);
    // The history on a path's counted edges, added up.
    [[nodiscard]] std::int64_t HistoryOn(const GlobalPath& path, const Search& search) const noexcept;
    // A plan's results after its paths changed: unrouted, overflow, the map and each path's history.
    void Finish(GlobalPlan& plan, std::span<const Connection> connections, std::uint64_t jobLayers) const;

    const model::Board* m_board;
    const model::RoutingFacts* m_facts;
    const RouteGrid* m_grid;
    PathCosts m_costs;
    std::int64_t m_present = 0;             // the price per track over in this round
    std::int64_t m_grownPaths = 0;          // in this plan (GlobalPlan::grownPaths)
    std::vector<std::int32_t> m_demand;     // by net
    std::vector<std::uint8_t> m_isEastWest; // by layer: its preferred direction (1: east-west)
    std::vector<std::uint8_t> m_isTightPad; // by pad (M7-T12f, FindTightPads)
    // By cell, the nets of the tight pads whose centre lies in it: m_tightNets[m_tightFirst[cell]] to
    // [m_tightFirst[cell + 1]].
    std::vector<std::uint32_t> m_tightFirst;
    std::vector<std::uint32_t> m_tightNets;
    std::vector<std::int32_t> m_usedEast; // by edge (layer * cells + cell)
    std::vector<std::int32_t> m_usedSouth;
    std::vector<std::int64_t> m_historyEast;
    std::vector<std::int64_t> m_historySouth;
    std::vector<std::int64_t> m_best;  // by node: the cheapest cost found
    std::vector<std::uint32_t> m_from; // by node: where that came from
    std::vector<std::uint32_t> m_seen; // by node: the search that last set m_best (no clearing between paths)
    std::vector<std::int32_t> m_heapPlace; // by node: its place in m_heap, or k_absent / k_done
    std::uint32_t m_search = 0;            // when it wraps round, m_seen is cleared
    std::vector<std::uint32_t> m_heap;     // nodes, the cheapest first (a binary heap); each at most once
};

} // namespace perfboard::solvers
