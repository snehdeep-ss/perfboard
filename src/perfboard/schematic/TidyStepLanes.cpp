// The step-by-step drawing's lanes and joins (M8b2-T7, T2.11 T7 rule 5): which pins of the old parts a
// rule-made wire met before (joined pins, B571), and the lanes of the changed nets found again from the
// drawing before by A14's geometry. See TidyStep.hpp (FindJoins); split from TidyStepLive.cpp for its length.

#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/TidyLayout.hpp"
#include "perfboard/schematic/TidyStep.hpp"
#include "perfboard/schematic/WireTree.hpp"

#include <algorithm>
#include <cstdint>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace perfboard::schematic::tidy_detail {

namespace {

// Where the lane of an attach pin of the drawing before reached a joined pin (A14).
struct LaneReach
{
    PinRef attach;
    PointNm fromNm;
    Direction way = Direction::k_Left;
    std::int32_t steps = 0;     // along the lane, to the joined pin's end or its stub's
    std::int32_t stubSteps = 0; // 0: the lane wire ends on the joined pin (in line); else a tap's stub
};

// Every grid point on the wires of each net of the page before.
std::map<std::string, std::set<PointNm>> CoveredPoints(const SchematicLayout& before,
                                                       const std::string& sheet)
{
    std::map<std::string, std::set<PointNm>> covered;
    for (const DrawnItem& item : before.items) {
        if (item.sheet != sheet || item.kind != DrawnKind::k_Wire) {
            continue;
        }
        std::set<PointNm>& points = covered[item.text];
        const PointNm a = YxLess(item.aNm, item.bNm) ? item.aNm : item.bNm;
        const PointNm b = YxLess(item.aNm, item.bNm) ? item.bNm : item.aNm;
        for (PointNm at = a;;
             at = Step(at, a.xNm == b.xNm ? Direction::k_Down : Direction::k_Right, k_gridNm)) {
            points.insert(at);
            if (at == b) {
                break;
            }
        }
    }
    return covered;
}

// Every point from `from` along `way` for `steps` steps (both ends) is on a wire of the net.
bool IsCovered(const std::set<PointNm>& covered, const PointNm from, const Direction way,
               const std::int32_t steps)
{
    for (std::int32_t step = 0; step <= steps; ++step) {
        if (!covered.contains(Step(from, way, step * k_gridNm))) {
            return false;
        }
    }
    return true;
}

// The steps from `from` along `way` to `to`, when `to` lies straight ahead (1 or more); else 0.
std::int32_t StepsAhead(const PointNm from, const Direction way, const PointNm to) noexcept
{
    const std::int64_t dx = to.xNm - from.xNm;
    const std::int64_t dy = to.yNm - from.yNm;
    std::int64_t ahead = 0;
    switch (way) {
    case Direction::k_Right:
        ahead = dy == 0 ? dx : 0;
        break;
    case Direction::k_Left:
        ahead = dy == 0 ? -dx : 0;
        break;
    case Direction::k_Down:
        ahead = dx == 0 ? dy : 0;
        break;
    case Direction::k_Up:
        ahead = dx == 0 ? -dy : 0;
        break;
    }
    return ahead > 0 && ahead % k_gridNm == 0 ? static_cast<std::int32_t>(ahead / k_gridNm) : 0;
}

// A14 again: the attach pin whose lane reached `pin` in the drawing before (in line on it, or with a tap's
// stub to it), the nearest first; nullopt when no lane did.
std::optional<LaneReach> FindLane(const OldPin& pin, const std::vector<OldPin>& pins,
                                  const std::set<std::string>& gone, const std::set<PointNm>& covered)
{
    for (const std::int32_t stub : {0, k_stubSteps}) {
        if (stub > 0 && !IsCovered(covered, pin.atNm, pin.outward, stub)) {
            continue;
        }
        const PointNm reach = Step(pin.atNm, pin.outward, stub * k_gridNm);
        std::optional<LaneReach> nearest;
        std::int32_t nearestSteps = std::numeric_limits<std::int32_t>::max();
        for (const OldPin& attach : pins) {
            if (attach.pin.refdes == pin.pin.refdes || !attach.hasRoom || attach.netBefore != pin.netBefore ||
                gone.contains(attach.pin.refdes)) {
                continue;
            }
            const std::int32_t steps = StepsAhead(attach.atNm, attach.outward, reach);
            const bool isInLine = stub > 0 || pin.outward == Opposite(attach.outward);
            if (steps > 0 && isInLine && steps < nearestSteps &&
                IsCovered(covered, attach.atNm, attach.outward, steps)) {
                nearest = LaneReach{attach.pin, attach.atNm, attach.outward, steps, stub};
                nearestSteps = steps;
            }
        }
        if (nearest) {
            return nearest;
        }
    }
    return std::nullopt;
}

// The pins of the page that had a power symbol of their own (A13) in the drawing before.
std::set<PinRef> PinsWithPowerSymbols(const SchematicLayout& before, const std::string& sheet)
{
    std::set<PinRef> pins;
    for (const DrawnItem& item : before.items) {
        if (item.kind == DrawnKind::k_PowerSymbol && item.sheet == sheet && !item.owner.empty()) {
            pins.insert(PinRef{item.owner, item.pin});
        }
    }
    return pins;
}

// One joined signal pin of a net drawn again, in line still (its attach pin there, on its net): on its lane.
void JoinToLane(const LaneReach& reach, const OldPin& pin, const std::string& net, Joins& joins)
{
    joins.joined[pin.pin.refdes][pin.pin.pin] = reach.stubSteps;
    Lane& lane = joins.lanes[reach.attach];
    lane.attach = reach.attach;
    lane.net = net;
    lane.fromNm = reach.fromNm;
    lane.way = reach.way;
    lane.lastSteps = std::max(lane.lastSteps, reach.steps);
    lane.nextSteps = lane.lastSteps + 1;
    lane.isClosed = lane.isClosed || reach.stubSteps == 0;
    lane.joined.push_back(pin.pin);
}

// A signal pin with no room that a wire met before: joined (as it was, for a net kept; for a net drawn again
// only while its attach pin is still there on its net, and then on its lane again).
void JoinSignalPin(const SheetInputs& inputs, const OldPin& pin, const bool isRedrawn,
                   const std::optional<LaneReach>& reach, Joins& joins)
{
    if (!isRedrawn) {
        joins.joined[pin.pin.refdes][pin.pin.pin] = reach.has_value() ? reach.value().stubSteps : 0;
        return;
    }
    const auto after = inputs.facts->netOf.find(pin.pin);
    if (!reach.has_value() || after == inputs.facts->netOf.end() ||
        inputs.facts->powerNets.contains(after->second)) {
        return;
    }
    const auto attachAfter = inputs.facts->netOf.find(reach.value().attach);
    if (attachAfter != inputs.facts->netOf.end() && attachAfter->second == after->second) {
        JoinToLane(reach.value(), pin, after->second, joins);
    }
}

} // namespace

Joins FindJoins(const SheetInputs& inputs, const StepInputs& step, const std::vector<OldPin>& pins,
                const std::set<PinRef>& givenBack)
{
    const std::map<std::string, std::set<PointNm>> covered = CoveredPoints(*step.before, inputs.sheet);
    std::set<std::string> gone; // parts drawn before that are not on the page now
    for (const PartPlacement& placed : step.before->parts) {
        if (placed.sheet == inputs.sheet &&
            (!inputs.parts.contains(placed.refdes) || step.newParts.contains(placed.refdes))) {
            gone.insert(placed.refdes);
        }
    }
    const std::set<PinRef> powered = PinsWithPowerSymbols(*step.before, inputs.sheet);
    Joins joins;
    for (const OldPin& pin : pins) {
        const auto covers = covered.find(pin.netBefore);
        if (pin.netBefore.empty() || covers == covered.end() || !covers->second.contains(pin.atNm)) {
            continue; // no wire met it before
        }
        const bool isRedrawn = step.changes->redrawnBefore.contains(pin.netBefore);
        if (step.factsBefore->powerNets.contains(pin.netBefore)) {
            if (!isRedrawn && !powered.contains(pin.pin) && !givenBack.contains(pin.pin)) {
                joins.joined[pin.pin.refdes][pin.pin.pin] = k_stubSteps; // a rail row's part (A9)
            }
            continue;
        }
        if (!pin.hasRoom) {
            JoinSignalPin(inputs, pin, isRedrawn, FindLane(pin, pins, gone, covers->second), joins);
        }
    }
    return joins;
}

} // namespace perfboard::schematic::tidy_detail
