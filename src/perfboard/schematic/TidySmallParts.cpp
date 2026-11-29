// One small part of a block placed (M8b2-T6a-1, T2.9 A8). See TidySmallParts.hpp; the block round it is in
// TidyBlocks.cpp.

#include "perfboard/schematic/TidySmallParts.hpp"

#include "perfboard/schematic/LayoutRules.hpp"

#include <algorithm>
#include <cstdlib>
#include <format>
#include <map>
#include <utility>
#include <vector>

namespace perfboard::schematic::tidy_detail {

namespace {

// The part's pin on `net`, or empty: the first in PinsOfUnit's order, unit by unit. That pin is a leader (a
// pin stacked under it would come after it, and stacked pins share one net), so the drawing has its place.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): a reference and a net name, both named at the call.
std::string PinOnNet(const SheetInputs& inputs, const std::string& refdes, const std::string& net)
{
    const SymbolGeometry& geometry = inputs.geometries.at(refdes);
    for (const std::int32_t unit : geometry.units) {
        for (const TurnedPin& turned : PinsOfUnit(geometry, unit, SymbolTurn{})) {
            const auto found = inputs.facts->netOf.find(PinRef{refdes, turned.end->number});
            if (found != inputs.facts->netOf.end() && found->second == net) {
                return turned.end->number;
            }
        }
    }
    return {};
}

// The lane points from `fromSteps` + 1 to `toSteps`, as a footprint from the part's own origin (`origin`).
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): two lengths along one lane, named at the one call.
Footprint LanePoints(const Lane& lane, const std::int32_t fromSteps, const std::int32_t toSteps,
                     const std::string& part, const PointNm origin)
{
    Footprint points;
    for (std::int32_t step = fromSteps + 1; step <= toSteps; ++step) {
        points.points.push_back(FootPoint{Minus(Step(lane.fromNm, lane.way, step * k_gridNm), origin),
                                          lane.net, PointKind::k_Wire, part});
    }
    return points;
}

// A8: a tap whose net has only two pins in the whole design, the anchor's and its own, lies in line like a
// series part (the lead's decision of 2026-11-23). Nothing else is on the net, so a tee would join nothing.
bool IsLoneTap(const Design& design, const std::string& net)
{
    const auto found = std::ranges::find(design.nets, net, &Net::name);
    return found != design.nets.end() && found->pins.size() == 2;
}

// The coordinate of a point along a lane running `way`, and across it.
std::int64_t AlongLane(const Direction way, const PointNm point) noexcept
{
    return IsAlongX(way) ? point.xNm : point.yNm;
}
std::int64_t AcrossLane(const Direction way, const PointNm point) noexcept
{
    return IsAlongX(way) ? point.yNm : point.xNm;
}

// D2: true when the neighbouring lane of `lane` on one side (`isBefore`: above, or left for a lane along y)
// has a part in line whose body's span along the lane meets [lowNm, highNm]. The neighbouring lane: of the
// block's lanes that run the same way on that side, the nearest (the first made on a tie).
bool IsNeighbourTaken(const std::vector<Lane>& lanes, const Lane& lane, const bool isBefore,
                      const std::int64_t lowNm, const std::int64_t highNm)
{
    const std::int64_t own = AcrossLane(lane.way, lane.fromNm);
    const Lane* nearest = nullptr;
    for (const Lane& other : lanes) {
        const std::int64_t offsetNm = AcrossLane(other.way, other.fromNm) - own;
        const bool isOnSide = isBefore ? offsetNm < 0 : offsetNm > 0;
        if (other.way == lane.way && isOnSide &&
            (nearest == nullptr ||
             std::abs(offsetNm) < std::abs(AcrossLane(lane.way, nearest->fromNm) - own))) {
            nearest = &other;
        }
    }
    return nearest != nullptr && std::ranges::any_of(nearest->inLineSpans, [&](const auto& span) {
               return span.first <= highNm && lowNm <= span.second;
           });
}

// The box round a drawing's body boxes (every unit).
Box BodyOf(const PartDrawing& drawing)
{
    std::optional<Box> joined;
    for (const auto& [unit, box] : drawing.bodyBoxes) {
        joined = joined ? Joined(*joined, box) : box;
    }
    return joined.value_or(Box{});
}

} // namespace

Direction FieldRowSide(const std::vector<Lane>& lanes, const Lane& lane, const std::int64_t lowNm,
                       const std::int64_t highNm)
{
    const bool isAlongX = IsAlongX(lane.way);
    const bool isBeforeTaken = IsNeighbourTaken(lanes, lane, true, lowNm, highNm);
    const bool isAfterTaken = IsNeighbourTaken(lanes, lane, false, lowNm, highNm);
    if (isBeforeTaken && !isAfterTaken) {
        return isAlongX ? Direction::k_Down : Direction::k_Right;
    }
    return isAlongX ? Direction::k_Up : Direction::k_Left;
}

Lane* SmallPlacer::LaneOf(const PinPlace& attach)
{
    const auto found = std::ranges::find(m_block->lanes, attach.pin, &Lane::attach);
    if (found != m_block->lanes.end()) {
        return &*found;
    }
    Lane lane;
    lane.attach = attach.pin;
    lane.net = attach.net;
    lane.fromNm = attach.atNm;
    lane.way = attach.outward;
    lane.roomSteps = attach.roomSteps;
    lane.nextSteps = attach.roomSteps + k_stubSteps;
    m_block->lanes.push_back(lane);
    return &m_block->lanes.back();
}

std::optional<LanePlan> SmallPlacer::PlanOf(const SmallPart& small, const Lane& lane) const
{
    const std::string facing = PinOnNet(*m_inputs, small.refdes, lane.net);
    if (facing.empty()) {
        return std::nullopt;
    }
    const bool isLoneTap = small.role == PartRole::k_Tap && IsLoneTap(*m_inputs->design, lane.net);
    if (small.role == PartRole::k_Tap && !isLoneTap) {
        // At right angles to the lane, its far pin away from it: up or down by its up pin along x, right
        // along y.
        Direction side = Direction::k_Right;
        if (IsAlongX(lane.way)) {
            const bool isSignalUp = small.upPin && small.upPin->pin == facing;
            side = isSignalUp ? Direction::k_Down : Direction::k_Up;
        }
        return LanePlan{facing, Opposite(side), k_stubSteps};
    }
    if (small.role == PartRole::k_Series || small.role == PartRole::k_Cluster || isLoneTap) {
        return LanePlan{facing, Opposite(lane.way), 0};
    }
    return std::nullopt;
}

// A8: the wanted place on the lane, then farther out on it step by step. `wanted` becomes the wanted origin.
SmallPlacer::LaneTry SmallPlacer::PlaceOnLane(const SmallPart& small, Lane& lane, const LanePlan& plan,
                                              const SymbolTurn turn, PointNm& wanted)
{
    // D2: a part of 2 pins in line lies along its lane and shows its fields in one row, above or below it
    // (left or right): both drawings are made, and each place on the lane takes the one its neighbours ask
    // for.
    const bool isFieldRow = plan.stubSteps == 0 && m_inputs->parts.at(small.refdes)->pins.size() == 2;
    std::vector<std::optional<Direction>> sides{std::nullopt};
    if (isFieldRow) {
        sides = IsAlongX(lane.way)
                    ? std::vector<std::optional<Direction>>{Direction::k_Up, Direction::k_Down}
                    : std::vector<std::optional<Direction>>{Direction::k_Left, Direction::k_Right};
    }
    std::map<std::optional<Direction>, PartDrawing> drawings;
    for (const std::optional<Direction> side : sides) {
        auto drawn = DrawOne(*m_inputs, small.refdes, turn, {{plan.facing, plan.stubSteps}}, side);
        if (auto* refusal = std::get_if<SchErrorInfo>(&drawn)) {
            return std::move(*refusal);
        }
        drawings.emplace(side, std::get<PartDrawing>(std::move(drawn)));
    }
    const PartDrawing& first = drawings.begin()->second;
    const PinPlace* facing = LeaderOf(first, plan.facing);
    if (facing == nullptr) { // PinOnNet gives a pin the drawing has: our own bug
        return InternalFault(std::format("{} has no drawn pin {}", small.refdes, plan.facing));
    }
    const PointNm reach = Step(facing->atNm, facing->outward, plan.stubSteps * k_gridNm); // from the origin
    const Box body = BodyOf(first);
    const std::int32_t from = std::max(lane.lastSteps, lane.roomSteps);
    for (std::int32_t steps = lane.nextSteps; steps <= lane.nextSteps + k_placeScanSteps; ++steps) {
        const PointNm offset = Minus(Step(lane.fromNm, lane.way, steps * k_gridNm), reach);
        const Box placedBody = Moved(body, offset);
        const std::int64_t lowNm = AlongLane(lane.way, placedBody.minNm);
        const std::int64_t highNm = AlongLane(lane.way, placedBody.maxNm);
        PartDrawing drawing = drawings.at(
            isFieldRow ? std::optional(FieldRowSide(m_block->lanes, lane, lowNm, highNm)) : std::nullopt);
        Footprint footprint = drawing.footprint;
        footprint.Append(LanePoints(lane, from, steps - 1, small.refdes, offset));
        if (steps == lane.nextSteps) {
            wanted = offset;
        }
        if (m_block->canvas.IsFree(footprint, offset)) {
            m_block->canvas.Add(footprint, offset);
            MovePart(drawing, offset);
            lane.lastSteps = steps;
            lane.nextSteps = steps + 1;
            lane.isClosed = plan.stubSteps == 0;
            lane.joined.push_back(PinRef{small.refdes, plan.facing});
            if (plan.stubSteps == 0) {
                lane.inLineSpans.emplace_back(lowNm, highNm);
            }
            m_block->parts.push_back(std::move(drawing));
            return true;
        }
    }
    return false;
}

// The drawing put at the free place nearest to `wanted` (PlaceNear): its footprint's box there; with no free
// place, the part goes to the loose row (D5, B586) and nullopt.
std::optional<Box> SmallPlacer::PutNear(PartDrawing drawing, const PointNm wanted)
{
    const std::optional<PointNm> offset = PlaceNear(m_block->canvas, drawing.footprint, wanted);
    if (!offset) {
        m_block->loose.push_back(drawing.refdes);
        return std::nullopt;
    }
    m_block->canvas.Add(drawing.footprint, *offset);
    MovePart(drawing, *offset);
    const std::optional<Box> placed = drawing.footprint.Bounds();
    m_block->parts.push_back(std::move(drawing));
    return placed;
}

// Anywhere else, every room kept: PlaceNear from `wanted`.
std::optional<SchErrorInfo> SmallPlacer::PlaceAnywhere(const SmallPart& small, const SymbolTurn turn,
                                                       const PointNm wanted)
{
    auto drawn = DrawOne(*m_inputs, small.refdes, turn, {}, std::nullopt);
    if (auto* refusal = std::get_if<SchErrorInfo>(&drawn)) {
        return std::move(*refusal);
    }
    (void)PutNear(std::get<PartDrawing>(std::move(drawn)), wanted);
    return std::nullopt;
}

// D5 (A8, B588): a k_RailOther part beside the rail row of its rail, else beside the block's first row by
// the rail's name: wanted where its footprint starts one step right of the row and of the parts already
// beside it, its top level with theirs; then PlaceNear, as everywhere. Its rail pins get their power symbols
// as every power pin does (A13). The block has a row (the caller's test).
std::optional<SchErrorInfo> SmallPlacer::PlaceBesideRows(const SmallPart& small, const SymbolTurn turn)
{
    const auto& netOf = m_inputs->facts->netOf;
    const auto rail = small.attachPin ? netOf.find(*small.attachPin) : netOf.end();
    auto row = rail == netOf.end() ? m_block->railRows.end() : m_block->railRows.find(rail->second);
    row = row == m_block->railRows.end() ? m_block->railRows.begin() : row;
    auto drawn = DrawOne(*m_inputs, small.refdes, turn, {}, std::nullopt);
    if (auto* refusal = std::get_if<SchErrorInfo>(&drawn)) {
        return std::move(*refusal);
    }
    auto& drawing = std::get<PartDrawing>(drawn);
    const Box own = drawing.footprint.Bounds().value_or(Box{});
    const PointNm wanted{RoundUpToGrid(row->second.maxNm.xNm + k_gridNm - own.minNm.xNm),
                         RoundUpToGrid(row->second.minNm.yNm - own.minNm.yNm)};
    if (const std::optional<Box> placed = PutNear(std::move(drawing), wanted)) {
        row->second = Joined(row->second, *placed);
    }
    return std::nullopt;
}

std::optional<SchErrorInfo> SmallPlacer::Place(const SmallPart& small, const PartDrawing* attachOwner)
{
    const SymbolGeometry& geometry = m_inputs->geometries.at(small.refdes);
    const PinPlace* attach =
        attachOwner != nullptr && small.attachPin ? LeaderOf(*attachOwner, small.attachPin->pin) : nullptr;
    Lane* lane = attach != nullptr && attach->kind == PinKind::k_Room && !attach->isStaggered
                     ? LaneOf(*attach)
                     : nullptr;
    const std::optional<LanePlan> plan =
        lane != nullptr && !lane->isClosed ? PlanOf(small, *lane) : std::nullopt;
    std::optional<SymbolTurn> turn;
    if (plan) {
        turn = TurnPointing(geometry, plan->facing, plan->facingOutward);
    } else if (small.upPin) {
        turn = TurnPointing(geometry, small.upPin->pin, Direction::k_Up);
    }
    PointNm wanted{};
    if (attach != nullptr) {
        wanted = Step(attach->atNm, attach->outward, (attach->roomSteps + k_stubSteps) * k_gridNm);
    } else if (const std::optional<Box> placed = m_block->canvas.Bounds()) {
        wanted = PointNm{RoundDownToGrid(placed->maxNm.xNm) + k_gridNm, 0};
    }
    if (small.role == PartRole::k_RailOther && !m_block->railRows.empty()) {
        return PlaceBesideRows(small, turn.value_or(SymbolTurn{}));
    }
    if (plan && lane != nullptr) {
        if (turn) {
            LaneTry tried = PlaceOnLane(small, *lane, *plan, *turn, wanted);
            if (auto* refusal = std::get_if<SchErrorInfo>(&tried)) {
                return std::move(*refusal);
            }
            if (std::get<bool>(tried)) {
                return std::nullopt;
            }
        }
        ++m_block->partsOffLane; // no place on its lane, or no turn that points its pin along it
    }
    return PlaceAnywhere(small, turn.value_or(SymbolTurn{}), wanted);
}

} // namespace perfboard::schematic::tidy_detail
