// Copper: the board's copper beyond its pads (M5-T15, B46): track segments, arcs, vias, the copper zones
// with their fills, and the stackup. No KiCad: kicad::ReadCopper builds it through CopperBuilder
// (CopperBuilder.hpp), which checks every rule.
//
// Cold data, kept beside the Board, not in it (as model::RoutingFacts): the placement search never reads
// it, so the Board, its build, its refresh after a placement edit and its digest stay exactly as they were.
// The Session reads it from the board when someone asks for it (Session::GetCopperConst).
//
// Every item holds KiCad's own numbers: nanometres, KiCad's layer numbers (F.Cu 0, B.Cu 2, In<n>.Cu
// 2n + 2), a net as the Board's NetIndex (nothing: KiCad's net 0, no net). The order is fixed by the items
// themselves, never by KiCad's list order (which a route or an undo changes), so the same copper gives the
// same arrays and the same CopperDigest in every process:
// - segments by (net, layer, start, end, width), arcs by (net, layer, start, mid, end, width), vias by (net,
//   place, top layer, bottom layer, diameter, drill); a net before another by its index, no net first;
// - zones by KiCad ID; each zone's fills by layer number; a fill's polygons, a polygon's rings (its outline,
//   then its holes) and a ring's points in KiCad's own order (KiCad's ratsnest takes a fill polygon's first
//   point as its anchor, so the order is kept).
//
// Fills are held as KiCad stores them: "fractured" (zone_filler.cpp: each hole is cut open to the outline by
// a slit of no width), so a real fill polygon has one ring and no hole, and a gap in a plane (a via's
// clearance, a slot, a split) shows as a slit pair in the outline, not as a hole ring. A reader that wants
// holes (M5-T16's plane under a track) must handle fractured polygons, or unfracture a copy. The holes field
// exists for other sources (a hand-made board, the unit tests).
//
// What is only copied from KiCad, and what is checked a second way (kicad::CheckCopper): the points, widths,
// layers and nets of segments, arcs and vias, an arc's centre and a via's sizes and kind are copied, and
// checked only by being found again in the copper, per item, and by per-net, per-layer sums read from KiCad
// by another path (width times length; via count, diameters and drills). Lengths, an arc's polyline, every
// fill point, each fill polygon's box and area, the via layers and the stackup heights are each compared with
// KiCad's own answer.//
// Not held (BACKLOG B647): copper drawn as shapes (a board's copper graphics with a net, a footprint's copper
// shapes, microwave's), pads (they are in the Board), a via's size per layer (one diameter, the largest).

#pragma once

#include "perfboard/core/Units.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/model/Geometry.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <tuple>
#include <vector>

namespace perfboard::model {

// A point in 32-bit nanometres, KiCad's own range: half a Point's size, for the fills' many points (the
// builder checks the range).
struct CompactPoint
{
    std::int32_t xNm = 0;
    std::int32_t yNm = 0;

    [[nodiscard]] Point ToPoint() const noexcept { return {core::Nm(xNm), core::Nm(yNm)}; }
    bool operator==(const CompactPoint&) const = default;
};

// One copper layer of the stackup.
struct StackLayer
{
    std::int32_t number = 0; // KiCad's layer number
    std::string name;        // KiCad's own name ("F.Cu", "In1.Cu", ...)
    core::Nm copperThickness;
    // The insulation between this layer and the next copper layer down: the stackup items between them that
    // are on no layer (dielectrics: core and prepreg), all their sublayers. 0 for the last layer.
    core::Nm dielectricBelow;

    bool operator==(const StackLayer&) const = default;
};

struct Stackup
{
    std::vector<StackLayer> layers; // in stack order: F.Cu, the inner layers, B.Cu
    // Not the board maker's: KiCad's defaults for the board's number of copper layers
    // (BOARD_STACKUP::BuildDefaultStackupList), and why (`whyAssumed`): the board has no stackup of its own
    // (KiCad's "m_HasStackup" off), or its stackup doesn't list the board's copper layers (a file's stackup
    // section with no layer in it, or other layers than the board's).
    bool isAssumed = false;
    std::string whyAssumed; // empty when the stackup is the board's own

    bool operator==(const Stackup&) const = default;
};

struct CopperSegment
{
    Point start;
    Point end;
    core::Nm width;
    std::int32_t layer = 0;
    std::optional<NetIndex> net;

    bool operator==(const CopperSegment&) const = default;
};

// An arc track, kept as KiCad keeps it (three points), with KiCad's own centre (PCB_ARC::GetCenter: its
// three points' circle, rounded to the nm). Its polyline (Copper::GetArcPolyline) is KiCad's approximation
// of it within the board's max error, for geometry.
struct CopperArc
{
    Point start;
    Point mid;
    Point end;
    Point centre;
    core::Nm width;
    std::int32_t layer = 0;
    std::optional<NetIndex> net;

    bool operator==(const CopperArc&) const = default;
};

enum class ViaKind : std::uint8_t { k_Through, k_Blind, k_Buried, k_Micro };

struct CopperVia
{
    Point at;
    core::Nm diameter; // its copper ring's: the largest on any of its layers
    core::Nm drill;
    std::int32_t topLayer = 0;    // KiCad's TopLayer and BottomLayer: its copper is on these and every layer
    std::int32_t bottomLayer = 0; // between them in the stack (ViaLayers)
    ViaKind kind = ViaKind::k_Through;
    std::optional<NetIndex> net;

    bool operator==(const CopperVia&) const = default;
};

// A copper zone (not a rule area): a board's pour, a teardrop, or a zone inside a footprint.
struct CopperZone
{
    std::string id;   // KiCad's item ID; "<ID>#2", "#3", ... for a later zone with an earlier one's ID
    std::string name; // the designer's name for it; may be empty
    std::optional<NetIndex> net;
    std::int32_t priority = 0; // KiCad's fill priority (a higher one is filled first)
    bool isTeardrop = false;
    bool isInPart = false; // a footprint's own zone

    bool operator==(const CopperZone&) const = default;
};

// One zone's fill on one copper layer: a block of polygons (Copper::GetFillPolygons), at least one (a layer
// with no fill copper has no CopperFill).
struct CopperFill
{
    std::uint32_t zone = 0; // into Copper::GetZones
    std::int32_t layer = 0;
    std::uint32_t firstPolygon = 0;
    std::uint32_t polygonCount = 0;

    bool operator==(const CopperFill&) const = default;
};

// One filled polygon: a block of rings (Copper::GetRing), its outline first, then its holes; and the box of
// its outline's points.
struct FillPolygon
{
    std::uint32_t firstRing = 0;
    std::uint32_t ringCount = 0;
    Box box;

    bool operator==(const FillPolygon&) const = default;
};

class Copper
{
public:
    [[nodiscard]] const Stackup& GetStackupConst() const noexcept { return m_stackup; }
    [[nodiscard]] std::span<const CopperSegment> GetSegments() const noexcept { return m_segments; }
    [[nodiscard]] std::span<const CopperArc> GetArcs() const noexcept { return m_arcs; }
    // The arc's polyline: KiCad's points along it, from its start to its end.
    [[nodiscard]] std::span<const CompactPoint> GetArcPolyline(std::size_t arc) const noexcept;
    [[nodiscard]] std::span<const CopperVia> GetVias() const noexcept { return m_vias; }
    [[nodiscard]] std::span<const CopperZone> GetZones() const noexcept { return m_zones; }
    [[nodiscard]] std::span<const CopperFill> GetFills() const noexcept { return m_fills; }
    [[nodiscard]] std::span<const FillPolygon> GetFillPolygons(const CopperFill& fill) const noexcept;
    [[nodiscard]] std::size_t RingCount() const noexcept { return m_ringFirst.size() - 1; }
    [[nodiscard]] std::span<const CompactPoint> GetRing(std::size_t ring) const noexcept;
    // Every fill's points, all rings together.
    [[nodiscard]] std::size_t FillPointCount() const noexcept { return m_ringPoints.size(); }

    // The fills were made for another placement: a part moved since the last fill (route or refill), so a
    // pour's fill may cross the moved part or leave a gap where it stood, and a moved part's own zone is
    // empty (KiCad empties it on any move, B477). Set by whoever knows the board's history (the Session, from
    // its PourAge); false from a plain read of a board, whose saved fills may be old too. A refill makes them
    // fresh. Not in CopperDigest: the digest covers what the copper is, this says how old the fills are.
    [[nodiscard]] bool AreFillsStale() const noexcept { return m_areFillsStale; }

    // The memory it holds, in bytes (vector capacities, and the strings' heap memory).
    [[nodiscard]] std::size_t GetBytes() const noexcept;

private:
    friend class CopperBuilder;
    friend std::uint64_t CopperDigest(const Copper& copper) noexcept;

    Stackup m_stackup;
    std::vector<CopperSegment> m_segments;
    std::vector<CopperArc> m_arcs;
    std::vector<std::uint32_t> m_arcPolylineFirst{0}; // by arc, and one past the last
    std::vector<CompactPoint> m_arcPolylines;
    std::vector<CopperVia> m_vias;
    std::vector<CopperZone> m_zones;
    std::vector<CopperFill> m_fills;
    std::vector<FillPolygon> m_polygons;
    std::vector<std::uint32_t> m_ringFirst{0}; // by ring, and one past the last
    std::vector<CompactPoint> m_ringPoints;
    bool m_areFillsStale = false;
};

// ── The copper's orders (the header's): each item's place, as a key that sorts by `<` ──

[[nodiscard]] inline std::int64_t NetOrder(const std::optional<NetIndex>& net) noexcept
{
    return net ? static_cast<std::int64_t>(net->value) : -1; // no net first
}
[[nodiscard]] inline auto PointOrder(const Point& p) noexcept
{
    return std::tuple(p.x.GetValue(), p.y.GetValue());
}
[[nodiscard]] inline auto SegmentOrder(const CopperSegment& s) noexcept
{
    return std::tuple(NetOrder(s.net), s.layer, PointOrder(s.start), PointOrder(s.end), s.width.GetValue());
}
[[nodiscard]] inline auto ArcOrder(const CopperArc& a) noexcept
{
    return std::tuple(NetOrder(a.net), a.layer, PointOrder(a.start), PointOrder(a.mid), PointOrder(a.end),
                      a.width.GetValue());
}
[[nodiscard]] inline auto ViaOrder(const CopperVia& v) noexcept
{
    return std::tuple(NetOrder(v.net), PointOrder(v.at), v.topLayer, v.bottomLayer, v.diameter.GetValue(),
                      v.drill.GetValue(), v.kind);
}

// ── Measures on the copper (exact where KiCad is) ──

// A segment's length: the nearest whole nanometre (RoundedDistance).
[[nodiscard]] core::Nm SegmentLength(const CopperSegment& segment) noexcept;

// An arc's length along its circle, as KiCad measures it (PCB_ARC::GetLength): the distance from the centre
// to its start times the angle it turns through, start to middle plus middle to end, each folded into
// (-180°, 180°]. In nanometres, not rounded.
[[nodiscard]] double ArcLengthNm(const CopperArc& arc) noexcept;

// A fill polygon's area: its outline's less its holes', in nm², from exact integer sums (no rounding until
// the one conversion to double at the end).
[[nodiscard]] double PolygonAreaNm2(const Copper& copper, const FillPolygon& polygon) noexcept;

// The index in the stackup's layers of KiCad's layer `number`, or nothing if the stackup hasn't it.
[[nodiscard]] std::optional<std::size_t> StackIndexOf(const Stackup& stackup, std::int32_t number) noexcept;

// The height between two copper layers, as KiCad's BOARD_STACKUP::GetLayerDistance: the dielectrics and the
// copper layers between them, plus each of the two layers' own copper, but only half of it for an inner
// layer (whole for F.Cu and B.Cu; each half rounded down, as KiCad's integer division). 0 for one layer to
// itself. Both must be layers of the stackup (checked in debug builds).
[[nodiscard]] core::Nm LayerDistance(const Stackup& stackup, std::int32_t first,
                                     std::int32_t second) noexcept;

// The copper layers a via is on: its top layer, its bottom layer and every layer between them in the
// stackup, in stack order. Empty if either isn't a layer of the stackup.
[[nodiscard]] std::vector<std::int32_t> ViaLayers(const Stackup& stackup, const CopperVia& via);

// B56: the spanning tree of Wirelength.hpp over copper islands. `islands` gives each point's island (any
// numbers; points of one island are joined copper already): the length of the shortest set of straight lines
// that joins every island, each line between the nearest points of the two islands it joins. KiCad's ratsnest
// of a routed net is this tree, its islands KiCad's copper clusters and its points their anchors (pads, track
// ends, vias, each fill polygon's first point), before KiCad moves a line's end along a pour
// (RN_NET::OptimizeRNEdges). 0 for fewer than 2 islands. Allocates; O(n²) in the points of different islands.
[[nodiscard]] core::Nm IslandSpanningTreeLength(std::span<const Point> points,
                                                std::span<const std::uint32_t> islands);

} // namespace perfboard::model
