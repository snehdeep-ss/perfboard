// WallShapes (M7b-T7, the M7b plan's rule for T6 to T10, points 2 and 3): what the search and its exact
// check need from the walls (model/RoutingWalls.hpp), with no KiCad.
//
// 1. The exact check (point 3, "shape against shape"): whether a track piece (a line from a to b with a
//    width, on one copper layer) or a through via (a circle with a hole) comes closer to a wall than the
//    clearance the search keeps, and by how many nm. Exact: whole numbers, no rounding in the yes or no
//    (WallDistance.hpp: squared distances as fractions, 256-bit products). The "short by" is rounded up to a
//    whole nm: never below the true value, less than 1 nm above it. A gap exactly equal to the clearance is
//    clear (as KiCad's own check, which also allows its 0.5 µm "DRC epsilon" and 1 nm more: so this check
//    refuses all KiCad's router refuses on the same shapes and clearances, and up to 501 nm more).
// 2. The clearances, in one place (CentreReachNm; the exact check and the search's marking both use it): the
//    search's own (PathSearch's ClearanceWithNm, with no margin), and never less than the wall's own
//    clearance from KiCad's rules (model::Wall::clearanceNm: a pad's or footprint's own clearance and the
//    like; the larger stays).
//    - pad copper, drawn copper, text, barcodes, dimensions, other: the larger of the two nets' clearances
//      (a wall with no net: the piece's own) and the board's minimum. A track skips its own net's copper; a
//      via skips its own net's drawn copper but never a pad (no via in a pad, its own net's too: stricter
//      than KiCad's router, which lets a via stand in its own net's pad).
//    - a pad's hole: a piece of another net keeps the larger of the board's hole clearance and the copper
//      clearance from it (KiCad asks both); every via (its own net's too) keeps its hole the board's
//      hole-to-hole distance from it: two holes never overlap, even where that minimum is 0 (KiCad's
//      hole-to-hole check is net-blind). Asked from slots (oval holes) too, where KiCad asks it only from
//      round ones: the safe side.
//    - a keepout: nothing but the shape itself (0), and only if it forbids that kind of piece.
//    - the edge: the board's copper-to-edge clearance.
//    - a net tie's copper and pads (model::Wall::tiedPads), for a net it ties: nothing in CentreReachNm (the
//      search may cross it: coarser than KiCad); the exact check frees only a piece that lies on that net's
//      tied pad, as KiCad does, and holds the rest to the wall like any other.
//    A via spans every copper layer and checks a wall on any of its layers, with the largest clearance of
//    those layers.
// 3. The marking (point 2): each wall as the shapes the search marks cells with today: a box grown by a
//    radius, a line grown by a radius, and a polygon's inside with its sides grown. "Inside" by the even-odd
//    rule, as MarkInside and KiCad do: a point is inside if a ray from it crosses the ring's sides an odd
//    number of times. MarksOf gives them for a probe reaching `reachNm` (the piece's half width
//    plus the clearance): a cell whose centre one of them covers (IsCovered) is closed. They cover every
//    point nearer the wall than the reach (so no free cell's centre is too close), and nothing further than
//    the reach plus half a nm (a line's odd width) or, for an arc, ArcChain's growth
//    (model/RoutingWalls.hpp): within the rule's 2 µm. The search's own corner margin (PathSearch.hpp's
//    header) is added by the search, on top.
// 4. Hole to hole between two vias (the copper store's, BACKLOG B379): ViaHoleShort.

#pragma once

#include "perfboard/core/Units.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/model/Geometry.hpp"
#include "perfboard/model/Routing.hpp"
#include "perfboard/model/RoutingWalls.hpp"
#include "perfboard/solvers/PathSearch.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace perfboard::solvers {

// How much closer than `clearanceNm` the line a-b (a point when a == b) grown by `widthNm` / 2 comes to
// `shape`, rounded up to a whole nm; nothing if it doesn't (the gap is at least the clearance).
[[nodiscard]] std::optional<std::int64_t> ShortOf(const model::WallShape& shape, model::Point a,
                                                  model::Point b, std::int64_t widthNm,
                                                  std::int64_t clearanceNm) noexcept;

// The gap between the line a-b (a point when a == b) and `shape`, rounded down to a whole nm; 0 where they
// touch or overlap.
[[nodiscard]] std::int64_t GapNm(const model::WallShape& shape, model::Point a, model::Point b) noexcept;

enum class PieceKind : std::uint8_t {
    k_Track, // a straight track from `a` to `b` on `layer`
    k_Via,   // a through via at `a` (every copper layer)
};

// A piece of a path to check (the rule's point 3): its net, and its sizes from the routing facts.
struct WallPiece
{
    PieceKind kind = PieceKind::k_Track;
    model::Point a;
    model::Point b;        // a via: `a` again
    core::Nm widthNm;      // a track's width, a via's diameter
    core::Nm drillNm;      // a via's hole; 0 for a track
    std::size_t layer = 0; // a track's: an index into the facts' copper layers
    model::NetIndex net;
};

// What a piece ran into.
struct WallHit
{
    std::size_t wall = 0;         // its index in the walls
    std::int64_t clearanceNm = 0; // the clearance it had to keep
    std::int64_t shortNm = 0;     // how much closer it came, rounded up (above 0)
    bool isHoleToHole = false;    // the via's hole against the wall's hole
};

// THE rule (the header's point 2), for the exact check and the search's marking alike: how far the centre
// line of `piece` must stay from `wall`'s shape, in whole nm, or nothing if the wall is no wall for it (not
// on its layer, its own net's copper or pad's hole, a net tie's item for a net it ties (see point 2), a
// keepout that allows it, a pad with copper on no layer). `piece`'s kind, net (must be set), layer (a
// track's), widthNm and drillNm count; its ends don't. A track: its half width (rounded up) plus the
// clearance. A via: the larger of its radius plus the copper or hole clearance, and its hole's radius plus
// hole-to-hole (a hole wall). The exact check is ShortOf(shape, a, b, 0, reach); the search marks
// MarksOf(shape, reach + its corner margin).
[[nodiscard]] std::optional<std::int64_t> CentreReachNm(const model::Wall& wall, const SearchCopper& piece,
                                                        const model::RoutingFacts& facts) noexcept;

// Whether `piece` comes closer to `walls.walls[wall]` than CentreReachNm allows, and by how much: the
// clearance part of the reach (hole to hole if that set it) and the shortfall. A box test first: a piece far
// from the wall's box costs no exact arithmetic.
[[nodiscard]] std::optional<WallHit> CheckCopper(const model::RoutingWalls& walls, std::size_t wall,
                                                 const SearchCopper& piece,
                                                 const model::RoutingFacts& facts) noexcept;

// CheckCopper for a WallPiece.
[[nodiscard]] std::optional<WallHit> CheckPiece(const model::RoutingWalls& walls, std::size_t wall,
                                                const WallPiece& piece,
                                                const model::RoutingFacts& facts) noexcept;

// Every wall `piece` comes too close to, in the walls' order.
[[nodiscard]] std::vector<WallHit> CheckPieceAgainstAll(const model::RoutingWalls& walls,
                                                        const WallPiece& piece,
                                                        const model::RoutingFacts& facts);

// The one call for the passes (T8's PassWalls::IsClear): `piece` as the search and the copper store keep it
// (a track: `a` to `b` on `layer`, `widthNm` wide; a through via at `a`, `widthNm` across, `drillNm` its
// hole; its net must be set) against every wall, by the rule's clearances (the header's point 2). Empty: it
// keeps every clearance. Otherwise each wall it comes too close to, with the clearance and by how many nm.
[[nodiscard]] std::vector<WallHit> WallHitsOf(const SearchCopper& piece, const model::RoutingWalls& walls,
                                              const model::RoutingFacts& facts);

// How much closer than the board's hole-to-hole distance two via holes come (at `a` and `b`, with their
// drills), rounded up; nothing if they keep it. With a minimum of 0 only an overlap counts.
[[nodiscard]] std::optional<std::int64_t> ViaHoleShort(model::Point a, core::Nm drillA, model::Point b,
                                                       core::Nm drillB, core::Nm holeToHole) noexcept;

// The shapes the search marks cells with (the header's point 3).
enum class MarkKind : std::uint8_t {
    k_GrownBox,  // `box` grown by `radiusNm` (rounded corners)
    k_GrownLine, // the line `a`-`b` grown by `radiusNm` (a circle when they meet)
    k_Inside,    // the inside of the closed ring `ring` (the even-odd rule, the header's point 3)
};

struct MarkShape
{
    MarkKind kind = MarkKind::k_GrownBox;
    model::Box box;
    model::Point a;
    model::Point b;
    std::int64_t radiusNm = 0;
    const std::vector<model::Point>* ring = nullptr; // k_Inside: the wall's own points (never null then)
};

// Puts into `marks` the shapes that close every cell whose centre is within `reachNm` of `shape` (the
// header's point 3). A polygon's inside refers to `shape`'s points: the shape must outlive the marks.
void MarksOf(const model::WallShape& shape, std::int64_t reachNm, std::vector<MarkShape>& marks);

// Whether `mark` covers the point p (on its edge counts): exact. The search closes a cell whose centre is.
[[nodiscard]] bool IsCovered(const MarkShape& mark, model::Point p) noexcept;

} // namespace perfboard::solvers
