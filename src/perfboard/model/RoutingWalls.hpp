// RoutingWalls (M7b-T7, the M7b plan's rule for T6 to T10, point 2): what a route must keep clear of on the
// board, as plain shapes in whole nanometres with no KiCad. They are read once from KiCad's push-and-shove
// router's own copy of the board (kicad::ReadRoutingWalls), so they hold exactly what KiCad's router checks a
// track or a via against, with its shapes: one wall for each solid and each pad's hole in that copy.
//
// - A pad's copper, on each copper layer it is flashed on, in the shape KiCad's router holds (a circle, an
//   oval as a line with a width, a box, or a polygon: a rounded box, a turned box, a trapezoid, a custom
//   pad). A rounded box stays the polygon KiCad's router holds: KiCad cuts its corners into short lines with
//   the error outside the true corner (up to the board's "max error", 5 µm by default), so a box grown by
//   its corner radius would be smaller than KiCad's shape there.
// - A pad's hole (a circle, or a slot as a line with a width), on every copper layer.
// - Text on a copper layer (as KiCad's router has it: one polygon, the first outline of the text's shape),
//   dimensions, and barcodes: no net, so a wall for every net.
// - Copper drawn on a copper layer (lines, arcs, boxes, circles, polygons): a wall for other nets only when
//   it has a net (BACKLOG B161); no net: for every net.
// - Keepouts (rule areas), as the triangles KiCad's router cuts them into, with what they forbid.
// - The board's edge (Edge.Cuts and Margin drawings), on every copper layer, with no width.
//
// Arcs (drawn copper, the edge) are kept as a chain of straight lines whose width is grown so the chain
// covers the arc: never smaller than KiCad's arc, at most about 1 µm wider (ArcChain).
//
// Not here: tracks and vias (the board's own and Loom's are the copper store's, T6), and so not a via's hole.
// Copper pours: they are filled again after a route.

#pragma once

#include "perfboard/core/Units.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/model/Geometry.hpp"

#include <cstdint>
#include <optional>
#include <vector>

namespace perfboard::model {

enum class WallShapeKind : std::uint8_t {
    k_Circle,  // a disc round `a` (== `b`), `widthNm` across
    k_Line,    // the points within `widthNm` / 2 of the line from `a` to `b` (round ends)
    k_Box,     // `box`, filled
    k_Polygon, // the inside of the closed ring `points` (by the even-odd rule) and the ring itself
    k_Chain,   // the points within `widthNm` / 2 of the open line through `points`, in order (an arc)
};

struct WallShape
{
    WallShapeKind kind = WallShapeKind::k_Box;
    Point a;
    Point b;
    core::Nm widthNm;
    Box box;
    std::vector<Point> points;

    bool operator==(const WallShape&) const = default;
};

// What a wall is on the board.
enum class WallKind : std::uint8_t {
    k_PadCopper,
    k_Hole, // a pad's hole (plated or not)
    k_Text,
    k_DrawnCopper,
    k_Barcode,
    k_Dimension,
    k_Keepout,
    k_Edge,
    k_Other, // a solid KiCad's router makes that none of the above names (none on our boards)
    // M7b-T10b: room kept free round a pad that joins a pour of its own net by a thermal relief, so the pour
    // can reach its spokes: the pad's own copper shape again, with a clearance as wide as the ring. Not one
    // of KiCad's router's shapes: Loom adds it when KiCad's check finds the pad starved. Its own net passes.
    k_ThermalRing,
    // L1-V2 (the M7c plan's T6a design, point 3): room kept free round a power or ground join's via on the
    // layer of the pour it lands in, so the fill can reach it: the via's disc, with the pour's clearance plus
    // its smallest width as its clearance. Not one of KiCad's router's shapes: Loom adds it with the join.
    // Its own net passes, as for k_ThermalRing.
    k_PourRing,
};

[[nodiscard]] const char* WallKindName(WallKind kind) noexcept;

// A pad of a net-tie footprint, as a wall of that footprint keeps it (Wall::tiedPads).
struct TiedPad
{
    NetIndex net;
    std::uint64_t layers = 0; // bits over the facts' copper layers, as Wall::layers
    WallShape shape;

    bool operator==(const TiedPad&) const = default;
};

struct Wall
{
    WallKind kind = WallKind::k_Other;
    WallShape shape;
    // The copper layers it stands on, as bits over the routing facts' copper layers (bit i: copperLayers[i]).
    // A pad's copper: every layer it may have copper on (a through-hole pad's unused inner rings count: which
    // are removed depends on the tracks, and Loom changes those); a hole with no copper (a non-plated hole's
    // pad): 0.
    std::uint64_t layers = 0;
    std::optional<NetIndex> net; // none: no net, so a wall for every net
    std::optional<PadIndex> pad; // a pad's copper or hole: that pad
    // Its own clearance, as KiCad's rules give it for this item alone (a pad's or footprint's own clearance,
    // its net class, the board's rules), over its layers, with no DRC epsilon taken off; a hole's: its hole
    // clearance and, as KiCad asks it too, its copper clearance. 0 for a keepout (KiCad asks nothing there).
    // A piece keeps the larger of this and its own rule (solvers::CentreReachNm).
    core::Nm clearanceNm;
    // For copper of a net-tie footprint that is not a pad (a net tie's or solder jumper's bridge): that
    // footprint's tied pads, each with its net, layers and copper (KiCad's polygon with the error inside, so
    // never larger than the pad). KiCad lets a piece of a tied pad's net touch the copper where the touch
    // lies on that pad (DRC_ENGINE::IsNetTieExclusion). Empty for every other wall, the tie's pads too: by
    // another pad, KiCad's touching point lies off the piece's own pad, so it never lets it.
    std::vector<TiedPad> tiedPads;
    // A keepout: what it forbids (KiCad checks only these against it). False for every other wall.
    bool noTracks = false;
    bool noVias = false;
    // The shape is an arc made into a chain (k_Chain): up to about 1 µm wider than KiCad's (ArcChain).
    bool isFromArc = false;

    bool operator==(const Wall&) const = default;
};

// The walls in KiCad's router's own order (the order it made its items, KiCad patch 0009), so the same board
// gives the same list in every run.
struct RoutingWalls
{
    std::vector<Wall> walls;
    // A solid whose shape KiCad's router keeps in a form not listed above: kept as the box round it (never
    // smaller, but more than 2 µm larger) and counted here. 0 on every corpus board.
    std::int64_t keptAsBox = 0;

    bool operator==(const RoutingWalls&) const = default;
};

// The box round a shape, as KiCad's own shapes give it (a line's grows by (width + 1) / 2, as KiCad's
// SHAPE_SEGMENT::BBox; a circle's by width / 2): never smaller than the shape.
[[nodiscard]] Box BoundsOf(const WallShape& shape) noexcept;

// The chain of straight lines that stands for the arc round `centre` from `start` through `mid` to `end`, of
// width `widthNm` (KiCad's SHAPE_ARC's points; `start` == `end`: the whole circle): points on the arc (to the
// nearest nm), so close that no line is more than k_arcSagittaNm from the arc, and the width grown on each
// side by k_arcGrowthNm. So every point within widthNm / 2 of the arc is within the chain's width / 2 of it,
// and no point of the chain's shape is more than about 1 µm further from the arc than widthNm / 2 (the
// rule's limit is 2 µm).
inline constexpr std::int64_t k_arcSagittaNm = 500;
[[nodiscard]] WallShape ArcChain(Point centre, Point start, Point mid, Point end, core::Nm widthNm);

// How much an arc's chain is grown on each side: k_arcSagittaNm plus 10 nm for the rounded points and centre.
inline constexpr std::int64_t k_arcGrowthNm = k_arcSagittaNm + 10;

// Checks the walls read for a board with `layerCount` copper layers, `padCount` pads and `netCount` nets:
// each layer bit among those, each pad and net index in range, a polygon with 3 points or more, a chain with
// 2, widths not below 0, boxes not upside down, keepout rules only on keepouts. A broken rule is a bug in the
// reader (kicad::ReadRoutingWalls): PB_ASSERT_ALWAYS stops the program.
void CheckRoutingWalls(const RoutingWalls& walls, std::size_t layerCount, std::size_t padCount,
                       std::size_t netCount);

} // namespace perfboard::model
