#include "perfboard/analysis/OwnCopper.hpp"

#include "perfboard/model/Pose.hpp"
#include "perfboard/model/Regions.hpp"
#include "perfboard/model/Wirelength.hpp"

#include <algorithm>
#include <cstddef>
#include <span>

namespace perfboard::analysis {

namespace {

// `from` + (to - from) × k / n, rounded to the nearest nm in integers (n > 0, 0 <= k <= n).
model::Point Between(const model::Point from, const model::Point to, const std::int64_t k,
                     const std::int64_t n)
{
    const auto along = [&](const std::int64_t a, const std::int64_t b) {
        const std::int64_t twice = (2 * (b - a) * k) / n; // twice the step, so the half can round
        return a + ((twice >= 0 ? twice + 1 : twice - 1) / 2);
    };
    return {core::Nm(along(from.x.GetValue(), to.x.GetValue())),
            core::Nm(along(from.y.GetValue(), to.y.GetValue()))};
}

// The points after `from` up to and including `to`, every k_coverStepNm at most.
void AddHalf(const model::Point from, const model::Point to, std::vector<model::Point>& samples)
{
    const std::int64_t lengthNm = model::RoundedDistance(from, to).GetValue();
    const std::int64_t steps =
        std::max<std::int64_t>(1, (lengthNm + k_coverStepNm.GetValue() - 1) / k_coverStepNm.GetValue());
    for (std::int64_t k = 1; k <= steps; ++k) {
        samples.push_back(k == steps ? to : Between(from, to, k, steps));
    }
}

bool IsInBox(const model::Box& box, const model::Point point) noexcept
{
    return point.x >= box.min.x && point.x <= box.max.x && point.y >= box.min.y && point.y <= box.max.y;
}

} // namespace

std::vector<model::Point> CoverSamples(const model::Point start, const model::Point mid,
                                       const model::Point end)
{
    std::vector<model::Point> samples{start};
    AddHalf(start, mid, samples);
    AddHalf(mid, end, samples);
    return samples;
}

OwnCopper::OwnCopper(const model::Board& board, const model::Copper& copper,
                     const model::RoutingFacts* pads) noexcept
    : m_board(&board), m_copper(&copper), m_pads(pads), m_areFillsUsed(!copper.AreFillsStale())
{
}

bool OwnCopper::IsInPad(const model::NetIndex net, const std::int32_t layer, const model::Point point) const
{
    if (m_pads == nullptr || layer < 0 || layer >= 64) {
        return false;
    }
    const std::uint64_t bit = std::uint64_t{1} << static_cast<std::uint32_t>(layer);
    return std::ranges::any_of(m_board->GetNetPads(net), [&](const std::uint32_t pad) {
        if ((m_pads->padCopperLayers[pad] & bit) == 0) {
            return false;
        }
        const model::PadIndex index{pad};
        return IsInBox(model::BoxAt(m_pads->padLibCopper[pad], m_board->GetPose(m_board->GetPart(index))),
                       point);
    });
}

std::vector<std::vector<std::vector<model::Point>>> OwnCopper::FillsOf(const model::NetIndex net,
                                                                       const std::int32_t layer) const
{
    std::vector<std::vector<std::vector<model::Point>>> polygons;
    if (!m_areFillsUsed) {
        return polygons;
    }
    const std::span<const model::CopperZone> zones = m_copper->GetZones();
    for (const model::CopperFill& fill : m_copper->GetFills()) {
        const model::CopperZone& zone = zones[fill.zone];
        if (fill.layer != layer || zone.isTeardrop || zone.net != net) {
            continue;
        }
        for (const model::FillPolygon& polygon : m_copper->GetFillPolygons(fill)) {
            std::vector<std::vector<model::Point>> rings;
            rings.reserve(polygon.ringCount);
            for (std::uint32_t r = 0; r < polygon.ringCount; ++r) {
                std::vector<model::Point> ring;
                for (const model::CompactPoint& point : m_copper->GetRing(polygon.firstRing + r)) {
                    ring.push_back(point.ToPoint());
                }
                rings.push_back(std::move(ring));
            }
            polygons.push_back(std::move(rings));
        }
    }
    return polygons;
}

bool OwnCopper::IsCovered(const model::NetIndex net, const std::int32_t layer,
                          const std::vector<model::Point>& samples) const
{
    const std::vector<std::vector<std::vector<model::Point>>> fills = FillsOf(net, layer);
    return std::ranges::all_of(samples, [&](const model::Point& point) {
        return IsInPad(net, layer, point) ||
               std::ranges::any_of(fills, [&](const std::vector<std::vector<model::Point>>& rings) {
                   return model::IsInsideRings(rings, point);
               });
    });
}

} // namespace perfboard::analysis
