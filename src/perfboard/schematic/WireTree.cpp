// WireTree: KiCad's count of exits, the canonical form of a net's wires, and pruning. See WireTree.hpp.

#include "perfboard/schematic/WireTree.hpp"

#include "perfboard/core/EngineException.hpp"

#include <algorithm>
#include <bit>
#include <cstdlib>
#include <format>
#include <functional>
#include <map>
#include <numeric>
#include <set>

namespace perfboard::schematic {

bool YxLess(const PointNm first, const PointNm second) noexcept
{
    return first.yNm != second.yNm ? first.yNm < second.yNm : first.xNm < second.xNm;
}

WireNm Normalized(const WireNm wire) noexcept
{
    return YxLess(wire.bNm, wire.aNm) ? WireNm{wire.bNm, wire.aNm} : wire;
}

bool WireYxLess(const WireNm& first, const WireNm& second) noexcept
{
    const WireNm a = Normalized(first);
    const WireNm b = Normalized(second);
    if (a.aNm != b.aNm) {
        return YxLess(a.aNm, b.aNm);
    }
    return YxLess(a.bNm, b.bNm);
}

bool IsStraight(const WireNm& wire) noexcept
{
    return wire.aNm != wire.bNm && (wire.aNm.xNm == wire.bNm.xNm || wire.aNm.yNm == wire.bNm.yNm);
}

void RequireGridWire(const WireNm& wire)
{
    if (!IsStraight(wire) || !IsOnGrid(wire.aNm) || !IsOnGrid(wire.bNm)) {
        throw core::EngineException(core::ErrorCode::k_Internal,
                                    std::format("a wire from ({}, {}) nm to ({}, {}) nm is not along x or y "
                                                "on the 1.27 mm grid with a length",
                                                wire.aNm.xNm, wire.aNm.yNm, wire.bNm.xNm, wire.bNm.yNm));
    }
}

bool IsOnWire(const WireNm& wire, const PointNm point) noexcept
{
    const std::int64_t dx = wire.bNm.xNm - wire.aNm.xNm;
    const std::int64_t dy = wire.bNm.yNm - wire.aNm.yNm;
    const std::int64_t px = point.xNm - wire.aNm.xNm;
    const std::int64_t py = point.yNm - wire.aNm.yNm;
    // In line (the cross product is 0; page coordinates are far below 2^31, so the products fit) and between
    // the two ends.
    if (dx * py != dy * px) {
        return false;
    }
    return std::min(wire.aNm.xNm, wire.bNm.xNm) <= point.xNm &&
           point.xNm <= std::max(wire.aNm.xNm, wire.bNm.xNm) &&
           std::min(wire.aNm.yNm, wire.bNm.yNm) <= point.yNm &&
           point.yNm <= std::max(wire.aNm.yNm, wire.bNm.yNm);
}

namespace {

// ---- KiCad's count (K4) ----

// The way a wire leaves a point, as its direction cut down to the smallest whole numbers ((1, 0) to the
// right).
struct Way
{
    std::int64_t dx = 0;
    std::int64_t dy = 0;

    auto operator<=>(const Way&) const = default;
};

Way WayTo(const PointNm from, const PointNm to) noexcept
{
    const std::int64_t dx = to.xNm - from.xNm;
    const std::int64_t dy = to.yNm - from.yNm;
    const std::int64_t divisor = std::gcd(std::abs(dx), std::abs(dy));
    return {dx / divisor, dy / divisor};
}

Way Reverse(const Way way) noexcept
{
    return {-way.dx, -way.dy};
}

// The line a way lies on, with one fixed sign: wires on one line through a point share it.
Way AxisOf(const Way way) noexcept
{
    return way.dx < 0 || (way.dx == 0 && way.dy < 0) ? Reverse(way) : way;
}

// A wire that touches the point: the ways it leaves it (one for an end, two for a wire passing through).
struct Touch
{
    Way axis;
    bool reachesPlus = false;  // it goes on from the point in the axis's own way
    bool reachesMinus = false; // ... and in the reverse way
};

std::vector<Touch> TouchesAt(const std::vector<WireNm>& wires, const PointNm point)
{
    std::vector<Touch> touches;
    for (const WireNm& wire : wires) {
        if (wire.aNm == wire.bNm || !IsOnWire(wire, point)) {
            continue;
        }
        Touch touch;
        touch.axis = AxisOf(WayTo(wire.aNm, wire.bNm));
        for (const PointNm end : {wire.aNm, wire.bNm}) {
            if (end != point) {
                (WayTo(point, end) == touch.axis ? touch.reachesPlus : touch.reachesMinus) = true;
            }
        }
        touches.push_back(touch);
    }
    return touches;
}

// KiCad merges wires that lie in one line through the point before it counts (MergeOverlap): every wire on
// one axis touches the point, so they all become one wire reaching as far as the farthest of them each way.
std::vector<Touch> MergedByAxis(const std::vector<Touch>& touches)
{
    std::map<Way, Touch> byAxis;
    for (const Touch& touch : touches) {
        Touch& merged = byAxis[touch.axis];
        merged.axis = touch.axis;
        merged.reachesPlus = merged.reachesPlus || touch.reachesPlus;
        merged.reachesMinus = merged.reachesMinus || touch.reachesMinus;
    }
    std::vector<Touch> merged;
    merged.reserve(byAxis.size());
    for (const auto& entry : byAxis) {
        merged.push_back(entry.second);
    }
    return merged;
}

bool IsEnd(const Touch& touch) noexcept
{
    return touch.reachesPlus != touch.reachesMinus;
}

Way EndWay(const Touch& touch) noexcept
{
    return touch.reachesPlus ? touch.axis : Reverse(touch.axis);
}

} // namespace

std::int32_t CountExits(const ExitItems& items, const PointNm point)
{
    std::set<std::string> symbols;
    for (const ExitPin& pin : items.pins) {
        if (pin.atNm == point) {
            symbols.insert(pin.symbol);
        }
    }
    const bool hasLabel = std::ranges::find(items.labels, point) != items.labels.end();
    const bool hasDot = std::ranges::find(items.junctions, point) != items.junctions.end();
    std::vector<Touch> touches = TouchesAt(items.wires, point);
    std::set<Way> endWaysBefore;
    for (const Touch& touch : touches) {
        if (IsEnd(touch)) {
            endWaysBefore.insert(EndWay(touch));
        }
    }
    // No merge with a junction dot there, or with 3 or more wire ends already leaving different ways.
    if (!hasDot && endWaysBefore.size() < 3) {
        touches = MergedByAxis(touches);
    }
    const bool hasEnd = std::ranges::any_of(touches, IsEnd);
    const bool isBroken = hasEnd || !symbols.empty() || hasLabel;
    std::set<Way> ways;
    for (const Touch& touch : touches) {
        if (IsEnd(touch)) {
            ways.insert(EndWay(touch));
        } else if (isBroken) {
            ways.insert(touch.axis);
            ways.insert(Reverse(touch.axis));
        }
    }
    return static_cast<std::int32_t>(ways.size() + symbols.size());
}

namespace {

// ---- The net's wires as grid steps ----

// Each grid step of a net, once: a step along x keyed by its left point, a step along y by its upper point.
struct Steps
{
    std::set<PointNm> alongX;
    std::set<PointNm> alongY;
};

// One grid step from a point.
PointNm StepOf(const PointNm point, const Direction way) noexcept
{
    return Step(point, way, k_gridNm);
}

Steps StepsOf(const std::vector<WireNm>& wires)
{
    Steps steps;
    for (const WireNm& given : wires) {
        RequireGridWire(given);
        const WireNm wire = Normalized(given);
        const bool isAlongX = wire.aNm.yNm == wire.bNm.yNm;
        std::set<PointNm>& into = isAlongX ? steps.alongX : steps.alongY;
        const Direction forward = isAlongX ? Direction::k_Right : Direction::k_Down;
        for (PointNm at = wire.aNm; at != wire.bNm; at = StepOf(at, forward)) {
            into.insert(at);
        }
    }
    return steps;
}

// The ways the net's steps leave a point: one bit per Direction.
std::uint32_t WaysAt(const Steps& steps, const PointNm point)
{
    std::uint32_t ways = 0;
    const auto set = [&ways](const Direction direction) {
        ways |= 1U << static_cast<std::uint32_t>(direction);
    };
    if (steps.alongX.contains(point)) {
        set(Direction::k_Right);
    }
    if (steps.alongX.contains(StepOf(point, Direction::k_Left))) {
        set(Direction::k_Left);
    }
    if (steps.alongY.contains(point)) {
        set(Direction::k_Down);
    }
    if (steps.alongY.contains(StepOf(point, Direction::k_Up))) {
        set(Direction::k_Up);
    }
    return ways;
}

// The longest runs of steps, one direction at a time; a run goes on through a point only when `isCut` says
// no.
void AddRuns(const std::set<PointNm>& steps, const bool isAlongX, const std::function<bool(PointNm)>& isCut,
             std::vector<WireNm>& runs)
{
    const Direction forward = isAlongX ? Direction::k_Right : Direction::k_Down;
    const Direction back = isAlongX ? Direction::k_Left : Direction::k_Up;
    for (const PointNm start : steps) {
        if (steps.contains(StepOf(start, back)) && !isCut(start)) {
            continue; // the run that holds this step began before it
        }
        PointNm end = StepOf(start, forward);
        while (steps.contains(end) && !isCut(end)) {
            end = StepOf(end, forward);
        }
        runs.push_back({start, end});
    }
}

std::vector<WireNm> RunsOf(const Steps& steps, const std::function<bool(PointNm)>& isCut)
{
    std::vector<WireNm> runs;
    AddRuns(steps.alongX, true, isCut, runs);
    AddRuns(steps.alongY, false, isCut, runs);
    std::ranges::sort(runs, WireYxLess);
    return runs;
}

} // namespace

NetWires CanonicalWires(const std::vector<WireNm>& wires, const std::vector<ExitPin>& pins)
{
    const Steps steps = StepsOf(wires);
    std::map<PointNm, std::set<std::string>> symbolsAt;
    for (const ExitPin& pin : pins) {
        symbolsAt[pin.atNm].insert(pin.symbol);
    }
    const auto isCut = [&steps, &symbolsAt](const PointNm point) {
        const auto found = symbolsAt.find(point);
        const std::size_t symbols = found == symbolsAt.end() ? 0 : found->second.size();
        return static_cast<std::size_t>(std::popcount(WaysAt(steps, point))) + symbols >= 3;
    };
    NetWires result;
    result.wires = RunsOf(steps, isCut);
    std::set<PointNm> candidates;
    for (const WireNm& run : result.wires) {
        candidates.insert(run.aNm);
        candidates.insert(run.bNm);
    }
    for (const auto& entry : symbolsAt) {
        candidates.insert(entry.first);
    }
    for (const PointNm point : candidates) {
        if (isCut(point)) {
            result.junctions.push_back(point);
        }
    }
    std::ranges::sort(result.junctions, YxLess);
    return result;
}

std::vector<WireNm> PruneWires(const std::vector<WireNm>& wires, const std::vector<PointNm>& keep)
{
    Steps steps = StepsOf(wires);
    const std::set<PointNm> kept(keep.begin(), keep.end());
    std::map<PointNm, std::int32_t> degree;
    for (const PointNm at : steps.alongX) {
        ++degree[at];
        ++degree[StepOf(at, Direction::k_Right)];
    }
    for (const PointNm at : steps.alongY) {
        ++degree[at];
        ++degree[StepOf(at, Direction::k_Down)];
    }
    std::vector<PointNm> loose;
    for (const auto& [point, count] : degree) {
        if (count == 1 && !kept.contains(point)) {
            loose.push_back(point);
        }
    }
    while (!loose.empty()) {
        const PointNm point = loose.back();
        loose.pop_back();
        if (degree[point] != 1) {
            continue;
        }
        // Its one step: find it, take it off, and look at the point at its other end.
        PointNm other = point;
        if (steps.alongX.erase(point) == 1) {
            other = StepOf(point, Direction::k_Right);
        } else if (steps.alongX.erase(StepOf(point, Direction::k_Left)) == 1) {
            other = StepOf(point, Direction::k_Left);
        } else if (steps.alongY.erase(point) == 1) {
            other = StepOf(point, Direction::k_Down);
        } else if (steps.alongY.erase(StepOf(point, Direction::k_Up)) == 1) {
            other = StepOf(point, Direction::k_Up);
        }
        --degree[point];
        if (--degree[other] == 1 && !kept.contains(other)) {
            loose.push_back(other);
        }
    }
    return RunsOf(steps, [](PointNm) { return false; });
}

} // namespace perfboard::schematic
