// PlaneFills (M5-T16): the board's ground and power fills, layer by layer, ready for the return-path check
// (ReturnPath.hpp): which net's fill holds a point, where a straight piece crosses a fill's edge, how far a
// ray goes before it meets a fill, and the nearest fill to a point. No KiCad.
//
// A **plane fill** is the fill of a zone on a net the caller calls a plane (ground or power), teardrops left
// out. Fills come as KiCad stores them (model/Copper.hpp): fractured, so a gap in a plane is a slit pair in
// one outline, not a hole ring. Every inside test here is the even-odd rule over each polygon's rings, exact
// in 128-bit integers, which is right on a fractured outline as it is: a slit's two edges lie on each other
// and cancel. A point exactly on an edge is inside on a fill's left or top edge and outside on its right or
// bottom edge (the half-open rule of the ray to +x; deterministic); the check tests only middles of parts.
//
// Each layer's edges are kept in horizontal bands (k_bandNm high), so a test reads only the edges near it.

#pragma once

#include "perfboard/core/Units.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/model/Copper.hpp"
#include "perfboard/model/Geometry.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace perfboard::analysis {

// The nearest plane fill to a point: its net and the distance to its edge.
struct NearFill
{
    model::NetIndex net;
    core::Nm distanceNm;

    bool operator==(const NearFill&) const = default;
};

// Where a piece crosses a fill's edge: the fraction of the piece's length, and the edge it crosses.
struct EdgeCrossing
{
    double fraction = 0.0;
    model::Point edgeStart;
    model::Point edgeEnd;
};

class PlaneFills
{
public:
    static constexpr std::int64_t k_bandNm = 250'000;

    // `isPlaneNet`: by net index, 1 for a net whose fills are planes (ground or power), else 0.
    PlaneFills(const model::Copper& copper, std::span<const std::uint8_t> isPlaneNet);

    // Whether the layer holds any plane fill.
    [[nodiscard]] bool IsPlaneLayer(std::int32_t layer) const noexcept;

    // The net of the plane fill holding `point` on `layer` (the lowest polygon if two overlap), or nothing.
    [[nodiscard]] std::optional<model::NetIndex> NetAt(std::int32_t layer, model::Point point) const;

    // Where the piece from `a` to `b` crosses an edge of a plane fill on `layer`: each at a fraction of its
    // length strictly between 0 and 1, appended to `crossings` (unsorted; a slit gives the same fraction
    // twice). An edge that lies along the piece gives none.
    void AddCrossings(std::int32_t layer, model::Point a, model::Point b,
                      std::vector<EdgeCrossing>& crossings) const;

    // How far a ray from `from` in the direction (dirX, dirY) (a unit vector) goes before it enters a plane
    // fill on any of `layers`, in nm; nothing if it meets none within `limitNm`. `from` itself is taken to be
    // outside every fill.
    [[nodiscard]] std::optional<core::Nm> Reach(std::span<const std::int32_t> layers, model::Point from,
                                                double dirX, double dirY, core::Nm limitNm) const;

    // A circle a part with no fill may lie in and still count as under the plane (a via's own clearance
    // hole).
    struct Hole
    {
        model::Point at;
        core::Nm radiusNm;
    };

    // Whether plane fill on `layer` lies under the whole straight piece from `a` to `b`: every part of it
    // between two fill edges has its middle in a fill, or in one of `holes`. Sets `net`, if it has none yet,
    // to the first filled part's net (a piece wholly in holes leaves it as it is).
    [[nodiscard]] bool IsUnder(std::int32_t layer, model::Point a, model::Point b,
                               std::span<const Hole> holes, std::optional<model::NetIndex>& net) const;

    // The plane fill on `layer` that holds `point` (distance 0), else the one whose edge is nearest it, if
    // within `withinNm`.
    [[nodiscard]] std::optional<NearFill> NearestFill(std::int32_t layer, model::Point point,
                                                      core::Nm withinNm) const;

    // The box round every plane fill (nothing: there is none).
    [[nodiscard]] std::optional<model::Box> GetBox() const noexcept { return m_box; }

private:
    struct Edge
    {
        model::CompactPoint a;
        model::CompactPoint b;
        std::uint32_t polygon = 0; // into m_polygonNet
    };
    struct Layer
    {
        std::int32_t number = 0;
        std::vector<Edge> edges;
        std::int64_t topNm = 0;               // the first band's top
        std::vector<std::uint32_t> bandFirst; // by band, and one past the last: into bandEdges
        std::vector<std::uint32_t> bandEdges; // edge indices
    };

    void AddFill(const model::Copper& copper, const model::CopperFill& fill, model::NetIndex net);
    static void MakeBands(Layer& layer);
    // Never null for a layer IsPlaneLayer says yes to; null for any other.
    [[nodiscard]] const Layer* FindLayerPtrConst(std::int32_t layer) const noexcept;
    // The edges of the bands from y0 to y1 (both included), each once, ascending.
    [[nodiscard]] static std::vector<std::uint32_t> EdgesBetween(const Layer& layer, std::int64_t y0,
                                                                 std::int64_t y1);

    std::vector<Layer> m_layers; // by layer number
    std::vector<model::NetIndex> m_polygonNet;
    std::optional<model::Box> m_box;
};

} // namespace perfboard::analysis
