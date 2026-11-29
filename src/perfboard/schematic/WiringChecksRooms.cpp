// WiringChecks: the rooms' checks (rule 6, A5's label boxes, rule 8's tees) and H1's boxes of a drawn page.
// See WiringChecks.hpp. Split from WiringChecks.cpp for its length (B881 item 6).

#include "perfboard/schematic/BoxOverlaps.hpp"
#include "perfboard/schematic/WiringChecksDetail.hpp"

#include <algorithm>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace perfboard::schematic::wiring_detail {

namespace {

// An item of `net` on a lane point of another net's room. The finding is about that room, and about the item
// too when the item is a label (`label`: its net and pin).
void CheckLanePoint(Context& context, const PointNm at, const std::string& net, const std::string_view what,
                    const std::optional<FindingLabel>& label = std::nullopt)
{
    const auto found = context.lanes.find(at);
    if (found == context.lanes.end()) {
        return;
    }
    for (const auto& [owner, pin] : found->second) {
        if (owner != net) {
            std::vector<FindingLabel> labels{FindingLabel{owner, pin}};
            if (label.has_value()) {
                labels.push_back(label.value());
            }
            Add(context, "in_other_room",
                std::format("{} at {} is in a room of {}", what, PointText(at), owner), {net, owner},
                std::move(labels));
        }
    }
}

bool IsInBox(const ScoredBoxNm& box, const PointNm point) noexcept
{
    return box.minNm.xNm <= point.xNm && point.xNm <= box.maxNm.xNm && box.minNm.yNm <= point.yNm &&
           point.yNm <= box.maxNm.yNm;
}

bool IsOwnLanePoint(const Context& context, const PointNm point, const std::string& net)
{
    const auto found = context.lanes.find(point);
    return found != context.lanes.end() && found->second.contains(net);
}

// Whether the one tee `point` of `room` is T2.11 rule 5e's (M8b2-T8f): the room holds no label of its net
// (the label left its pin), exactly 3 exits meet there with a junction of the net, and one of the net's wires
// there leaves the room's lane sideways to the room's own pin's label at its other end, where no other wire
// of the net ends (the label's own stub).
bool IsLabelsTee(const Context& context, const SheetRoom& room, const PointNm point)
{
    const std::vector<PointNm>& lane = room.lanePointsNm;
    const bool holdsALabel = std::ranges::any_of(context.sheet->labels, [&](const SheetLabel& label) {
        return label.net == room.net && std::ranges::find(lane, label.atNm) != lane.end();
    });
    const bool hasJunction =
        std::ranges::any_of(context.sheet->junctions, [&](const SheetJunction& junction) {
            return junction.net == room.net && junction.atNm == point;
        });
    if (holdsALabel || !hasJunction || lane.size() < 2 || CountExits(context.exits, point) != 3) {
        return false;
    }
    const bool isAlongX = lane[0].yNm == lane[1].yNm;
    const auto endsAt = [&](const PointNm at) {
        return std::ranges::count_if(context.sheet->wires, [&](const SheetWire& wire) {
            return wire.net == room.net && IsEndOf(wire.wire, at);
        });
    };
    return std::ranges::any_of(context.sheet->wires, [&](const SheetWire& wire) {
        if (wire.net != room.net || !IsEndOf(wire.wire, point)) {
            return false;
        }
        const PointNm far = wire.wire.aNm == point ? wire.wire.bNm : wire.wire.aNm;
        const bool isSideways = isAlongX ? far.xNm == point.xNm : far.yNm == point.yNm;
        const bool hasLabel = std::ranges::any_of(context.sheet->labels, [&](const SheetLabel& label) {
            return label.net == room.net && label.atNm == far && label.pin == room.pin;
        });
        return isSideways && hasLabel && endsAt(far) == 1;
    });
}

} // namespace

void CheckRooms(Context& context)
{
    for (const auto& [point, rooms] : context.lanes) {
        if (rooms.size() > 1) {
            std::vector<std::string> nets;
            std::vector<FindingLabel> labels;
            for (const auto& [net, pin] : rooms) {
                nets.push_back(net);
                labels.push_back(FindingLabel{net, pin});
            }
            Add(context, "rooms_meet",
                std::format("rooms of {} nets hold the lane point {}", rooms.size(), PointText(point)),
                std::move(nets), std::move(labels));
        }
    }
    for (const SheetWire& wire : context.sheet->wires) {
        ForEachGridPoint(wire.wire, [&context, &wire](const PointNm at) {
            CheckLanePoint(context, at, wire.net, WireText(wire));
        });
    }
    for (const SheetLabel& label : context.sheet->labels) {
        CheckLanePoint(context, label.atNm, label.net, std::format("the label of {}", label.net),
                       FindingLabel{label.net, label.pin});
    }
    for (const SheetJunction& junction : context.sheet->junctions) {
        CheckLanePoint(context, junction.atNm, junction.net, std::format("the junction of {}", junction.net));
    }
    for (const SheetPin& pin : context.sheet->pins) {
        CheckLanePoint(context, pin.endNm, NetKey(pin), std::format("pin {}.{}", pin.symbol, pin.pin));
    }
}

// A5: another net's label box closes the grid points it covers, but a lane point of the wire's own net.
void CheckLabelBoxes(Context& context)
{
    for (const SheetWire& wire : context.sheet->wires) {
        for (const SheetLabelBox& label : context.sheet->labelBoxes) {
            if (label.net == wire.net) {
                continue;
            }
            // One finding for the wire and the box, at the first grid point of the wire under it.
            std::optional<PointNm> first;
            ForEachGridPoint(wire.wire, [&context, &wire, &label, &first](const PointNm at) {
                if (!first && IsInBox(label.boxNm, at) && !IsOwnLanePoint(context, at, wire.net)) {
                    first = at;
                }
            });
            if (first) {
                Add(context, "in_other_label_box",
                    std::format("{} at {} is under the label box of {}", WireText(wire), PointText(*first),
                                label.net),
                    {wire.net, label.net}, {FindingLabel{label.net, label.pin}});
            }
        }
    }
}

// Rule 8: no point of 3 or more exits on a lane point of its own net's room. The finding is about that room
// (M8b2-T8e): in the step it may be the room that grew with its net's name over a tee of its own net's lane
// drawn before (the step names it "name too long for its room" only then: B929 item 2, M8b2-T8f). One tee is
// allowed (T2.11 rule 5e, M8b2-T8f): the room's only one, where a label that left its pin is teed off its own
// lane (IsLabelsTee).
void CheckRoomTees(Context& context)
{
    for (const SheetRoom& room : context.sheet->rooms) {
        if (room.net.empty()) {
            continue; // an open pin's room: no wire of its own
        }
        std::vector<std::pair<PointNm, std::int32_t>> tees;
        for (const PointNm point : room.lanePointsNm) {
            if (const std::int32_t exits = CountExits(context.exits, point); exits >= 3) {
                tees.emplace_back(point, exits);
            }
        }
        if (tees.size() == 1 && IsLabelsTee(context, room, tees.front().first)) {
            continue;
        }
        for (const auto& [point, exits] : tees) {
            Add(context, "tee_in_room",
                std::format("{} exits meet at {} in the room of {}", exits, PointText(point), room.pin),
                {room.net}, {FindingLabel{room.net, room.pin}});
        }
    }
}

void CheckBoxes(Context& context)
{
    std::map<std::string, FindingLabel> labelOf; // a label's net and pin by its box's name
    for (const OverlapBox& box : context.sheet->boxes) {
        if (!box.net.empty()) {
            labelOf.emplace(box.name, FindingLabel{box.net, box.pin});
        }
    }
    for (const OverlapPair& pair : FindBoxOverlaps(context.sheet->boxes)) {
        std::vector<std::string> nets;
        std::vector<FindingLabel> labels;
        for (const std::string& name : {pair.first, pair.second}) {
            if (const auto found = labelOf.find(name); found != labelOf.end()) {
                nets.push_back(found->second.net);
                labels.push_back(found->second);
            }
        }
        Add(context, "box_overlap", std::format("{} and {} overlap", pair.first, pair.second),
            std::move(nets), std::move(labels));
    }
}

} // namespace perfboard::schematic::wiring_detail
