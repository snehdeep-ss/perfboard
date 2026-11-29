// WiringChecks: the checks of a drawn page's wires, labels, junctions and rooms. See WiringChecks.hpp.

#include "perfboard/schematic/WiringChecks.hpp"

#include "perfboard/schematic/WiringChecksDetail.hpp"

#include <algorithm>
#include <cstddef>
#include <format>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <utility>

namespace perfboard::schematic {

namespace wiring_detail {

std::string PointText(const PointNm point)
{
    return std::format("({}, {}) nm", point.xNm, point.yNm);
}

std::string WireText(const SheetWire& wire)
{
    return std::format("the wire of {} from {} to {}", wire.net, PointText(wire.wire.aNm),
                       PointText(wire.wire.bNm));
}

std::string NetKey(const SheetPin& pin)
{
    return pin.net.empty() ? std::format("(open pin {}.{})", pin.symbol, pin.pin) : pin.net;
}

std::string NetKey(const SheetRoom& room)
{
    return room.net.empty() ? std::format("(open pin {})", room.pin) : room.net;
}

void Add(Context& context, const std::string_view kind, std::string text, std::vector<std::string> nets,
         std::vector<FindingLabel> labels)
{
    std::ranges::sort(nets);
    nets.erase(std::unique(nets.begin(), nets.end()), nets.end());
    std::ranges::sort(labels);
    labels.erase(std::unique(labels.begin(), labels.end()), labels.end());
    context.findings->push_back({std::string(kind), std::move(text), std::move(nets), std::move(labels)});
}

void ForEachGridPoint(const WireNm& wire, const std::function<void(PointNm)>& visit)
{
    if (!IsStraight(wire) || !IsOnGrid(wire.aNm) || !IsOnGrid(wire.bNm)) {
        return;
    }
    Direction way = wire.bNm.xNm > wire.aNm.xNm ? Direction::k_Right : Direction::k_Left;
    if (wire.aNm.xNm == wire.bNm.xNm) {
        way = wire.bNm.yNm > wire.aNm.yNm ? Direction::k_Down : Direction::k_Up;
    }
    for (PointNm at = wire.aNm;; at = Step(at, way, k_gridNm)) {
        visit(at);
        if (at == wire.bNm) {
            break;
        }
    }
}

bool IsEndOf(const WireNm& wire, const PointNm point) noexcept
{
    return wire.aNm == point || wire.bNm == point;
}

} // namespace wiring_detail

namespace {

using namespace wiring_detail; // NOLINT(google-build-using-namespace): this file's own helpers

// ---- H2: the grid, the area, the wires' form ----

void CheckPoint(Context& context, const PointNm point, const std::string_view what, const std::string& net)
{
    if (!IsOnGrid(point)) {
        Add(context, "off_grid", std::format("{} at {} is off the 1.27 mm grid", what, PointText(point)),
            {net});
    }
    if (!AreaOf(context.sheet->page).Holds(point)) {
        Add(context, "outside_area",
            std::format("{} at {} is outside the page's area ({})", what, PointText(point),
                        ToString(context.sheet->page)),
            {net});
    }
}

void CheckPoints(Context& context)
{
    for (const SheetWire& wire : context.sheet->wires) {
        CheckPoint(context, wire.wire.aNm, WireText(wire), wire.net);
        CheckPoint(context, wire.wire.bNm, WireText(wire), wire.net);
        if (wire.wire.aNm == wire.wire.bNm) {
            Add(context, "zero_length", std::format("{} has length 0", WireText(wire)), {wire.net});
        } else if (!IsStraight(wire.wire)) {
            Add(context, "not_straight", std::format("{} runs along neither x nor y", WireText(wire)),
                {wire.net});
        }
    }
    for (const SheetJunction& junction : context.sheet->junctions) {
        CheckPoint(context, junction.atNm, std::format("the junction of {}", junction.net), junction.net);
    }
    for (const SheetLabel& label : context.sheet->labels) {
        CheckPoint(context, label.atNm, std::format("the label of {}", label.net), label.net);
    }
    for (const SheetPin& pin : context.sheet->pins) {
        CheckPoint(context, pin.endNm, std::format("pin {}.{}", pin.symbol, pin.pin), NetKey(pin));
    }
}

// ---- H3: no joint with another net ----

void CheckJoins(Context& context)
{
    for (const auto& [point, nets] : context.connections) {
        if (nets.size() > 1) {
            Add(context, "joins_other_net",
                std::format("connection points of {} nets meet at {}", nets.size(), PointText(point)),
                {nets.begin(), nets.end()});
        }
    }
    for (const SheetWire& wire : context.sheet->wires) {
        ForEachGridPoint(wire.wire, [&context, &wire](const PointNm at) {
            const auto found = context.connections.find(at);
            if (found == context.connections.end()) {
                return;
            }
            for (const std::string& other : found->second) {
                if (other != wire.net) {
                    Add(context, "touches_other_net",
                        std::format("{} touches a connection point of {} at {}", WireText(wire), other,
                                    PointText(at)),
                        {wire.net, other});
                }
            }
        });
    }
}

// The length two wires in one line share (0 when they only touch, -1 when they are apart or not in one line).
std::int64_t SharedLength(const WireNm& first, const WireNm& second) noexcept
{
    const WireNm a = Normalized(first);
    const WireNm b = Normalized(second);
    const bool isAlongX = a.aNm.yNm == a.bNm.yNm;
    if (isAlongX != (b.aNm.yNm == b.bNm.yNm)) {
        return -1;
    }
    if (isAlongX ? a.aNm.yNm != b.aNm.yNm : a.aNm.xNm != b.aNm.xNm) {
        return -1;
    }
    const std::int64_t from = isAlongX ? std::max(a.aNm.xNm, b.aNm.xNm) : std::max(a.aNm.yNm, b.aNm.yNm);
    const std::int64_t to = isAlongX ? std::min(a.bNm.xNm, b.bNm.xNm) : std::min(a.bNm.yNm, b.bNm.yNm);
    return to < from ? -1 : to - from;
}

// One pair of wires in one line: sharing a length, or (one net's) touching end to end where KiCad would merge
// them (K7).
void CheckLinePair(Context& context, const SheetWire& first, const SheetWire& second)
{
    if (!IsStraight(first.wire) || !IsStraight(second.wire)) {
        return;
    }
    const std::int64_t shared = SharedLength(first.wire, second.wire);
    const std::string pair = std::format("{} and {}", WireText(first), WireText(second));
    if (shared > 0) {
        Add(context, first.net == second.net ? "own_overlap" : "along_other_net",
            std::format("{} lie along each other", pair), {first.net, second.net});
        return;
    }
    if (shared != 0 || first.net != second.net) {
        return;
    }
    const WireNm a = Normalized(first.wire);
    const PointNm touch = IsEndOf(second.wire, a.aNm) ? a.aNm : a.bNm;
    if (CountExits(context.exits, touch) < 3) {
        Add(context, "not_merged",
            std::format(
                "{} meet end to end in one line at {} with fewer than 3 exits: KiCad's clean-up would "
                "merge them",
                pair, PointText(touch)),
            {first.net});
    }
}

// Rule 4 between nets; one net's wires overlapping, or touching end to end in one line where KiCad would
// merge them (K7).
void CheckLines(Context& context)
{
    const std::vector<SheetWire>& wires = context.sheet->wires;
    for (std::size_t i = 0; i < wires.size(); ++i) {
        for (std::size_t j = i + 1; j < wires.size(); ++j) {
            CheckLinePair(context, wires[i], wires[j]);
        }
    }
}

// Two wires of one net that cross: a point inside both, the end of neither.
void CheckOwnCrossings(Context& context)
{
    const std::vector<SheetWire>& wires = context.sheet->wires;
    for (std::size_t i = 0; i < wires.size(); ++i) {
        for (std::size_t j = i + 1; j < wires.size(); ++j) {
            const WireNm& a = wires[i].wire;
            const WireNm& b = wires[j].wire;
            if (wires[i].net != wires[j].net || !IsStraight(a) || !IsStraight(b) ||
                (a.aNm.yNm == a.bNm.yNm) == (b.aNm.yNm == b.bNm.yNm)) {
                continue;
            }
            const PointNm cross =
                a.aNm.yNm == a.bNm.yNm ? PointNm{b.aNm.xNm, a.aNm.yNm} : PointNm{a.aNm.xNm, b.aNm.yNm};
            if (IsOnWire(a, cross) && IsOnWire(b, cross) && !IsEndOf(a, cross) && !IsEndOf(b, cross)) {
                Add(context, "own_crossing",
                    std::format("{} and {} cross at {}", WireText(wires[i]), WireText(wires[j]),
                                PointText(cross)),
                    {wires[i].net});
            }
        }
    }
}

Context MakeContext(const SheetWiring& sheet, std::vector<WiringFinding>& findings)
{
    Context context{&sheet, &findings, {}, {}, {}};
    for (const SheetPin& pin : sheet.pins) {
        context.connections[pin.endNm].insert(NetKey(pin));
        if (pin.isConnectable) {
            context.exits.pins.push_back({pin.symbol, pin.endNm});
        }
    }
    for (const SheetWire& wire : sheet.wires) {
        context.connections[wire.wire.aNm].insert(wire.net);
        context.connections[wire.wire.bNm].insert(wire.net);
        context.exits.wires.push_back(wire.wire);
    }
    for (const SheetJunction& junction : sheet.junctions) {
        context.connections[junction.atNm].insert(junction.net);
        context.exits.junctions.push_back(junction.atNm);
    }
    for (const SheetLabel& label : sheet.labels) {
        context.connections[label.atNm].insert(label.net);
        context.exits.labels.push_back(label.atNm);
    }
    for (const SheetRoom& room : sheet.rooms) {
        for (const PointNm point : room.lanePointsNm) {
            context.lanes[point].emplace(NetKey(room), room.pin);
        }
    }
    return context;
}

} // namespace

std::vector<WiringFinding> CheckWiring(const SheetWiring& sheet)
{
    std::vector<WiringFinding> findings;
    Context context = MakeContext(sheet, findings);
    CheckPoints(context);
    CheckJoins(context);
    CheckLines(context);
    CheckOwnCrossings(context);
    CheckRooms(context);
    CheckLabelBoxes(context);
    CheckRoomTees(context);
    CheckBoxes(context);
    CheckOwnNet(sheet, context.exits, findings);
    std::ranges::sort(findings);
    findings.erase(std::unique(findings.begin(), findings.end()), findings.end());
    return findings;
}

std::vector<DrawingProblem> ToDrawingProblems(const std::vector<WiringFinding>& findings)
{
    std::vector<DrawingProblem> problems;
    problems.reserve(findings.size());
    for (const WiringFinding& finding : findings) {
        problems.push_back({finding.kind, finding.text});
    }
    return problems;
}

} // namespace perfboard::schematic
