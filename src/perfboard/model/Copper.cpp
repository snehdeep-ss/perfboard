#include "perfboard/model/Copper.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/model/Wirelength.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <numbers>
#include <ranges>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::model {

namespace {

__extension__ using Int128 = __int128; // GCC's and Clang's: the exact shoelace sum of a ring

template <typename T> std::size_t Bytes(const std::vector<T>& values) noexcept
{
    return values.capacity() * sizeof(T);
}

std::size_t TextBytes(const std::string& text) noexcept
{
    return text.capacity() > std::string().capacity() ? text.capacity() + 1 : 0; // only heap-held text
}

// Twice a ring's signed area (the shoelace sum), exact in 128 bits for 32-bit points.
Int128 TwiceSignedArea(const std::span<const CompactPoint> ring) noexcept
{
    Int128 sum = 0;
    for (std::size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
        sum += (static_cast<Int128>(ring[j].xNm) * ring[i].yNm) -
               (static_cast<Int128>(ring[i].xNm) * ring[j].yNm);
    }
    return sum;
}

double ToDouble(const Int128 value) noexcept
{
    return static_cast<double>(value);
}

// An angle in radians folded into (-π, π], as KiCad's Normalize180.
double Fold(double radians) noexcept
{
    while (radians <= -std::numbers::pi) {
        radians += 2 * std::numbers::pi;
    }
    while (radians > std::numbers::pi) {
        radians -= 2 * std::numbers::pi;
    }
    return radians;
}

double AngleOf(const Point& from, const Point& to) noexcept
{
    return std::atan2(static_cast<double>((to.y - from.y).GetValue()),
                      static_cast<double>((to.x - from.x).GetValue()));
}

// Points grouped island by island: `order` holds point indices, each island's a block from `first[i]` to
// `first[i + 1]`; `islandOf` gives each place in `order` its block.
struct IslandGroups
{
    std::vector<std::uint32_t> order;
    std::vector<std::size_t> first;
    std::vector<std::size_t> islandOf;

    [[nodiscard]] std::size_t Count() const noexcept { return first.size() - 1; }
};

IslandGroups GroupByIsland(const std::span<const std::uint32_t> islands)
{
    IslandGroups groups;
    groups.order.resize(islands.size());
    for (std::uint32_t i = 0; i < groups.order.size(); ++i) {
        groups.order[i] = i;
    }
    std::ranges::stable_sort(groups.order, {}, [&islands](const std::uint32_t i) { return islands[i]; });
    groups.islandOf.resize(islands.size());
    for (std::size_t k = 0; k < groups.order.size(); ++k) {
        if (k == 0 || islands[groups.order[k]] != islands[groups.order[k - 1]]) {
            groups.first.push_back(k);
        }
        groups.islandOf[k] = groups.first.size() - 1;
    }
    groups.first.push_back(groups.order.size());
    return groups;
}

} // namespace

std::span<const CompactPoint> Copper::GetArcPolyline(const std::size_t arc) const noexcept
{
    PB_PRECONDITION(arc < m_arcs.size(), "Copper::GetArcPolyline: no such arc");
    return std::span(m_arcPolylines)
        .subspan(m_arcPolylineFirst[arc], m_arcPolylineFirst[arc + 1] - m_arcPolylineFirst[arc]);
}

std::span<const FillPolygon> Copper::GetFillPolygons(const CopperFill& fill) const noexcept
{
    return std::span(m_polygons).subspan(fill.firstPolygon, fill.polygonCount);
}

std::span<const CompactPoint> Copper::GetRing(const std::size_t ring) const noexcept
{
    PB_PRECONDITION(ring < RingCount(), "Copper::GetRing: no such ring");
    return std::span(m_ringPoints).subspan(m_ringFirst[ring], m_ringFirst[ring + 1] - m_ringFirst[ring]);
}

std::size_t Copper::GetBytes() const noexcept
{
    std::size_t bytes = sizeof(Copper) + Bytes(m_stackup.layers) + Bytes(m_segments) + Bytes(m_arcs) +
                        Bytes(m_arcPolylineFirst) + Bytes(m_arcPolylines) + Bytes(m_vias) + Bytes(m_zones) +
                        Bytes(m_fills) + Bytes(m_polygons) + Bytes(m_ringFirst) + Bytes(m_ringPoints);
    for (const StackLayer& layer : m_stackup.layers) {
        bytes += TextBytes(layer.name);
    }
    for (const CopperZone& zone : m_zones) {
        bytes += TextBytes(zone.id) + TextBytes(zone.name);
    }
    return bytes;
}

core::Nm SegmentLength(const CopperSegment& segment) noexcept
{
    return RoundedDistance(segment.start, segment.end);
}

double ArcLengthNm(const CopperArc& arc) noexcept
{
    const double radius = std::hypot(static_cast<double>((arc.start.x - arc.centre.x).GetValue()),
                                     static_cast<double>((arc.start.y - arc.centre.y).GetValue()));
    const double start = AngleOf(arc.centre, arc.start);
    const double mid = AngleOf(arc.centre, arc.mid);
    const double end = AngleOf(arc.centre, arc.end);
    return radius * std::abs(Fold(mid - start) + Fold(end - mid));
}

double PolygonAreaNm2(const Copper& copper, const FillPolygon& polygon) noexcept
{
    Int128 twice = 0;
    for (std::uint32_t r = 0; r < polygon.ringCount; ++r) {
        const std::span<const CompactPoint> ring = copper.GetRing(polygon.firstRing + r);
        if (ring.size() < 3) {
            continue; // no inside
        }
        const Int128 ringTwice = TwiceSignedArea(ring);
        const Int128 magnitude = ringTwice < 0 ? -ringTwice : ringTwice;
        twice += r == 0 ? magnitude : -magnitude; // the outline, less each hole
    }
    return ToDouble(twice) / 2.0;
}

std::optional<std::size_t> StackIndexOf(const Stackup& stackup, const std::int32_t number) noexcept
{
    const auto found = std::ranges::find(stackup.layers, number, &StackLayer::number);
    if (found == stackup.layers.end()) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(found - stackup.layers.begin());
}

core::Nm LayerDistance(const Stackup& stackup, const std::int32_t first, const std::int32_t second) noexcept
{
    const std::optional<std::size_t> a = StackIndexOf(stackup, first);
    const std::optional<std::size_t> b = StackIndexOf(stackup, second);
    PB_PRECONDITION(a && b, "LayerDistance: a layer the stackup hasn't");
    if (!a || !b || *a == *b) {
        return core::Nm(0);
    }
    const std::size_t top = std::min(*a, *b);
    const std::size_t bottom = std::max(*a, *b);
    const std::size_t last = stackup.layers.size() - 1;
    // An outer layer's copper counts whole, an inner one's half (KiCad: "only count half of each internal
    // copper layer"), for the two end layers; every layer between counts whole.
    const auto endCopper = [&](const std::size_t index) {
        const std::int64_t thickness = stackup.layers[index].copperThickness.GetValue();
        return index == 0 || index == last ? thickness : thickness / 2;
    };
    std::int64_t total = endCopper(top) + endCopper(bottom);
    for (std::size_t i = top; i < bottom; ++i) {
        total += stackup.layers[i].dielectricBelow.GetValue();
        total += i > top ? stackup.layers[i].copperThickness.GetValue() : 0;
    }
    return core::Nm(total);
}

std::vector<std::int32_t> ViaLayers(const Stackup& stackup, const CopperVia& via)
{
    const std::optional<std::size_t> top = StackIndexOf(stackup, via.topLayer);
    const std::optional<std::size_t> bottom = StackIndexOf(stackup, via.bottomLayer);
    if (!top || !bottom) {
        return {};
    }
    std::vector<std::int32_t> layers;
    for (std::size_t i = std::min(*top, *bottom); i <= std::max(*top, *bottom); ++i) {
        layers.push_back(stackup.layers[i].number);
    }
    return layers;
}

// Prim's algorithm over the islands: each round joins the island nearest to the tree so far, by its nearest
// point. Joining whole islands at once is KiCad's zero-length lines inside a cluster.
core::Nm IslandSpanningTreeLength(const std::span<const Point> points,
                                  const std::span<const std::uint32_t> islands)
{
    PB_PRECONDITION(points.size() == islands.size(), "IslandSpanningTreeLength: one island per point");
    const IslandGroups groups = GroupByIsland(islands);
    if (groups.Count() < 2) {
        return core::Nm(0);
    }
    constexpr std::int64_t k_far = std::numeric_limits<std::int64_t>::max();
    std::vector<std::int64_t> nearest(groups.order.size(), k_far); // by place in `order`: to the tree so far
    std::vector<bool> isInTree(groups.Count(), false);
    // Brings `nearest` up to date with an island just joined.
    const auto join = [&](const std::size_t island) {
        isInTree[island] = true;
        for (std::size_t k = 0; k < groups.order.size(); ++k) {
            for (std::size_t m = groups.first[island];
                 m < groups.first[island + 1] && !isInTree[groups.islandOf[k]]; ++m) {
                const Point from = points[groups.order[m]];
                nearest[k] = std::min(nearest[k], RoundedDistance(from, points[groups.order[k]]).GetValue());
            }
        }
    };
    join(0);
    std::int64_t total = 0;
    for (std::size_t joined = 1; joined < groups.Count(); ++joined) {
        std::size_t next = 0;
        std::int64_t bestLength = k_far;
        for (std::size_t k = 0; k < groups.order.size(); ++k) {
            if (!isInTree[groups.islandOf[k]] && nearest[k] < bestLength) {
                bestLength = nearest[k];
                next = groups.islandOf[k];
            }
        }
        total += bestLength;
        join(next);
    }
    return core::Nm(total);
}

} // namespace perfboard::model
