// The step-by-step drawing's canvas (M8b2-T7, T2.11 T7 rule 2: "free" on a live sheet): the changed nets,
// every item and part of the live page as points and boxes, the walls round the drawing area. See
// TidyStep.hpp.

#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"
#include "perfboard/schematic/TidyLayout.hpp"
#include "perfboard/schematic/TidyStep.hpp"
#include "perfboard/schematic/WireTree.hpp"

#include <algorithm>
#include <cstdlib>
#include <format>
#include <map>
#include <set>
#include <tuple>
#include <utility>

namespace perfboard::schematic::tidy_detail {

namespace {

// Walls round the drawing area: one grid step outside it, wider than a footprint PlaceNear moves can jump
// (k_placeScanSteps is 76.2 mm).
constexpr std::int64_t k_wallNm = 300'000'000;
constexpr std::string_view k_wallPart = "#page-edge";
// A no-connect flag's box is another net to every net.
constexpr std::string_view k_noConnectNet = "#no-connect";

} // namespace

// Walls round the drawing area (H2): every new item stays inside it.
void AddWalls(const PageArea& area, Footprint& all)
{
    const PointNm min = k_pageAreaMinNm;
    const PointNm max = area.MaxNm();
    const std::string wall(k_wallPart);
    all.boxes.push_back(
        FootBox{Box{{min.xNm - k_wallNm, min.yNm - k_wallNm}, {min.xNm - k_gridNm, max.yNm + k_wallNm}},
                BoxKind::k_Body,
                {},
                wall});
    all.boxes.push_back(
        FootBox{Box{{max.xNm + k_gridNm, min.yNm - k_wallNm}, {max.xNm + k_wallNm, max.yNm + k_wallNm}},
                BoxKind::k_Body,
                {},
                wall});
    all.boxes.push_back(FootBox{
        Box{{min.xNm, min.yNm - k_wallNm}, {max.xNm, min.yNm - k_gridNm}}, BoxKind::k_Body, {}, wall});
    all.boxes.push_back(FootBox{
        Box{{min.xNm, max.yNm + k_gridNm}, {max.xNm, max.yNm + k_wallNm}}, BoxKind::k_Body, {}, wall});
}

NetChanges FindNetChanges(const Design& before, const Design& after, const NetFacts& factsBefore,
                          const NetFacts& factsAfter, const std::set<std::string>& gone,
                          const std::map<std::string, std::string>& renames)
{
    const auto hasGonePin = [&gone](const Net& net) {
        return std::ranges::any_of(net.pins,
                                   [&gone](const PinRef& pin) { return gone.contains(pin.refdes); });
    };
    std::set<std::pair<std::string, std::vector<PinRef>>> unchanged;
    for (const Net& net : before.nets) {
        if (!hasGonePin(net)) {
            unchanged.emplace(net.name, net.pins);
        }
    }
    // A power net's name after -> before, both power nets of one shape (a rename that changes the symbol's
    // shape, +3V3 to GND or +5V to -5V, draws the net again whole: its old symbols would show the old shape).
    std::map<std::string, std::string> renamedFrom;
    for (const auto& [old, now] : renames) {
        if (factsBefore.powerNets.contains(old) && factsAfter.powerNets.contains(now) &&
            !factsBefore.powerNets.contains(now) && PowerShapeOf(old) == PowerShapeOf(now)) {
            renamedFrom.emplace(now, old);
        }
    }
    std::set<std::pair<std::string, std::vector<PinRef>>> kept;
    NetChanges changes;
    for (const Net& net : after.nets) {
        if (unchanged.contains({net.name, net.pins})) {
            kept.emplace(net.name, net.pins);
        } else if (factsAfter.powerNets.contains(net.name) && factsBefore.powerNets.contains(net.name)) {
            changes.pruned.insert(net.name);
        } else if (const auto from = renamedFrom.find(net.name); from != renamedFrom.end()) {
            changes.pruned.insert(net.name);
            changes.retexted.emplace(from->second, net.name);
        } else {
            changes.redrawn.insert(net.name);
        }
    }
    for (const Net& net : before.nets) {
        if (!kept.contains({net.name, net.pins}) && !changes.pruned.contains(net.name) &&
            !changes.retexted.contains(net.name)) {
            changes.redrawnBefore.insert(net.name);
        }
    }
    return changes;
}

void AddItemFootprint(const DrawnItem& item, const std::string& net, Footprint& footprint)
{
    const auto point = [&](const PointNm at) {
        footprint.points.push_back(FootPoint{at, net, PointKind::k_Wire, {}});
    };
    switch (item.kind) {
    case DrawnKind::k_Symbol:
        break; // its body and pins come from the part
    case DrawnKind::k_SheetSymbol:
        footprint.boxes.push_back(FootBox{Box{item.aNm, item.bNm}, BoxKind::k_Sheet, {}, {}});
        break;
    case DrawnKind::k_Wire: {
        const PointNm a = YxLess(item.aNm, item.bNm) ? item.aNm : item.bNm;
        const PointNm b = YxLess(item.aNm, item.bNm) ? item.bNm : item.aNm;
        for (PointNm at = a;;
             at = Step(at, a.xNm == b.xNm ? Direction::k_Down : Direction::k_Right, k_gridNm)) {
            point(at);
            if (at == b) {
                break;
            }
        }
        break;
    }
    case DrawnKind::k_Junction:
        point(item.aNm);
        break;
    case DrawnKind::k_GlobalLabel:
    case DrawnKind::k_LocalLabel:
        point(item.aNm);
        footprint.boxes.push_back(
            FootBox{LabelBoxNm(item.kind == DrawnKind::k_GlobalLabel, item.text, item.aNm, item.direction),
                    BoxKind::k_Label,
                    net,
                    {}});
        break;
    case DrawnKind::k_PowerSymbol:
        point(item.aNm);
        footprint.boxes.push_back(
            FootBox{PowerBodyBoxNm(item.text, item.aNm, item.direction), BoxKind::k_Power, net, {}});
        break;
    case DrawnKind::k_PwrFlag:
        point(item.aNm);
        footprint.boxes.push_back(
            FootBox{PwrFlagBodyBoxNm(item.aNm, item.direction), BoxKind::k_Power, net, {}});
        break;
    case DrawnKind::k_NoConnect:
        footprint.boxes.push_back(
            FootBox{NoConnectBoxNm(item.aNm), BoxKind::k_Power, OldNet(std::string(k_noConnectNet)), {}});
        break;
    case DrawnKind::k_Field:
    case DrawnKind::k_Title:
        footprint.boxes.push_back(FootBox{Box{item.aNm, item.bNm}, BoxKind::k_Text, {}, {}});
        break;
    }
}

namespace {

// The longest name (of X's) whose label the base room of a pin holds (k_labelRoomSteps, past its stub).
std::string LongestBaseRoomName()
{
    std::string name = "X";
    while (LabelSteps(false, name + "X") <= k_labelRoomSteps - k_stubSteps - 1) {
        name += "X";
    }
    return name;
}

} // namespace

void AddOpenPinLabels(const PartDrawing& part, Footprint& footprint)
{
    const std::string longest = LongestBaseRoomName();
    for (const PinPlace& pin : part.pins) {
        if (pin.kind == PinKind::k_Room && pin.net.empty()) {
            const PointNm at = Step(pin.atNm, pin.outward, k_stubSteps * k_gridNm);
            footprint.boxes.push_back(FootBox{Joined(LabelBoxNm(false, longest, at, pin.outward),
                                                     LabelBoxNm(true, longest, at, pin.outward)),
                                              BoxKind::k_Label, OpenNetOf(pin.pin), part.refdes});
        }
    }
}

std::string OldNet(const std::string& net)
{
    return "\x01old:" + net; // a byte no net name holds (Validate refuses control bytes)
}

Canvas CanvasOf(const LivePage& page, const PageArea& area)
{
    Footprint all;
    for (const DrawnItem& item : page.kept) {
        AddItemFootprint(item, OldNet(item.text), all);
    }
    for (const DrawnItem& item : page.remade) {
        AddItemFootprint(item, item.text, all);
    }
    for (const PartDrawing& part : page.oldParts) {
        AddOpenPinLabels(part, all);
        for (const auto& [unit, box] : part.bodyBoxes) {
            all.boxes.push_back(FootBox{box, BoxKind::k_Body, {}, part.refdes});
        }
        for (const PinPlace& pin : part.pins) {
            if (pin.kind == PinKind::k_Stacked) {
                continue;
            }
            all.points.push_back(FootPoint{pin.atNm, OldNet(pin.net.empty() ? OpenNetOf(pin.pin) : pin.net),
                                           PointKind::k_PinEnd, part.refdes});
            for (std::int32_t step = 1; pin.kind == PinKind::k_Room && step <= pin.roomSteps; ++step) {
                all.points.push_back(FootPoint{Step(pin.atNm, pin.outward, step * k_gridNm), pin.net,
                                               PointKind::k_Room, part.refdes});
            }
            if (pin.kind == PinKind::k_Room && !pin.net.empty() && page.redrawnPins.contains(pin.pin)) {
                // The label its net drawn again puts there (A5's both forms: on the pin's end, on the
                // stub's).
                const Box onEnd = LabelBoxNm(pin.isGlobal, pin.net, pin.atNm, pin.outward);
                const Box onStub =
                    LabelBoxNm(pin.isGlobal, pin.net, Step(pin.atNm, pin.outward, pin.labelSteps * k_gridNm),
                               pin.outward);
                all.boxes.push_back(FootBox{Joined(onEnd, onStub), BoxKind::k_Label, pin.net, part.refdes});
            }
        }
    }
    for (const Lane& lane : page.lanes) {
        for (std::int32_t step = 1; step <= lane.lastSteps; ++step) {
            all.points.push_back(
                FootPoint{Step(lane.fromNm, lane.way, step * k_gridNm), lane.net, PointKind::k_Wire, {}});
        }
    }
    AddWalls(area, all);
    Canvas canvas;
    canvas.Add(all, {});
    return canvas;
}

} // namespace perfboard::schematic::tidy_detail
