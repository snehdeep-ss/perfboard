// The readable drawing's items of a page (M8b2-T6a-1, T2.9 A14, A15): lane wires, labels, every net's wires
// in KiCad's form. See TidyPage.hpp.

#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/TidyPage.hpp"
#include "perfboard/schematic/WireTree.hpp"

#include <algorithm>
#include <format>
#include <map>
#include <set>
#include <tuple>
#include <utility>
#include <variant>

namespace perfboard::schematic::tidy_detail {

namespace {

// A pin drawn on one unit: a pin all units share is drawn on each.
using PinKey = std::tuple<std::string, std::string, std::int32_t>;

PinKey KeyOf(const PinPlace& pin)
{
    return {pin.pin.refdes, pin.pin.pin, pin.unit};
}

class Pieces
{
public:
    void Add(const PinKey& key) { m_parent.emplace(key, key); }
    void Join(const PinKey& first, const PinKey& second) { m_parent[Find(first)] = Find(second); }
    PinKey Find(PinKey key)
    {
        while (m_parent.at(key) != key) {
            key = m_parent.at(key);
        }
        return key;
    }

private:
    std::map<PinKey, PinKey> m_parent;
};

// A15: the labels of one net's pieces, and the stub of each lone pin that carries one.
void AddLabels(const SheetInputs& inputs, const std::vector<DrawnPiece>& pieces,
               std::vector<DrawnItem>& items)
{
    const PinPlace& first = *pieces.front().pins.front();
    // A net with no name gets no label while it is one piece on its sheet (Q99; it never leaves its sheet).
    if (IsEngineNetName(first.net) && pieces.size() == 1 && !first.isGlobal) {
        return;
    }
    for (const DrawnPiece& piece : pieces) {
        const std::optional<LabelPlace> place = LabelledFormOf(piece);
        if (!place) {
            continue;
        }
        if (place->needsStub) {
            items.push_back(WireItem(inputs.sheet, first.net, place->pin->atNm, place->atNm));
        }
        items.push_back(LabelItem(inputs, *place->pin, place->atNm));
    }
}

// Every net's wires in KiCad's form, with a junction where 3 or more exits meet (T2.8 rule 15).
std::vector<DrawnItem> CanonicalNets(const SheetInputs& inputs, const PageDrawing& page,
                                     std::vector<DrawnItem> items)
{
    std::map<std::string, std::vector<WireNm>> wires;
    std::map<std::string, std::vector<ExitPin>> exits;
    std::vector<DrawnItem> kept;
    for (DrawnItem& item : items) {
        if (item.kind == DrawnKind::k_Wire) {
            wires[item.text].push_back(WireNm{item.aNm, item.bNm});
            continue;
        }
        if (item.kind == DrawnKind::k_PowerSymbol || item.kind == DrawnKind::k_PwrFlag) {
            exits[item.text].push_back(
                ExitPin{std::format("{}@{},{}", ToString(item.kind), item.aNm.xNm, item.aNm.yNm), item.aNm});
        }
        kept.push_back(std::move(item));
    }
    for (const PartDrawing& part : page.parts) {
        for (const PinPlace& pin : part.pins) {
            if (!pin.net.empty()) {
                exits[pin.net].push_back(ExitPin{std::format("{}:{}", pin.pin.refdes, pin.unit), pin.atNm});
            }
        }
    }
    for (const auto& [net, netWires] : wires) {
        const NetWires canonical = CanonicalWires(netWires, exits[net]);
        for (const WireNm& wire : canonical.wires) {
            kept.push_back(WireItem(inputs.sheet, net, wire.aNm, wire.bNm));
        }
        for (const PointNm junction : canonical.junctions) {
            DrawnItem item;
            item.kind = DrawnKind::k_Junction;
            item.sheet = inputs.sheet;
            item.text = net;
            item.aNm = junction;
            kept.push_back(std::move(item));
        }
    }
    return kept;
}

// The pins that may carry a label or are joined by a rule-made wire, by net (power nets have no label);
// stacked pins join their leader's piece.
std::map<std::string, std::vector<const PinPlace*>> DrawnPinsByNet(const SheetInputs& inputs,
                                                                   const PageDrawing& page, Pieces& pieces)
{
    std::map<std::string, std::vector<const PinPlace*>> byNet;
    for (const PartDrawing& part : page.parts) {
        std::map<PointNm, PinKey> leaders;
        for (const PinPlace& pin : part.pins) {
            const auto [leader, isFirst] = leaders.emplace(pin.atNm, KeyOf(pin));
            if (!isFirst) {
                pieces.Join(KeyOf(pin), leader->second); // stacked pins share their leader's stub
            }
            const bool isDrawn = pin.kind == PinKind::k_Room || pin.kind == PinKind::k_Joined;
            if (isDrawn && !pin.net.empty() && !inputs.facts->powerNets.contains(pin.net)) {
                byNet[pin.net].push_back(&pin);
            }
        }
    }
    return byNet;
}

// A14: the pins each lane's wire joins are one piece with its attach pin. The lanes by their attach pin.
// A lane whose attach pin the page lacks is our own bug: INTERNAL, as the layout's other faults.
std::variant<std::map<PinKey, const Lane*>, SchErrorInfo>
JoinLanes(const PageDrawing& page, const std::map<PinKey, const PinPlace*>& pinOf, Pieces& pieces)
{
    std::map<PinKey, const Lane*> laneOf;
    for (const Lane& lane : page.lanes) {
        const auto attach = std::ranges::find_if(pinOf, [&lane](const auto& entry) {
            return entry.second->pin == lane.attach && entry.second->atNm == lane.fromNm;
        });
        if (attach == pinOf.end()) {
            // A lane is made from its attach pin's place, so the page always has that pin.
            return InternalFault(std::format("the lane of pin {}.{} has no pin at its start",
                                             lane.attach.refdes, lane.attach.pin));
        }
        laneOf.emplace(attach->first, &lane);
        for (const auto& [key, pin] : pinOf) {
            if (pin->kind == PinKind::k_Joined &&
                std::ranges::find(lane.joined, pin->pin) != lane.joined.end()) {
                pieces.Join(key, attach->first);
            }
        }
    }
    return laneOf;
}

} // namespace

DrawnItem LabelItem(const SheetInputs& inputs, const PinPlace& pin, const PointNm at)
{
    DrawnItem label;
    label.kind = pin.isGlobal ? DrawnKind::k_GlobalLabel : DrawnKind::k_LocalLabel;
    label.sheet = inputs.sheet;
    label.owner = pin.pin.refdes;
    label.pin = pin.pin.pin;
    label.unit = pin.unit;
    label.text = pin.net;
    label.aNm = at;
    label.direction = pin.outward;
    return label;
}

std::optional<LabelPlace> LabelledFormOf(const DrawnPiece& piece)
{
    if (piece.lane != nullptr) {
        for (const PinPlace* pin : piece.pins) {
            if (pin->pin == piece.lane->attach && pin->atNm == piece.lane->fromNm) {
                return LabelPlace{pin, pin->atNm,
                                  false}; // a lane wire's piece: on the lane, at the attach pin
            }
        }
    }
    for (const PinPlace* pin : piece.pins) {
        if (pin->kind == PinKind::k_Room) {
            return LabelPlace{pin, Step(pin->atNm, pin->outward, pin->labelSteps * k_gridNm), true};
        }
    }
    return std::nullopt;
}

std::variant<PagePieces, SchErrorInfo> PiecesOfPage(const SheetInputs& inputs, const PageDrawing& page)
{
    Pieces pieces;
    std::map<PinKey, const PinPlace*> pinOf;
    for (const PartDrawing& part : page.parts) {
        for (const PinPlace& pin : part.pins) {
            pieces.Add(KeyOf(pin));
            pinOf.emplace(KeyOf(pin), &pin);
        }
    }
    const std::map<std::string, std::vector<const PinPlace*>> byNet = DrawnPinsByNet(inputs, page, pieces);
    auto lanes = JoinLanes(page, pinOf, pieces);
    if (auto* refusal = std::get_if<SchErrorInfo>(&lanes)) {
        return std::move(*refusal);
    }
    const auto& laneOf = std::get<std::map<PinKey, const Lane*>>(lanes);
    PagePieces result;
    for (const auto& [net, pins] : byNet) {
        std::map<PinKey, DrawnPiece> byRoot;
        for (const PinPlace* pin : pins) {
            DrawnPiece& piece = byRoot[pieces.Find(KeyOf(*pin))];
            piece.pins.push_back(pin);
            const auto lane = laneOf.find(KeyOf(*pin));
            if (piece.lane == nullptr && lane != laneOf.end()) {
                piece.lane = lane->second;
            }
        }
        std::vector<DrawnPiece>& netPieces = result[net];
        for (auto& entry : byRoot) {
            netPieces.push_back(std::move(entry.second));
        }
    }
    return result;
}

std::vector<DrawnItem> FinishItems(const SheetInputs& inputs, const PageDrawing& page,
                                   const PagePieces& pieces)
{
    std::vector<DrawnItem> items = page.items;
    for (const PartDrawing& part : page.parts) {
        items.insert(items.end(), part.items.begin(), part.items.end());
    }
    for (const Lane& lane : page.lanes) {
        items.push_back(WireItem(inputs.sheet, lane.net, lane.fromNm,
                                 Step(lane.fromNm, lane.way, lane.lastSteps * k_gridNm)));
    }
    for (const auto& [net, netPieces] : pieces) {
        AddLabels(inputs, netPieces, items);
    }
    return CanonicalNets(inputs, page, std::move(items));
}

} // namespace perfboard::schematic::tidy_detail
