// WireRouter: joins the pieces of one net by wires on the page's grid, one join at a time, around everything
// already there (M8b2-T5; the lead's rules: T2.8 in docs/plan/milestones/M8b2-readable-drawing.md). It knows
// nothing of blocks or roles: it gets the grid (RoutingGrid.hpp), the net's pieces with their terminals in a
// fixed order, and gives wires, junctions, and for each join whether it was drawn or which limit stopped it,
// so the caller can turn a failed join into a label (T2.8 rule 16, T2.9b W5).
//
// The search (rules 10 to 13): A* over states (a grid point and the way it was entered), 4 ways, no turning
// back. A step costs k_stepPrice, a quarter turn k_bendPrice more, a step onto another net's wire (straight
// through it) k_crossingPrice more. The estimate is the x plus y distance to the box round the goal points,
// so never more than the true price. A goal counts when its state is taken off the queue. Ties: the lower
// price plus estimate, then the lower estimate, then the lower state number (point index x 4 + way; the index
// is row x the grid's columns + column; the ways counted as Direction: right 0, up 1, left 2, down 3). A
// search stops after k_visitLimit states taken off the queue: a count, never a clock. No unordered container,
// no pointer order, no clock: the same input gives the same wires in every process and on every machine.
//
// What a wire may never do to another net (rules 1 to 6) is the grid's: leave the area; enter a wall; touch a
// connection point of another net; run along another net's wire; cross one other than straight through at an
// inner point (and no stop, bend or branch there; a point where two other nets' wires cross is closed); enter
// another net's room or label box.
//
// On its own net every point is a goal or closed (rules 7 to 9). Goals, of the pieces before the one
// searching: an unused terminal, reached from the front or a side, never from behind; an inner point of a
// wire that is not a stub and not in a room, reached at right angles (a tee), never where another net's wire
// crosses it; a bend or a free end of such a wire with fewer than 3 exits, the way in not one of them.
// Closed: every pin end; every point of a stub or of a wire in a room but an unused terminal; a point with 3
// exits; every point of the piece searching and of the pieces after it, and the lane points of every room of
// a later piece's pins (the lead's decision of 2026-11-22: a lane stays free for its own pin's wire). The
// other empty points of the net's own rooms are open to it. So a join adds one wire end at a terminal (2
// exits) or one tee (3 exits, with its junction), nothing else.
//
// Zone B code (it allocates while it sets a net up), but the search's inner loop allocates nothing: the queue
// is sized when the router is made, and the tables the first time it meets a grid of a page that size
// (solvers::PathSearch's pattern, not its code). The grid is the sheet's own page (A3, A2 or A1: B868).
#pragma once

#include "perfboard/schematic/Design.hpp"
#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/RoutingGrid.hpp"
#include "perfboard/schematic/SchematicGeometry.hpp"
#include "perfboard/schematic/WireTree.hpp"

#include <compare>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::schematic {

// Where a wire may start from, and arrive at: a grid point and the one way a wire leaves it (W2: the end of a
// pin's room or stub, the free end of a lane, a tee on a lane past its room).
struct Terminal
{
    PointNm atNm;
    Direction leave = Direction::k_Right;

    auto operator<=>(const Terminal&) const = default;
};

struct PiecePin
{
    PinRef pin;
    PointNm endNm;
    // The symbol item the pin belongs to, for KiCad's count of exits (one per symbol at a point, and each
    // unit of a part is a symbol of its own: WireTree.hpp). Empty: the pin's refdes, right for a part of one
    // unit. NOLINTNEXTLINE(readability-redundant-member-init): "{}" for GCC, as in SchematicDrawing.hpp
    std::string symbol{};

    auto operator<=>(const PiecePin&) const = default;
};

// One piece of a net on the sheet: pins joined to each other by wires and junctions alone (a lone pin is a
// piece). Its wires reach each of its terminals (an anchor pin's lane wire to the end of its room included:
// W2; what a join does not use, W5's labels and PruneWires take back).
struct NetPiece
{
    std::vector<PiecePin> pins; // at least one
    // Its stubs and the wires that lie in its rooms: closed to its own net but at their unused terminals
    // (rule 8).
    std::vector<WireNm> stubs;
    // Its other wires: a later join may end on them (a tee, a bend or a free end: rule 7).
    std::vector<WireNm> wires;
    std::vector<Terminal> terminals;
    // The lane points of its pins' rooms (T2.9 A5): closed to the pieces of its net routed before it.
    std::vector<PointNm> roomPoints;
    // The caller's own number for the piece (T6a-2's wiring: its place in the caller's list). The router
    // never reads it, and OrderPieces carries it with the piece, so the caller finds its pieces again.
    std::int32_t id = 0;
};

struct NetToRoute
{
    std::string name; // never empty: the empty name is "no net"
    // W3: for a net whose pins are all in one block, the place of that block in A11's order; for a net
    // between blocks, a number after every block's. RouteSheet routes the nets by it, then by the
    // half-perimeter of the box round their pin ends, then by name.
    std::int32_t group = 0;
    // W5's label pin: OrderPieces puts its piece first. Empty refdes: the net's first pin by PinRef.
    PinRef labelPin;
    std::vector<NetPiece> pieces; // the caller's fixed order (rule 14), or OrderPieces'
};

// The limits and prices of the search (LayoutRules.hpp's constants; a test may give smaller ones).
struct RouterLimits
{
    std::int32_t stepPrice = k_stepPrice;
    std::int32_t bendPrice = k_bendPrice;
    std::int32_t crossingPrice = k_crossingPrice;
    std::int32_t visitLimit = k_visitLimit;
    std::int32_t maxWireSteps = k_maxWireSteps;
    std::int32_t detourTimes = k_detourTimes;
    std::int32_t detourPlusSteps = k_detourPlusSteps;
    std::int32_t maxCrossingsPerJoin = k_maxCrossingsPerJoin;
};

// Why a join was not drawn (rule 13). Checked in this order when several hold: no path, the visit limit, too
// long, too many crossings.
enum class RouteFailure : std::uint8_t {
    k_NoPath,           // the search ran out of states: no way exists
    k_VisitLimit,       // limits.visitLimit states were taken off the queue and none was a goal
    k_TooLong,          // the path has more steps than maxWireSteps, or than detourTimes x the straight
                        // distance + detourPlusSteps (x plus y from the start terminal to the goal reached)
    k_TooManyCrossings, // it crosses more than maxCrossingsPerJoin other nets' wires
};

// "no_path", "visit_limit", "too_long", "too_many_crossings".
[[nodiscard]] std::string_view ToString(RouteFailure failure) noexcept;

// One piece's search for the pieces before it.
struct JoinAttempt
{
    std::int32_t piece = 0;              // the piece that searched (its index in NetToRoute::pieces)
    std::optional<RouteFailure> failure; // none: the join is drawn
    std::int32_t joinedTo = -1;          // drawn: the piece whose item the wire reached
    std::int32_t visits = 0;             // states taken off the queue
    // Of the path the search found (all 0 when it found none). A failed join's path is not drawn.
    std::int32_t steps = 0;
    std::int32_t bends = 0;
    std::int32_t crossings = 0;
    std::int32_t price = 0;
    std::int32_t straightSteps = 0; // x plus y from the start terminal to the goal reached
    std::vector<WireNm> wires; // drawn only: from the start terminal to the goal, one wire a straight run

    auto operator<=>(const JoinAttempt&) const = default;
};

struct RoutedNet
{
    std::string name;
    // The pieces after the routing: each the indexes of the given pieces it holds, ascending; in the order of
    // their first index. A failed join leaves its piece apart (rule 14).
    std::vector<std::vector<std::int32_t>> pieces;
    // Every wire of the net, given and drawn, in KiCad's form, with its junctions (rule 15). After a caller
    // prunes them (PruneWires: the ends no label keeps), it must run CanonicalWires again on what is left and
    // keep only that list of junctions: a point can lose exits when a wire end goes.
    NetWires wiring;
    std::int32_t joins = 0;
    std::int32_t failedJoins = 0;
    std::vector<JoinAttempt> attempts; // one for each piece after the first, in order

    auto operator<=>(const RoutedNet&) const = default;
};

// How many nets WireRouter::RouteNet was given in this process so far (M8b2-T7: a test checks that an undo,
// which takes its layout from the journal, routes nothing: T2.11 T7 rule 8). Read by tests only; nothing the
// router draws depends on it.
[[nodiscard]] std::uint64_t CountRoutedNets() noexcept;

class WireRouter
{
public:
    explicit WireRouter(const RouterLimits& limits = {});

    // Joins the net's pieces in their given order (rule 14): the first piece is the tree; each next one
    // searches from its terminals to the pieces before it. A stub or wire of a piece that is not along x or y
    // on the grid with a length throws (RequireGridWire, k_Internal), in Release too; every piece is checked
    // before the grid is touched, so after a throw the grid is as it was. Every wire it draws goes into
    // `grid`, so the nets after it see it. The grid must hold the net's own pieces already (their pin ends,
    // wires and rooms).
    [[nodiscard]] RoutedNet RouteNet(RoutingGrid& grid, const NetToRoute& net);

private:
    struct QueueEntry
    {
        std::int32_t estimateTotal = 0; // price so far + estimate
        std::int32_t estimate = 0;
        std::int32_t state = 0;
    };
    struct Found
    {
        std::int32_t goalState = -1; // -1: none
        std::int32_t visits = 0;
        std::optional<RouteFailure> failure;
    };
    struct Box
    {
        std::int32_t minColumn = 0;
        std::int32_t maxColumn = -1;
        std::int32_t minRow = 0;
        std::int32_t maxRow = -1;
    };
    struct NetState;
    // One state put on the queue: its number, its price so far and the state it was reached from (-1: a
    // start).
    struct StateStep
    {
        std::int32_t state = 0;
        std::int32_t price = 0;
        std::int32_t parent = -1;
    };

    // The search's tables sized for `grid`'s points (each router serves one page's grid, A3, A2 or A1).
    void SizeTablesFor(const RoutingGrid& grid);
    // The net's own points for one search (rules 7 to 9): built from the net's pieces and drawn wires.
    void BuildOwnMap(const NetState& state, std::int32_t searching);
    void MarkPiece(const NetState& state, std::size_t piece, bool isGoalSide);
    void MarkOwnPoint(std::int32_t index);
    void MarkWireWays(const WireNm& wire, std::int32_t piece);
    void MarkWireClosed(const WireNm& wire, std::uint8_t flag);
    [[nodiscard]] std::uint8_t GoalWaysAt(std::int32_t index) const;
    void AddToGoalBox(std::int32_t index) noexcept;
    // The search.
    [[nodiscard]] Found Search(const std::vector<Terminal>& sources);
    void Expand(std::int32_t state);
    [[nodiscard]] bool CanEnter(std::int32_t index, Direction way, bool& isCrossing) const;
    [[nodiscard]] bool HasOtherWire(std::int32_t index) const noexcept;
    void Push(const StateStep& step);
    [[nodiscard]] std::int32_t EstimateAt(std::int32_t index) const noexcept;
    [[nodiscard]] JoinAttempt Judge(const Found& found) const;

    // One search state's record (a point and the way it was entered), kept together for the cache.
    struct StateRecord
    {
        std::uint32_t stamp = 0;     // the search that last set its price
        std::uint32_t doneStamp = 0; // the search that took it off the queue
        std::int32_t price = 0;
        std::int32_t parent = -1;
    };
    // One point's record in the map of the net's own points (rules 7 to 9).
    struct OwnRecord
    {
        std::uint32_t stamp = 0;     // the map it belongs to; any other: not an own point
        std::int32_t goalPiece = -1; // the piece whose item a wire ending here would reach
        std::uint8_t flags = 0;
        std::uint8_t ways = 0;         // the ways the goal side's wire steps leave the point
        std::uint8_t terminalWays = 0; // arriving ways an unused terminal there takes
        std::uint8_t goalWays = 0;     // arriving ways that make the point a goal; 0: closed
    };

    RouterLimits m_limits;
    // The grid and the net being routed (set by RouteNet for its searches).
    const RoutingGrid* m_grid = nullptr;
    std::int32_t m_netId = k_gridNoNet;
    // Each search and each own map has its number, stamped on every record it touches, so nothing is cleared
    // between searches.
    std::uint32_t m_search = 0;
    std::uint32_t m_ownMap = 0;
    std::vector<StateRecord> m_states;
    std::vector<QueueEntry> m_queue;
    std::vector<OwnRecord> m_own;
    std::vector<std::int32_t> m_ownPoints; // the points marked in this map, in the order first marked
    Box m_goalBox;
};

// W3's order of a net's pieces: the piece that holds the label pin first, then the others by the x plus y
// distance from the label pin's end to their nearest pin end, then by their first pin in PinRef's order. Each
// piece's own lists are put in order too (pins by PinRef; wires by WireYxLess, normalized; terminals by point
// (YxLess), then way). A piece's roomPoints may come in any order: they are only marked, never walked in
// turn. The label pin must be a pin of the net (PB_PRECONDITION).
void OrderPieces(NetToRoute& net);

// Routes a sheet's nets with one router. First it puts `nets` in W3's order, in place: each net's pieces by
// OrderPieces, the nets by group, then the half-perimeter of their pin ends' box, then name (two nets of one
// name, or a piece's wire that is no grid wire: it throws core::EngineException, k_Internal, before the grid
// is touched). Then it routes them in that order; the answer is in that order too, and its piece indexes are
// those of `nets` as ordered. The order the nets, their pieces and their lists were given in changes nothing.
[[nodiscard]] std::vector<RoutedNet> RouteSheet(RoutingGrid& grid, std::vector<NetToRoute>& nets,
                                                const RouterLimits& limits = {});

} // namespace perfboard::schematic
