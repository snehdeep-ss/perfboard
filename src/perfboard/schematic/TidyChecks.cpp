// The readable drawing's checks, CheckLayout (M8b2-T6a-1, T2.9 A18, B571): each page put into CheckWiring's
// plain form from the layout's items. See TidyLayout.hpp.

#include "perfboard/core/EngineException.hpp"
#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/PartRoles.hpp"
#include "perfboard/schematic/TidyLayout.hpp"
#include "perfboard/schematic/TidyParts.hpp"
#include "perfboard/schematic/WiringChecks.hpp"

#include <algorithm>
#include <cstdlib>
#include <format>
#include <iterator>
#include <map>
#include <set>
#include <utility>

namespace perfboard::schematic {

namespace {

using tidy_detail::Box;

[[noreturn]] void ThrowBadInput(const std::string& message)
{
    throw core::EngineException(core::ErrorCode::k_InvalidArgument, message);
}

std::string PointName(const PointNm at)
{
    return std::format("({}, {})", at.xNm, at.yNm);
}

// What the check knows of one page.
struct PageFacts
{
    const Design* design = nullptr;
    const SymbolTexts* texts = nullptr;
    std::string sheet;
    tidy_detail::NetFacts facts;
    std::set<std::string> anchors;
    std::map<std::string, tidy_detail::SymbolGeometry> geometries; // by refdes
    std::map<std::string, const Part*> parts;
};

const tidy_detail::SymbolGeometry& GeometryOf(PageFacts& page, const std::string& refdes)
{
    const auto found = page.geometries.find(refdes);
    if (found != page.geometries.end()) {
        return found->second;
    }
    const auto part = page.parts.find(refdes);
    if (part == page.parts.end()) {
        ThrowBadInput("the layout draws " + refdes + ", which the design does not have on its page");
    }
    const auto text = page.texts->find(part->second->libId);
    if (text == page.texts->end()) {
        ThrowBadInput("no symbol text for " + part->second->libId);
    }
    auto read = tidy_detail::ReadGeometry(*part->second, text->second);
    if (auto* refusal = std::get_if<SchErrorInfo>(&read)) {
        ThrowBadInput(refusal->message);
    }
    return page.geometries.emplace(refdes, std::get<tidy_detail::SymbolGeometry>(std::move(read)))
        .first->second;
}

// A part's own field (D3: the Reference, the Value or one of its user fields), not a power symbol's or a
// flag's Value ("power 3").
bool IsPartField(const PageFacts& page, const DrawnItem& item)
{
    if (item.pin == "Reference" || item.pin == "Value") {
        return true;
    }
    const auto part = page.parts.find(item.owner);
    return part != page.parts.end() &&
           std::ranges::find(part->second->fields, item.pin, &Field::name) != part->second->fields.end();
}

// One drawn pin of a part, for the rooms.
struct DrawnPin
{
    PinRef pin;
    std::string symbol; // the symbol item it is drawn on (SheetPin::symbol): "refdes:unit"
    PointNm atNm;
    Direction outward = Direction::k_Left;
    std::string net; // empty: open, or marked no-connect
    bool isNoConnect = false;
};

// A pin's room by the rule of TidyLayout.hpp: a pin that can carry a label has one unless a rule-made wire
// joins it to another pin's lane.
std::optional<SheetRoom> RoomOf(const PageFacts& page, const DrawnPin& pin, const SheetWiring& wiring)
{
    if (pin.isNoConnect || (!pin.net.empty() && page.facts.powerNets.contains(pin.net))) {
        return std::nullopt;
    }
    std::vector<const SheetWire*> atEnd;
    for (const SheetWire& wire : wiring.wires) {
        if (wire.net == pin.net && (wire.wire.aNm == pin.atNm || wire.wire.bNm == pin.atNm)) {
            atEnd.push_back(&wire);
        }
    }
    const auto labelAt = [&wiring, &pin](const PointNm at) {
        return std::ranges::any_of(
            wiring.labels, [&](const SheetLabel& label) { return label.net == pin.net && label.atNm == at; });
    };
    std::int32_t labelSteps = 0;
    bool hasRoom = atEnd.empty() || labelAt(pin.atNm) || page.anchors.contains(pin.pin.refdes);
    if (atEnd.size() == 1) {
        // A lone pin: its one wire is its stub, with its label on the stub's free end (not on a pin's end, as
        // a lane's label is at its attach pin's).
        const PointNm far =
            atEnd.front()->wire.aNm == pin.atNm ? atEnd.front()->wire.bNm : atEnd.front()->wire.aNm;
        const bool isPinEnd =
            std::ranges::any_of(wiring.pins, [far](const SheetPin& other) { return other.endNm == far; });
        if (labelAt(far) && !isPinEnd) {
            hasRoom = true;
            labelSteps = static_cast<std::int32_t>(
                (std::abs(far.xNm - pin.atNm.xNm) + std::abs(far.yNm - pin.atNm.yNm)) / k_gridNm);
        }
    }
    if (!hasRoom) {
        return std::nullopt;
    }
    const bool isGlobal = page.facts.crossSheetNets.contains(pin.net);
    const std::int32_t textSteps = pin.net.empty() ? 0 : tidy_detail::LabelSteps(isGlobal, pin.net);
    const std::int32_t steps = std::max(k_labelRoomSteps, std::max(labelSteps, k_stubSteps) + textSteps + 1);
    SheetRoom room;
    room.net = pin.net;
    room.pin = pin.pin.ToText();
    // An open pin is another net to every net, its own end too: its lane points start one step out.
    for (std::int32_t step = pin.net.empty() ? 1 : 0; step <= steps; ++step) {
        room.lanePointsNm.push_back(Step(pin.atNm, pin.outward, step * k_gridNm));
    }
    return room;
}

OverlapBox ItemBox(const std::string& name, const Box& box, const std::optional<PointNm> point)
{
    OverlapBox overlap;
    overlap.name = name;
    overlap.owner = name;
    overlap.boxNm = box;
    overlap.pointNm = point;
    return overlap;
}

// A part's unit: its pins and its body box.
void AddSymbol(PageFacts& page, const DrawnItem& item, SheetWiring& wiring, std::vector<DrawnPin>& pins)
{
    const tidy_detail::SymbolGeometry& geometry = GeometryOf(page, item.owner);
    const Part& part = *page.parts.at(item.owner);
    OverlapBox body;
    body.name = std::format("symbol {} unit {}", item.owner, item.unit);
    body.owner = item.owner;
    body.boxNm = tidy_detail::Moved(tidy_detail::BodyBoxNm(geometry, item.unit, item.turn), item.aNm);
    std::set<PointNm> seen;
    for (const tidy_detail::TurnedPin& turned : tidy_detail::PinsOfUnit(geometry, item.unit, item.turn)) {
        const PinRef ref{item.owner, turned.end->number};
        const std::string symbol = std::format("{}:{}", item.owner, item.unit);
        const PointNm at = tidy_detail::Plus(item.aNm, turned.atNm);
        const auto net = page.facts.netOf.find(ref);
        const bool isNoConnect = page.facts.noConnects.contains(ref);
        const std::string netName =
            net == page.facts.netOf.end() || isNoConnect ? std::string() : net->second;
        const auto pin = std::ranges::find(part.pins, turned.end->number, &Pin::number);
        const bool isConnectable = pin == part.pins.end() || pin->type != PinType::k_NoConnect;
        wiring.pins.push_back(
            SheetPin{symbol, turned.end->number, netName, at, SheetPinKind::k_Part, isConnectable});
        body.pinEndsNm.push_back(at);
        if (seen.insert(at).second) {
            pins.push_back(DrawnPin{ref, symbol, at, turned.outward, netName, isNoConnect});
        }
    }
    wiring.boxes.push_back(std::move(body));
}

void AddItem(PageFacts& page, const DrawnItem& item, SheetWiring& wiring, std::vector<DrawnPin>& pins)
{
    const std::string name =
        std::format("{} {} at {}", ToString(item.kind),
                    item.owner.empty() ? item.text : item.owner + "." + item.pin, PointName(item.aNm));
    switch (item.kind) {
    case DrawnKind::k_Symbol:
        AddSymbol(page, item, wiring, pins);
        break;
    case DrawnKind::k_Wire:
        wiring.wires.push_back(SheetWire{item.text, WireNm{item.aNm, item.bNm}});
        break;
    case DrawnKind::k_Junction:
        wiring.junctions.push_back(SheetJunction{item.text, item.aNm});
        break;
    case DrawnKind::k_GlobalLabel:
    case DrawnKind::k_LocalLabel: {
        const Box box = tidy_detail::LabelBoxNm(item.kind == DrawnKind::k_GlobalLabel, item.text, item.aNm,
                                                item.direction);
        const std::string pin = item.owner.empty() ? std::string() : PinRef{item.owner, item.pin}.ToText();
        wiring.labels.push_back(SheetLabel{item.text, item.aNm, pin});
        wiring.labelBoxes.push_back(SheetLabelBox{item.text, box, pin});
        OverlapBox label = ItemBox(name, box, item.aNm);
        label.net = item.text;
        label.pin = pin;
        wiring.boxes.push_back(std::move(label));
        break;
    }
    case DrawnKind::k_PowerSymbol:
    case DrawnKind::k_PwrFlag: {
        const bool isFlag = item.kind == DrawnKind::k_PwrFlag;
        wiring.pins.push_back(SheetPin{name, "1", item.text, item.aNm,
                                       isFlag ? SheetPinKind::k_PwrFlag : SheetPinKind::k_PowerSymbol, true});
        OverlapBox body = ItemBox(name,
                                  isFlag ? tidy_detail::PwrFlagBodyBoxNm(item.aNm, item.direction)
                                         : tidy_detail::PowerBodyBoxNm(item.text, item.aNm, item.direction),
                                  item.aNm);
        // Its Value field is a field item of its own (the layout places it): the two never count.
        body.owner =
            tidy_detail::PowerOwnerName(item.owner, tidy_detail::PowerFieldName(item.kind, item.pin));
        wiring.boxes.push_back(std::move(body));
        break;
    }
    case DrawnKind::k_NoConnect:
        wiring.boxes.push_back(ItemBox(name, tidy_detail::NoConnectBoxNm(item.aNm), item.aNm));
        break;
    case DrawnKind::k_Field: {
        OverlapBox field = ItemBox(name, Box{item.aNm, item.bNm}, std::nullopt);
        const bool isPartField = IsPartField(page, item);
        field.owner = isPartField ? item.owner : tidy_detail::PowerOwnerName(item.owner, item.pin);
        wiring.boxes.push_back(std::move(field));
        break;
    }
    case DrawnKind::k_Title:
    case DrawnKind::k_SheetSymbol:
        wiring.boxes.push_back(ItemBox(name, Box{item.aNm, item.bNm}, std::nullopt));
        break;
    }
}

// Every pin on a net (not marked no-connect, not open) must meet, at its end, an item of its own net: a
// wire's end (its stub or a rule-made wire), a label, a power symbol or flag, or another symbol's pin end. A
// pin that meets none is not on its net in the drawing: "pin_not_reached". Pins of one symbol item never
// reach each other: stacked pins (one point, one unit) are one pin to the drawing, so a group nothing else
// meets is not reached. Two units of one part are two items, so their pins on one point do reach each other.
// A net whose pins on the page are all one stacked group (2 pins or more) needs nothing drawn (an unnamed net
// in one piece has no label, Q99): such a group is not flagged. A lone pin still is.
void CheckPinsReached(const std::vector<DrawnPin>& pins, const SheetWiring& wiring,
                      std::vector<WiringFinding>& findings)
{
    for (const DrawnPin& pin : pins) {
        if (pin.isNoConnect || pin.net.empty()) {
            continue;
        }
        const PointNm at = pin.atNm;
        // A stacked group alone on its net: 2 or more pin ends of this symbol at this point, and no other pin
        // end of the net on the page (wiring.pins holds stacked pins too).
        const auto isInGroup = [&](const SheetPin& other) {
            return other.symbol == pin.symbol && other.endNm == at;
        };
        const auto isOnNet = [&](const SheetPin& other) { return other.net == pin.net; };
        const bool isOwnGroupOnly = std::ranges::count_if(wiring.pins,
                                                          [&](const SheetPin& other) {
                                                              return isOnNet(other) && isInGroup(other);
                                                          }) >= 2 &&
                                    std::ranges::all_of(wiring.pins, [&](const SheetPin& other) {
                                        return !isOnNet(other) || isInGroup(other);
                                    });
        const bool isReached =
            isOwnGroupOnly ||
            std::ranges::any_of(wiring.wires,
                                [&](const SheetWire& wire) {
                                    return wire.net == pin.net &&
                                           (wire.wire.aNm == at || wire.wire.bNm == at);
                                }) ||
            std::ranges::any_of(
                wiring.labels,
                [&](const SheetLabel& label) { return label.net == pin.net && label.atNm == at; }) ||
            std::ranges::any_of(wiring.pins, [&](const SheetPin& other) {
                const bool isOwnSymbol = other.kind == SheetPinKind::k_Part && other.symbol == pin.symbol;
                return !isOwnSymbol && other.net == pin.net && other.endNm == at;
            });
        if (!isReached) {
            findings.push_back(WiringFinding{"pin_not_reached",
                                             std::format("pin {} of net {} at {} meets no item of its net",
                                                         pin.pin.ToText(), pin.net, PointName(at)),
                                             {pin.net}});
        }
    }
}

// The page's plain form; with `notReachedPtr` (may be null) also the pins that meet no item of their net.
SheetWiring WiringOf(PageFacts& page, const SchematicLayout& layout,
                     std::vector<WiringFinding>* notReachedPtr = nullptr)
{
    SheetWiring wiring;
    wiring.page = PageOfSheet(layout, page.sheet); // H2 is judged on the sheet's own page (Q103 a)
    std::vector<DrawnPin> pins;
    for (const DrawnItem& item : layout.items) {
        if (item.sheet == page.sheet) {
            AddItem(page, item, wiring, pins);
        }
    }
    for (const DrawnPin& pin : pins) {
        if (std::optional<SheetRoom> room = RoomOf(page, pin, wiring)) {
            wiring.rooms.push_back(*std::move(room));
        }
    }
    if (notReachedPtr != nullptr) {
        CheckPinsReached(pins, wiring, *notReachedPtr);
    }
    return wiring;
}

PageFacts FactsOfPage(const Design& design, const SymbolTexts& texts, const std::string& sheet)
{
    PageFacts page;
    page.design = &design;
    page.texts = &texts;
    page.sheet = sheet;
    page.facts = tidy_detail::FactsOfDesign(design);
    for (const Part& part : design.parts) {
        if (part.sheet == sheet) {
            page.parts.emplace(part.refdes, &part);
        }
    }
    const SheetRoles roles = FindSheetRoles(design, sheet);
    page.anchors.insert(roles.anchors.begin(), roles.anchors.end());
    return page;
}

} // namespace

std::vector<WiringFinding> CheckLayoutPage(const SchematicLayout& layout, const Design& design,
                                           const SymbolTexts& symbolTexts, const std::string& sheet)
{
    PageFacts page = FactsOfPage(design, symbolTexts, sheet);
    std::vector<WiringFinding> findings;
    const SheetWiring wiring = WiringOf(page, layout, &findings);
    std::ranges::move(CheckWiring(wiring), std::back_inserter(findings));
    std::ranges::sort(findings);
    return findings;
}

std::vector<DrawingProblem> CheckLayout(const SchematicLayout& layout, const Design& design,
                                        const SymbolTexts& symbolTexts,
                                        const std::vector<std::string>& sheets)
{
    std::vector<DrawingProblem> problems;
    for (const std::string& sheet : std::set<std::string>(sheets.begin(), sheets.end())) {
        std::vector<DrawingProblem> found =
            ToDrawingProblems(CheckLayoutPage(layout, design, symbolTexts, sheet));
        for (DrawingProblem& problem : found) {
            problem.text = std::format(R"(page "{}": {})", sheet, problem.text);
            problems.push_back(std::move(problem));
        }
    }
    std::ranges::sort(problems);
    return problems;
}

std::set<std::string> PinsWithRooms(const SchematicLayout& layout, const Design& design,
                                    const SymbolTexts& symbolTexts, const std::string& sheet)
{
    PageFacts page = FactsOfPage(design, symbolTexts, sheet);
    std::set<std::string> pins;
    for (const SheetRoom& room : WiringOf(page, layout).rooms) {
        pins.insert(room.pin);
    }
    return pins;
}

std::map<std::string, PinRoom> RoomsOf(const SchematicLayout& layout, const Design& design,
                                       const SymbolTexts& symbolTexts, const std::string& sheet)
{
    PageFacts page = FactsOfPage(design, symbolTexts, sheet);
    std::map<std::string, PinRoom> rooms;
    for (SheetRoom& room : WiringOf(page, layout).rooms) {
        rooms.emplace(room.pin, PinRoom{std::move(room.net), std::move(room.lanePointsNm)});
    }
    return rooms;
}

std::int32_t CountOverlaps(const SchematicLayout& layout, const Design& design,
                           const SymbolTexts& symbolTexts, const std::string& sheet)
{
    PageFacts page = FactsOfPage(design, symbolTexts, sheet);
    return static_cast<std::int32_t>(FindBoxOverlaps(WiringOf(page, layout).boxes).size());
}

} // namespace perfboard::schematic
