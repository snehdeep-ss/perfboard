// The places T2.11 rule 5b (M8b2-T8b) may give a changed net's label, and the quick look at one on the
// router's grid. See TidyStepRoom.hpp.

#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/TidyShapes.hpp"
#include "perfboard/schematic/TidyStepRoom.hpp"

#include <algorithm>
#include <optional>

namespace perfboard::schematic::tidy_detail {

PointNm EntryOf(const LabelSpot& spot)
{
    return Step(spot.atNm, Opposite(spot.runs), k_gridNm);
}

std::vector<LabelSpot> StaggerSpots(const PinPlace& pin)
{
    std::vector<LabelSpot> spots;
    const Direction aside = TurnDirection(pin.outward, SymbolTurn{1, false});
    for (std::int32_t out = k_stubSteps + 1; out <= k_stubSteps + k_placeScanSteps; ++out) {
        for (std::int32_t rows = 0; rows <= k_labelStaggerRows; ++rows) {
            for (const std::int32_t sign : {-1, 1}) {
                if (rows == 0 && (sign > 0 || out == k_stubSteps + 1)) {
                    continue; // once on the lane; and never where the wire would turn in on the pin's stub
                }
                const PointNm along = Step(pin.atNm, pin.outward, out * k_gridNm);
                spots.push_back({Step(along, aside, std::int64_t{sign} * rows * k_gridNm), pin.outward});
            }
        }
    }
    return spots;
}

bool IsWhereTheSearchStarts(const PinPlace& pin, const PointNm point)
{
    for (std::int32_t step = 0; step <= k_stubSteps + 1; ++step) {
        if (Step(pin.atNm, pin.outward, step * k_gridNm) == point) {
            return true;
        }
    }
    return false;
}

std::vector<LabelSpot> NearSpots(const PinPlace& pin, const bool isOutward)
{
    std::vector<Direction> ways; // along x either way, and outward (for a pin that points along y)
    for (const Direction runs : {Direction::k_Left, Direction::k_Right, pin.outward}) {
        if ((runs == pin.outward) == isOutward && std::ranges::find(ways, runs) == ways.end()) {
            ways.push_back(runs);
        }
    }
    std::vector<LabelSpot> spots;
    const std::int64_t reach = std::int64_t{k_labelFreePlaceSteps} * k_gridNm;
    for (std::int64_t dy = -reach; dy <= reach; dy += k_gridNm) {
        for (std::int64_t dx = -reach; dx <= reach; dx += k_gridNm) {
            for (const Direction runs : ways) {
                const LabelSpot spot{PointNm{pin.atNm.xNm + dx, pin.atNm.yNm + dy}, runs};
                if (!IsWhereTheSearchStarts(pin, spot.atNm) && !IsWhereTheSearchStarts(pin, EntryOf(spot))) {
                    spots.push_back(spot);
                }
            }
        }
    }
    return spots;
}

bool CoversOwnPin(const PinPlace& pin, const DrawnItem& label, const LabelSpot& spot)
{
    const Box box = LabelBoxNm(label.kind == DrawnKind::k_GlobalLabel, label.text, spot.atNm, spot.runs);
    for (std::int32_t step = 0; step <= k_stubSteps; ++step) {
        if (Holds(box, Step(pin.atNm, pin.outward, step * k_gridNm))) {
            return true;
        }
    }
    return false;
}

// The grid's walls are rounded out to the grid (a field's box), so a box over one is left to the canvas,
// which looks at every box as it is.
bool GridAllows(const RoutingGrid& grid, const PageSize size, const std::int32_t netId,
                const DrawnItem& label, const LabelSpot& spot)
{
    return GridAllowsBox(
        grid, size, netId, spot,
        LabelBoxNm(label.kind == DrawnKind::k_GlobalLabel, label.text, spot.atNm, spot.runs));
}

bool GridAllowsBox(const RoutingGrid& grid, const PageSize size, const std::int32_t netId,
                   const LabelSpot& spot, const Box& box)
{
    const auto isOther = [netId](const std::int32_t net) { return net != k_gridNoNet && net != netId; };
    const auto isClearOfNets = [&](const std::int32_t index) {
        return !isOther(grid.ConnectionNet(index)) && !isOther(grid.LabelNet(index)) &&
               !isOther(grid.WireAlongX(index)) && !isOther(grid.WireAlongY(index));
    };
    for (const PointNm point : {spot.atNm, EntryOf(spot)}) {
        const std::optional<std::int32_t> index = grid.IndexOf(point);
        if (!index || grid.IsWall(*index) || !isClearOfNets(*index) || isOther(grid.RoomNet(*index))) {
            return false;
        }
    }
    const PointNm areaMax = AreaOf(size).MaxNm();
    if (box.minNm.xNm < k_pageAreaMinNm.xNm || box.minNm.yNm < k_pageAreaMinNm.yNm ||
        box.maxNm.xNm > areaMax.xNm || box.maxNm.yNm > areaMax.yNm) {
        return false; // H2: an item's box stays inside the drawing area
    }
    const Box points = RoundedOut(box);
    for (std::int64_t yNm = points.minNm.yNm; yNm <= points.maxNm.yNm; yNm += k_gridNm) {
        for (std::int64_t xNm = points.minNm.xNm; xNm <= points.maxNm.xNm; xNm += k_gridNm) {
            if (!Holds(box, PointNm{xNm, yNm})) {
                continue;
            }
            const std::optional<std::int32_t> index = grid.IndexOf(PointNm{xNm, yNm});
            if (!index || !isClearOfNets(*index)) {
                return false;
            }
        }
    }
    return true;
}

} // namespace perfboard::schematic::tidy_detail
