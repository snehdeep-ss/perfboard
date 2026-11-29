// WiringChecks: each net's own wires, pin ends, labels and junctions. See WiringChecks.hpp.

#include "perfboard/schematic/WiringChecksDetail.hpp"

#include <algorithm>
#include <format>
#include <set>
#include <string_view>

namespace perfboard::schematic {

namespace {

std::string PointText(const PointNm point)
{
    return std::format("({}, {}) nm", point.xNm, point.yNm);
}

bool IsEndOf(const WireNm& wire, const PointNm point) noexcept
{
    return wire.aNm == point || wire.bNm == point;
}

// How a net's wires touch a point: how many end there, how many pass through it.
struct Touches
{
    std::int32_t ends = 0;
    std::int32_t passes = 0;
};

Touches TouchesOf(const SheetWiring& sheet, const std::string_view net, const PointNm point)
{
    Touches touches;
    for (const SheetWire& wire : sheet.wires) {
        if (wire.net == net && IsOnWire(wire.wire, point)) {
            ++(IsEndOf(wire.wire, point) ? touches.ends : touches.passes);
        }
    }
    return touches;
}

// A pin end: no wire of its net passes over it, and at most one ends on it (two on a PWR_FLAG's pin).
void CheckOwnPins(const SheetWiring& sheet, std::vector<WiringFinding>& findings)
{
    for (const SheetPin& pin : sheet.pins) {
        if (pin.net.empty()) {
            continue;
        }
        const Touches touches = TouchesOf(sheet, pin.net, pin.endNm);
        const std::string what =
            std::format("pin {}.{} of {} at {}", pin.symbol, pin.pin, pin.net, PointText(pin.endNm));
        if (touches.passes > 0) {
            findings.push_back(
                {"over_own_pin", std::format("a wire of its net passes over {}", what), {pin.net}});
        }
        if (touches.ends > (pin.kind == SheetPinKind::k_PwrFlag ? 2 : 1)) {
            findings.push_back({"pin_end_joined",
                                std::format("{} wires of its net end on {}", touches.ends, what),
                                {pin.net}});
        }
    }
}

// Something else of the wire's net at its end: another wire, a pin, a label or a junction.
bool IsJoinedAt(const SheetWiring& sheet, const SheetWire& wire, const PointNm end)
{
    for (const SheetWire& other : sheet.wires) {
        if (&other != &wire && other.net == wire.net && IsOnWire(other.wire, end)) {
            return true;
        }
    }
    const auto isHere = [&wire, end](const auto& item) {
        if constexpr (requires { item.endNm; }) {
            return item.net == wire.net && item.endNm == end;
        } else {
            return item.net == wire.net && item.atNm == end;
        }
    };
    return std::ranges::any_of(sheet.pins, isHere) || std::ranges::any_of(sheet.labels, isHere) ||
           std::ranges::any_of(sheet.junctions, isHere);
}

void CheckEnds(const SheetWiring& sheet, std::vector<WiringFinding>& findings)
{
    for (const SheetWire& wire : sheet.wires) {
        for (const PointNm end : {wire.wire.aNm, wire.wire.bNm}) {
            if (!IsJoinedAt(sheet, wire, end)) {
                findings.push_back(
                    {"dangling_end",
                     std::format("a wire of {} ends at {} and joins nothing there", wire.net, PointText(end)),
                     {wire.net}});
            }
        }
    }
    for (const SheetLabel& label : sheet.labels) {
        const Touches touches = TouchesOf(sheet, label.net, label.atNm);
        if (touches.ends != 1 || touches.passes != 0) {
            findings.push_back({"label_not_on_one_end",
                                std::format("the label of {} at {} is where {} of its wires end and {} pass",
                                            label.net, PointText(label.atNm), touches.ends, touches.passes),
                                {label.net}});
        }
    }
}

// The nets with an item at a point (for the words of a junction finding).
std::vector<std::string> NetsAt(const SheetWiring& sheet, const PointNm point)
{
    std::set<std::string> nets;
    for (const SheetWire& wire : sheet.wires) {
        if (IsOnWire(wire.wire, point)) {
            nets.insert(wire.net);
        }
    }
    for (const SheetPin& pin : sheet.pins) {
        if (pin.endNm == point && !pin.net.empty()) {
            nets.insert(pin.net);
        }
    }
    for (const SheetJunction& junction : sheet.junctions) {
        if (junction.atNm == point) {
            nets.insert(junction.net);
        }
    }
    return {nets.begin(), nets.end()};
}

// A junction at every point of 3 or more exits (KiCad's count, K4) and at no other; never 4 exits.
void CheckJunctions(const SheetWiring& sheet, const ExitItems& exits, std::vector<WiringFinding>& findings)
{
    std::set<PointNm> points;
    for (const SheetWire& wire : sheet.wires) {
        points.insert(wire.wire.aNm);
        points.insert(wire.wire.bNm);
    }
    for (const SheetPin& pin : sheet.pins) {
        points.insert(pin.endNm);
    }
    for (const SheetLabel& label : sheet.labels) {
        points.insert(label.atNm);
    }
    for (const SheetJunction& junction : sheet.junctions) {
        points.insert(junction.atNm);
    }
    for (const PointNm point : points) {
        const std::int32_t count = CountExits(exits, point);
        const bool hasJunction = std::ranges::find(exits.junctions, point) != exits.junctions.end();
        if (count >= 3 && !hasJunction) {
            findings.push_back(
                {"junction_missing",
                 std::format("{} exits meet at {} and no junction is there", count, PointText(point)),
                 NetsAt(sheet, point)});
        }
        if (count < 3 && hasJunction) {
            findings.push_back({"junction_extra",
                                std::format("a junction at {} where {} exits meet", PointText(point), count),
                                NetsAt(sheet, point)});
        }
        if (count >= 4) {
            findings.push_back({"four_exits", std::format("{} exits meet at {}", count, PointText(point)),
                                NetsAt(sheet, point)});
        }
    }
}

} // namespace

void CheckOwnNet(const SheetWiring& sheet, const ExitItems& exits, std::vector<WiringFinding>& findings)
{
    CheckOwnPins(sheet, findings);
    CheckEnds(sheet, findings);
    CheckJunctions(sheet, exits, findings);
}

} // namespace perfboard::schematic
