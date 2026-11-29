#include "perfboard/analysis/PlaneFills.hpp"

#include "perfboard/model/Wirelength.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>

namespace perfboard::analysis {

namespace {

// 128-bit integers (a GCC and Clang extension), so the cross products of 32-bit coordinates can't overflow.
__extension__ using Int128 = __int128;

// Twice the signed area of the triangle (a, b, p): > 0 when p lies left of a→b (in KiCad's axes, y down).
Int128 Cross(const model::Point& a, const model::Point& b, const model::Point& p) noexcept
{
    return Int128{(b.x - a.x).GetValue()} * (p.y - a.y).GetValue() -
           Int128{(b.y - a.y).GetValue()} * (p.x - a.x).GetValue();
}

int Sign(const Int128 value) noexcept
{
    if (value > 0) {
        return 1;
    }
    return value < 0 ? -1 : 0;
}

model::Point Along(const model::Point from, const double dirX, const double dirY, const double distanceNm)
{
    return {core::Nm(from.x.GetValue() + std::llround(dirX * distanceNm)),
            core::Nm(from.y.GetValue() + std::llround(dirY * distanceNm))};
}

void Grow(std::optional<model::Box>& box, const model::Box& more) noexcept
{
    if (!box) {
        box = more;
        return;
    }
    box->min = {std::min(box->min.x, more.min.x), std::min(box->min.y, more.min.y)};
    box->max = {std::max(box->max.x, more.max.x), std::max(box->max.y, more.max.y)};
}

} // namespace

PlaneFills::PlaneFills(const model::Copper& copper, const std::span<const std::uint8_t> isPlaneNet)
{
    for (const model::CopperFill& fill : copper.GetFills()) {
        const std::optional<model::NetIndex> net = copper.GetZones()[fill.zone].net;
        if (!copper.GetZones()[fill.zone].isTeardrop && net && net->value < isPlaneNet.size() &&
            isPlaneNet[net->value] != 0) {
            AddFill(copper, fill, *net);
        }
    }
    std::ranges::sort(m_layers, {}, &Layer::number);
    for (Layer& layer : m_layers) {
        MakeBands(layer);
    }
}

void PlaneFills::AddFill(const model::Copper& copper, const model::CopperFill& fill,
                         const model::NetIndex net)
{
    auto layer = std::ranges::find(m_layers, fill.layer, &Layer::number);
    if (layer == m_layers.end()) {
        m_layers.emplace_back();
        m_layers.back().number = fill.layer;
        layer = m_layers.end() - 1;
    }
    for (const model::FillPolygon& polygon : copper.GetFillPolygons(fill)) {
        const auto id = static_cast<std::uint32_t>(m_polygonNet.size());
        m_polygonNet.push_back(net);
        Grow(m_box, polygon.box);
        for (std::uint32_t r = 0; r < polygon.ringCount; ++r) {
            const std::span<const model::CompactPoint> ring = copper.GetRing(polygon.firstRing + r);
            for (std::size_t i = 0; i < ring.size(); ++i) {
                const model::CompactPoint& a = ring[i];
                const model::CompactPoint& b = ring[(i + 1) % ring.size()];
                if (!(a == b)) {
                    layer->edges.push_back({a, b, id});
                }
            }
        }
    }
}

void PlaneFills::MakeBands(Layer& layer)
{
    std::int64_t top = 0;
    std::int64_t bottom = 0;
    for (std::size_t e = 0; e < layer.edges.size(); ++e) {
        const Edge& edge = layer.edges[e];
        top =
            e == 0 ? std::min(edge.a.yNm, edge.b.yNm) : std::min<std::int64_t>({top, edge.a.yNm, edge.b.yNm});
        bottom = e == 0 ? std::max(edge.a.yNm, edge.b.yNm)
                        : std::max<std::int64_t>({bottom, edge.a.yNm, edge.b.yNm});
    }
    layer.topNm = top;
    const auto bands = static_cast<std::size_t>((bottom - top) / k_bandNm + 1);
    const auto bandOf = [&](const std::int64_t y) { return static_cast<std::size_t>((y - top) / k_bandNm); };
    // Two passes: count each band's edges, then put each edge in every band it spans.
    std::vector<std::uint32_t> next(bands + 1, 0);
    for (const Edge& edge : layer.edges) {
        for (std::size_t b = bandOf(std::min(edge.a.yNm, edge.b.yNm));
             b <= bandOf(std::max(edge.a.yNm, edge.b.yNm)); ++b) {
            ++next[b + 1];
        }
    }
    for (std::size_t b = 1; b <= bands; ++b) {
        next[b] += next[b - 1];
    }
    layer.bandFirst = next;
    layer.bandEdges.assign(next[bands], 0);
    for (std::size_t e = 0; e < layer.edges.size(); ++e) {
        const Edge& edge = layer.edges[e];
        for (std::size_t b = bandOf(std::min(edge.a.yNm, edge.b.yNm));
             b <= bandOf(std::max(edge.a.yNm, edge.b.yNm)); ++b) {
            layer.bandEdges[next[b]++] = static_cast<std::uint32_t>(e);
        }
    }
}

const PlaneFills::Layer* PlaneFills::FindLayerPtrConst(const std::int32_t layer) const noexcept
{
    const auto found = std::ranges::find(m_layers, layer, &Layer::number);
    return found == m_layers.end() ? nullptr : &*found;
}

bool PlaneFills::IsPlaneLayer(const std::int32_t layer) const noexcept
{
    return FindLayerPtrConst(layer) != nullptr;
}

std::vector<std::uint32_t> PlaneFills::EdgesBetween(const Layer& layer, const std::int64_t y0,
                                                    const std::int64_t y1)
{
    std::vector<std::uint32_t> edges;
    const auto bands = static_cast<std::int64_t>(layer.bandFirst.size()) - 1;
    const std::int64_t first = y0 < layer.topNm ? 0 : (y0 - layer.topNm) / k_bandNm;
    if (y1 < layer.topNm) {
        return edges;
    }
    const std::int64_t last = std::min<std::int64_t>(bands - 1, (y1 - layer.topNm) / k_bandNm);
    for (std::int64_t b = first; b <= last; ++b) {
        const auto band = static_cast<std::size_t>(b);
        edges.insert(edges.end(), layer.bandEdges.begin() + layer.bandFirst[band],
                     layer.bandEdges.begin() + layer.bandFirst[band + 1]);
    }
    std::ranges::sort(edges);
    const auto [from, to] = std::ranges::unique(edges);
    edges.erase(from, to);
    return edges;
}

std::optional<model::NetIndex> PlaneFills::NetAt(const std::int32_t layer, const model::Point point) const
{
    const Layer* found = FindLayerPtrConst(layer);
    const std::int64_t y = point.y.GetValue();
    if (found == nullptr || y < found->topNm) {
        return std::nullopt;
    }
    const auto band = static_cast<std::size_t>((y - found->topNm) / k_bandNm);
    if (band + 1 >= found->bandFirst.size()) {
        return std::nullopt;
    }
    // Even-odd along a ray to +x: an edge counts when it spans y half-open and meets the ray right of the
    // point.
    std::vector<std::uint32_t> polygons;
    for (std::uint32_t i = found->bandFirst[band]; i < found->bandFirst[band + 1]; ++i) {
        const Edge& edge = found->edges[found->bandEdges[i]];
        if ((edge.a.yNm > y) == (edge.b.yNm > y)) {
            continue;
        }
        const Int128 across = Cross(edge.a.ToPoint(), edge.b.ToPoint(), point);
        // Right of the point: the crossing's x is beyond it. With the edge going down (b.y > a.y) that makes
        // the cross product positive (an edge from (0, 0) to (0, 10) and the point (-5, 5): +50).
        const bool isRight = edge.b.yNm > edge.a.yNm ? across > 0 : across < 0;
        if (isRight) {
            polygons.push_back(edge.polygon);
        }
    }
    std::ranges::sort(polygons);
    for (std::size_t i = 0; i < polygons.size();) {
        std::size_t j = i;
        while (j < polygons.size() && polygons[j] == polygons[i]) {
            ++j;
        }
        if ((j - i) % 2 == 1) {
            return m_polygonNet[polygons[i]];
        }
        i = j;
    }
    return std::nullopt;
}

void PlaneFills::AddCrossings(const std::int32_t layer, const model::Point a, const model::Point b,
                              std::vector<EdgeCrossing>& crossings) const
{
    const Layer* found = FindLayerPtrConst(layer);
    if (found == nullptr) {
        return;
    }
    const std::int64_t minX = std::min(a.x, b.x).GetValue();
    const std::int64_t maxX = std::max(a.x, b.x).GetValue();
    for (const std::uint32_t e :
         EdgesBetween(*found, std::min(a.y, b.y).GetValue(), std::max(a.y, b.y).GetValue())) {
        const Edge& edge = found->edges[e];
        if (std::max(edge.a.xNm, edge.b.xNm) < minX || std::min(edge.a.xNm, edge.b.xNm) > maxX) {
            continue;
        }
        const model::Point c = edge.a.ToPoint();
        const model::Point d = edge.b.ToPoint();
        const int d1 = Sign(Cross(a, b, c));
        const int d2 = Sign(Cross(a, b, d));
        if ((d1 == 0 && d2 == 0) || d1 * d2 > 0) {
            continue; // along the piece, or both ends on one side
        }
        const Int128 d3 = Cross(c, d, a);
        const Int128 d4 = Cross(c, d, b);
        if (Sign(d3) * Sign(d4) > 0 || d3 == d4) {
            continue;
        }
        const double fraction = static_cast<double>(d3) / static_cast<double>(d3 - d4);
        if (fraction > 0.0 && fraction < 1.0) {
            crossings.push_back({fraction, c, d});
        }
    }
}

bool PlaneFills::IsUnder(const std::int32_t layer, const model::Point a, const model::Point b,
                         const std::span<const Hole> holes, std::optional<model::NetIndex>& net) const
{
    std::vector<EdgeCrossing> cuts{{0.0, {}, {}}, {1.0, {}, {}}};
    AddCrossings(layer, a, b, cuts);
    std::ranges::sort(cuts, {}, &EdgeCrossing::fraction);
    const auto dx = static_cast<double>((b.x - a.x).GetValue());
    const auto dy = static_cast<double>((b.y - a.y).GetValue());
    const double length = std::sqrt(dx * dx + dy * dy);
    for (std::size_t i = 0; i + 1 < cuts.size(); ++i) {
        const double middle = (cuts[i].fraction + cuts[i + 1].fraction) / 2.0;
        if ((cuts[i + 1].fraction - cuts[i].fraction) * length < 1.0) {
            continue; // under a nanometre: a slit
        }
        const model::Point at{a.x + core::Nm(std::llround(middle * dx)),
                              a.y + core::Nm(std::llround(middle * dy))};
        const std::optional<model::NetIndex> found = NetAt(layer, at);
        const bool isInHole = std::ranges::any_of(
            holes, [&](const Hole& hole) { return model::RoundedDistance(hole.at, at) <= hole.radiusNm; });
        if (!found && !isInHole) {
            return false;
        }
        net = net ? net : found;
    }
    return true;
}

std::optional<core::Nm> PlaneFills::Reach(const std::span<const std::int32_t> layers, const model::Point from,
                                          const double dirX, const double dirY, const core::Nm limitNm) const
{
    const auto isCovered = [&](const double distanceNm) {
        const model::Point at = Along(from, dirX, dirY, distanceNm);
        return std::ranges::any_of(layers,
                                   [&](const std::int32_t layer) { return NetAt(layer, at).has_value(); });
    };
    const auto limit = static_cast<double>(limitNm.GetValue());
    double start = 0.0;
    double chunk = 1e6; // 1 mm, doubled each round: most rays end near their start
    std::vector<EdgeCrossing> crossings;
    while (start < limit) {
        const double end = std::min(limit, start + chunk);
        const model::Point p0 = Along(from, dirX, dirY, start);
        const model::Point p1 = Along(from, dirX, dirY, end);
        crossings.clear();
        for (const std::int32_t layer : layers) {
            AddCrossings(layer, p0, p1, crossings);
        }
        std::ranges::sort(crossings, {}, &EdgeCrossing::fraction);
        // The chunk's start is checked too, so a crossing that falls right on it is not missed.
        double previous = start;
        for (std::size_t i = 0; i <= crossings.size(); ++i) {
            const double next = i < crossings.size() ? start + crossings[i].fraction * (end - start) : end;
            if (next - previous >= 1.0 && isCovered((previous + next) / 2.0)) {
                return core::Nm(std::llround(previous));
            }
            previous = std::max(previous, next);
        }
        start = end;
        chunk *= 2.0;
    }
    return std::nullopt;
}

std::optional<NearFill> PlaneFills::NearestFill(const std::int32_t layer, const model::Point point,
                                                const core::Nm withinNm) const
{
    const Layer* found = FindLayerPtrConst(layer);
    if (found == nullptr) {
        return std::nullopt;
    }
    if (const std::optional<model::NetIndex> inside = NetAt(layer, point)) {
        return NearFill{*inside, core::Nm(0)};
    }
    const std::int64_t within = withinNm.GetValue();
    const auto px = static_cast<double>(point.x.GetValue());
    const auto py = static_cast<double>(point.y.GetValue());
    std::optional<NearFill> best;
    double bestNm = static_cast<double>(within) + 0.5;
    for (const std::uint32_t e :
         EdgesBetween(*found, point.y.GetValue() - within, point.y.GetValue() + within)) {
        const Edge& edge = found->edges[e];
        const auto ax = static_cast<double>(edge.a.xNm);
        const auto ay = static_cast<double>(edge.a.yNm);
        const double vx = static_cast<double>(edge.b.xNm) - ax;
        const double vy = static_cast<double>(edge.b.yNm) - ay;
        const double t = std::clamp(((px - ax) * vx + (py - ay) * vy) / (vx * vx + vy * vy), 0.0, 1.0);
        const double dx = ax + t * vx - px;
        const double dy = ay + t * vy - py;
        const double distance = std::sqrt(dx * dx + dy * dy);
        if (distance < bestNm) {
            bestNm = distance;
            best = NearFill{m_polygonNet[edge.polygon], core::Nm(std::llround(distance))};
        }
    }
    return best;
}

} // namespace perfboard::analysis
