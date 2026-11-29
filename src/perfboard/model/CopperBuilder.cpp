#include "perfboard/model/CopperBuilder.hpp"

#include "perfboard/core/Contracts.hpp"

#include <algorithm>
#include <limits>
#include <ranges>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::model {

namespace {

bool FitsInt32(const core::Nm value) noexcept
{
    return value.GetValue() >= std::numeric_limits<std::int32_t>::lowest() &&
           value.GetValue() <= std::numeric_limits<std::int32_t>::max();
}

bool FitsInt32(const Point& p) noexcept
{
    return FitsInt32(p.x) && FitsInt32(p.y);
}

CompactPoint ToCompact(const Point& p) noexcept
{
    return {static_cast<std::int32_t>(p.x.GetValue()), static_cast<std::int32_t>(p.y.GetValue())};
}

bool IsCopperNumber(const std::int32_t number) noexcept
{
    constexpr std::int32_t k_lastCopperNumber = 62; // In30.Cu
    return number >= 0 && number <= k_lastCopperNumber && number % 2 == 0;
}

// F.Cu (0) first, B.Cu (2) last, the inner layers (4, 6, ...) in between in order; one layer: F.Cu.
bool IsInStackOrder(const std::vector<StackLayer>& layers) noexcept
{
    const auto rank = [](const std::int32_t number) { return number == 2 ? 100 : number; }; // B.Cu last
    return layers.front().number == 0 && (layers.size() == 1 || layers.back().number == 2) &&
           std::ranges::is_sorted(layers, std::ranges::less{},
                                  [&rank](const StackLayer& layer) { return rank(layer.number); });
}

} // namespace

void CopperBuilder::SetStackup(Stackup stackup)
{
    PB_ASSERT_ALWAYS(!stackup.layers.empty(), "CopperBuilder: the stackup has no copper layer");
    for (auto layer = stackup.layers.begin(); layer != stackup.layers.end(); ++layer) {
        PB_ASSERT_ALWAYS(IsCopperNumber(layer->number) && !layer->name.empty(),
                         "CopperBuilder: a stackup layer isn't a copper layer, or has no name");
        PB_ASSERT_ALWAYS(
            std::none_of(stackup.layers.begin(), layer,
                         [&](const StackLayer& earlier) { return earlier.number == layer->number; }),
            "CopperBuilder: a copper layer is in the stackup twice");
        PB_ASSERT_ALWAYS(layer->copperThickness.GetValue() >= 0 && layer->dielectricBelow.GetValue() >= 0,
                         "CopperBuilder: a thickness below 0");
    }
    PB_ASSERT_ALWAYS(IsInStackOrder(stackup.layers), "CopperBuilder: the stackup isn't in stack order");
    PB_ASSERT_ALWAYS(stackup.layers.back().dielectricBelow.GetValue() == 0,
                     "CopperBuilder: insulation below the last copper layer");
    m_stackup = std::move(stackup);
}

void CopperBuilder::CheckLayer(const std::int32_t layer) const
{
    PB_ASSERT_ALWAYS(
        StackIndexOf(m_stackup, layer).has_value(),
        "CopperBuilder: an item is on a layer the stackup hasn't (or the stackup isn't set yet)");
}

void CopperBuilder::CheckNet(const std::optional<NetIndex>& net) const
{
    PB_ASSERT_ALWAYS(!net || net->value < m_netCount, "CopperBuilder: a net index past the board's nets");
}

void CopperBuilder::AddSegment(const CopperSegment& segment)
{
    CheckLayer(segment.layer);
    CheckNet(segment.net);
    PB_ASSERT_ALWAYS(FitsInt32(segment.start) && FitsInt32(segment.end),
                     "CopperBuilder: a segment is outside KiCad's 32-bit range");
    PB_ASSERT_ALWAYS(segment.width.GetValue() >= 0, "CopperBuilder: a segment's width below 0");
    m_segments.push_back(segment);
}

void CopperBuilder::AddArc(ArcInput arc)
{
    CheckLayer(arc.arc.layer);
    CheckNet(arc.arc.net);
    PB_ASSERT_ALWAYS(FitsInt32(arc.arc.start) && FitsInt32(arc.arc.mid) && FitsInt32(arc.arc.end) &&
                         FitsInt32(arc.arc.centre),
                     "CopperBuilder: an arc is outside KiCad's 32-bit range");
    PB_ASSERT_ALWAYS(arc.arc.width.GetValue() >= 0, "CopperBuilder: an arc's width below 0");
    PB_ASSERT_ALWAYS(std::ranges::all_of(arc.polyline, [](const Point& p) { return FitsInt32(p); }),
                     "CopperBuilder: an arc's polyline is outside KiCad's 32-bit range");
    m_arcs.push_back(std::move(arc));
}

void CopperBuilder::AddVia(const CopperVia& via)
{
    CheckLayer(via.topLayer);
    CheckLayer(via.bottomLayer);
    CheckNet(via.net);
    const std::optional<std::size_t> top = StackIndexOf(m_stackup, via.topLayer);
    const std::optional<std::size_t> bottom = StackIndexOf(m_stackup, via.bottomLayer);
    PB_ASSERT_ALWAYS(top && bottom && *top <= *bottom,
                     "CopperBuilder: a via's top layer is below its bottom layer");
    PB_ASSERT_ALWAYS(FitsInt32(via.at), "CopperBuilder: a via is outside KiCad's 32-bit range");
    PB_ASSERT_ALWAYS(via.diameter.GetValue() >= 0 && via.drill.GetValue() >= 0,
                     "CopperBuilder: a via's diameter or drill below 0");
    m_vias.push_back(via);
}

void CopperBuilder::AddZone(ZoneInput zone)
{
    PB_ASSERT_ALWAYS(!zone.zone.id.empty(), "CopperBuilder: a zone with no ID");
    CheckNet(zone.zone.net);
    std::set<std::int32_t> layers;
    for (const FillInput& fill : zone.fills) {
        CheckLayer(fill.layer);
        PB_ASSERT_ALWAYS(layers.insert(fill.layer).second,
                         "CopperBuilder: a zone has two fills on one layer");
        PB_ASSERT_ALWAYS(!fill.polygons.empty(), "CopperBuilder: a fill with no polygon");
        for (const std::vector<std::vector<Point>>& polygon : fill.polygons) {
            PB_ASSERT_ALWAYS(!polygon.empty(), "CopperBuilder: a fill polygon with no outline");
            for (const std::vector<Point>& ring : polygon) {
                PB_ASSERT_ALWAYS(std::ranges::all_of(ring, [](const Point& p) { return FitsInt32(p); }),
                                 "CopperBuilder: a fill point is outside KiCad's 32-bit range");
            }
        }
    }
    m_zones.push_back(std::move(zone));
}

void CopperBuilder::AddZones(Copper& copper)
{
    const auto byId = [](const ZoneInput& zone) -> const std::string& { return zone.zone.id; };
    std::ranges::sort(m_zones, {}, byId);
    PB_ASSERT_ALWAYS(std::ranges::adjacent_find(m_zones, {}, byId) == m_zones.end(),
                     "CopperBuilder: two zones with one ID");
    for (std::size_t z = 0; z < m_zones.size(); ++z) {
        ZoneInput& zone = m_zones[z];
        std::ranges::sort(zone.fills, {}, &FillInput::layer);
        for (const FillInput& fill : zone.fills) {
            copper.m_fills.push_back({static_cast<std::uint32_t>(z), fill.layer,
                                      static_cast<std::uint32_t>(copper.m_polygons.size()),
                                      static_cast<std::uint32_t>(fill.polygons.size())});
            for (const std::vector<std::vector<Point>>& polygon : fill.polygons) {
                FillPolygon added{static_cast<std::uint32_t>(copper.m_ringFirst.size() - 1),
                                  static_cast<std::uint32_t>(polygon.size()),
                                  {}};
                const std::vector<Point>& outline = polygon.front();
                if (!outline.empty()) {
                    added.box = {outline.front(), outline.front()};
                }
                for (const Point& p : outline) {
                    added.box = {{std::min(added.box.min.x, p.x), std::min(added.box.min.y, p.y)},
                                 {std::max(added.box.max.x, p.x), std::max(added.box.max.y, p.y)}};
                }
                for (const std::vector<Point>& ring : polygon) {
                    for (const Point& p : ring) {
                        copper.m_ringPoints.push_back(ToCompact(p));
                    }
                    copper.m_ringFirst.push_back(static_cast<std::uint32_t>(copper.m_ringPoints.size()));
                }
                copper.m_polygons.push_back(added);
            }
        }
        copper.m_zones.push_back(std::move(zone.zone));
    }
}

Copper CopperBuilder::Build()
{
    PB_ASSERT_ALWAYS(!m_stackup.layers.empty(), "CopperBuilder: no stackup");
    Copper copper;
    copper.m_stackup = std::move(m_stackup);

    std::ranges::sort(m_segments, {}, SegmentOrder);
    copper.m_segments = std::move(m_segments);

    std::ranges::sort(m_arcs, {}, [](const ArcInput& arc) { return ArcOrder(arc.arc); });
    copper.m_arcs.reserve(m_arcs.size());
    for (const ArcInput& arc : m_arcs) {
        copper.m_arcs.push_back(arc.arc);
        for (const Point& p : arc.polyline) {
            copper.m_arcPolylines.push_back(ToCompact(p));
        }
        copper.m_arcPolylineFirst.push_back(static_cast<std::uint32_t>(copper.m_arcPolylines.size()));
    }

    std::ranges::sort(m_vias, {}, ViaOrder);
    copper.m_vias = std::move(m_vias);
    copper.m_areFillsStale = m_areFillsStale;

    AddZones(copper);
    PB_ASSERT_ALWAYS(copper.m_ringPoints.size() <= std::numeric_limits<std::uint32_t>::max(),
                     "CopperBuilder: more fill points than a 32-bit index holds");
    m_arcs.clear();
    m_zones.clear();
    return copper;
}

} // namespace perfboard::model
