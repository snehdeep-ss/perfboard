#include "perfboard/model/RoutingWalls.hpp"

#include "perfboard/core/Contracts.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

namespace perfboard::model {

const char* WallKindName(const WallKind kind) noexcept
{
    switch (kind) {
    case WallKind::k_PadCopper:
        return "pad";
    case WallKind::k_Hole:
        return "hole";
    case WallKind::k_Text:
        return "text";
    case WallKind::k_DrawnCopper:
        return "drawn_copper";
    case WallKind::k_Barcode:
        return "barcode";
    case WallKind::k_Dimension:
        return "dimension";
    case WallKind::k_Keepout:
        return "keepout";
    case WallKind::k_Edge:
        return "edge";
    case WallKind::k_Other:
        return "other";
    case WallKind::k_ThermalRing:
        return "thermal_ring";
    case WallKind::k_PourRing:
        return "pour_ring";
    }
    return "?";
}

namespace {

// The box round `points`, grown by `growNm` on every side.
Box BoxRound(const std::vector<Point>& points, const std::int64_t growNm) noexcept
{
    Box box{points.front(), points.front()};
    for (const Point& point : points) {
        box.min.x = std::min(box.min.x, point.x);
        box.min.y = std::min(box.min.y, point.y);
        box.max.x = std::max(box.max.x, point.x);
        box.max.y = std::max(box.max.y, point.y);
    }
    const core::Nm grow(growNm);
    return {{box.min.x - grow, box.min.y - grow}, {box.max.x + grow, box.max.y + grow}};
}

} // namespace

Box BoundsOf(const WallShape& shape) noexcept
{
    const std::int64_t widthNm = shape.widthNm.GetValue();
    switch (shape.kind) {
    case WallShapeKind::k_Circle:
        return BoxRound({shape.a}, widthNm / 2);
    case WallShapeKind::k_Line:
        return BoxRound({shape.a, shape.b}, (widthNm + 1) / 2);
    case WallShapeKind::k_Box:
        return shape.box;
    case WallShapeKind::k_Polygon:
        return BoxRound(shape.points, 0);
    case WallShapeKind::k_Chain:
        return BoxRound(shape.points, (widthNm + 1) / 2);
    }
    return shape.box;
}

namespace {

double AngleOf(const Point point, const double cx, const double cy) noexcept
{
    return std::atan2(static_cast<double>(point.y.GetValue()) - cy,
                      static_cast<double>(point.x.GetValue()) - cx);
}

// `angle` taken into [0, 2 pi).
double Turn(const double angle) noexcept
{
    constexpr double k_full = 2.0 * std::numbers::pi;
    const double turned = std::fmod(angle, k_full);
    return turned < 0.0 ? turned + k_full : turned;
}

} // namespace

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): KiCad's arc's own points, named in KiCad's order
WallShape ArcChain(const Point centre, const Point start, const Point mid, const Point end,
                   const core::Nm widthNm)
{
    const auto cx = static_cast<double>(centre.x.GetValue());
    const auto cy = static_cast<double>(centre.y.GetValue());
    const double dx = static_cast<double>(start.x.GetValue()) - cx;
    const double dy = static_cast<double>(start.y.GetValue()) - cy;
    const double radius = std::sqrt((dx * dx) + (dy * dy));
    const double startAngle = std::atan2(dy, dx);
    // The sweep from start to end that passes mid (the whole circle when they meet).
    double sweep = 2.0 * std::numbers::pi;
    if (start != end) {
        const double forward = Turn(AngleOf(end, cx, cy) - startAngle);
        sweep =
            Turn(AngleOf(mid, cx, cy) - startAngle) < forward ? forward : forward - (2.0 * std::numbers::pi);
    }
    // The largest step whose chord stays within the sagitta of the arc, at most a quarter turn.
    const double ratio = std::min(static_cast<double>(k_arcSagittaNm) / std::max(radius, 1.0), 1.0);
    const double step = std::min(2.0 * std::acos(1.0 - ratio), std::numbers::pi / 2.0);
    const auto count =
        std::max<std::int64_t>(static_cast<std::int64_t>(std::ceil(std::abs(sweep) / step)), 1);
    WallShape chain;
    chain.kind = WallShapeKind::k_Chain;
    chain.widthNm = widthNm + core::Nm(2 * k_arcGrowthNm);
    chain.points.reserve(static_cast<std::size_t>(count) + 1);
    chain.points.push_back(start);
    for (std::int64_t k = 1; k <= count; ++k) {
        const double angle = startAngle + (sweep * static_cast<double>(k) / static_cast<double>(count));
        chain.points.push_back({core::Nm(std::llround(cx + (radius * std::cos(angle)))),
                                core::Nm(std::llround(cy + (radius * std::sin(angle))))});
    }
    return chain;
}

namespace {

bool IsShapeSound(const WallShape& shape) noexcept
{
    if (shape.widthNm.GetValue() < 0) {
        return false;
    }
    switch (shape.kind) {
    case WallShapeKind::k_Circle:
        return shape.a == shape.b;
    case WallShapeKind::k_Line:
        return true;
    case WallShapeKind::k_Box:
        return shape.box.min.x <= shape.box.max.x && shape.box.min.y <= shape.box.max.y;
    case WallShapeKind::k_Polygon:
        return shape.points.size() >= 3;
    case WallShapeKind::k_Chain:
        return shape.points.size() >= 2;
    }
    return false;
}

} // namespace

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the board's three counts, named in the header
void CheckRoutingWalls(const RoutingWalls& walls, const std::size_t layerCount, const std::size_t padCount,
                       const std::size_t netCount)
{
    const std::uint64_t allLayers =
        layerCount >= 64 ? ~std::uint64_t{0} : (std::uint64_t{1} << layerCount) - 1;
    for (const Wall& wall : walls.walls) {
        PB_ASSERT_ALWAYS(IsShapeSound(wall.shape), "CheckRoutingWalls: a shape that isn't sound");
        PB_ASSERT_ALWAYS((wall.layers & ~allLayers) == 0, "CheckRoutingWalls: a layer the board hasn't");
        PB_ASSERT_ALWAYS(!wall.net || wall.net->value < netCount, "CheckRoutingWalls: no such net");
        PB_ASSERT_ALWAYS(!wall.pad || wall.pad->value < padCount, "CheckRoutingWalls: no such pad");
        PB_ASSERT_ALWAYS(wall.clearanceNm.GetValue() >= 0, "CheckRoutingWalls: a clearance below 0");
        for (const TiedPad& tied : wall.tiedPads) {
            PB_ASSERT_ALWAYS(tied.net.value < netCount && IsShapeSound(tied.shape) &&
                                 (tied.layers & ~allLayers) == 0,
                             "CheckRoutingWalls: a tied pad that isn't sound");
        }
        PB_ASSERT_ALWAYS(wall.kind == WallKind::k_Keepout || (!wall.noTracks && !wall.noVias),
                         "CheckRoutingWalls: keepout rules on a wall that isn't a keepout");
        PB_ASSERT_ALWAYS(wall.isFromArc == (wall.shape.kind == WallShapeKind::k_Chain),
                         "CheckRoutingWalls: only an arc is a chain");
    }
}

} // namespace perfboard::model
