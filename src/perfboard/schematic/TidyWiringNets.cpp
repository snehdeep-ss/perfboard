// The wiring's input (M8b2-T6a-2, T2.9b W1 to W3): the nets the router is given, their pieces with their
// terminals, their label pins and groups, the router's grid of the page, and B577's count. See
// TidyWiring.hpp.

#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/PartRoles.hpp"
#include "perfboard/schematic/TidyWiring.hpp"

#include <algorithm>
#include <format>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace perfboard::schematic::tidy_detail {

namespace {

// W3: the group of a net whose pins lie in more than one block: after every block's.
constexpr std::int32_t k_betweenBlocks = std::numeric_limits<std::int32_t>::max();

bool IsAnchor(const SheetInputs& inputs, const std::string& refdes)
{
    return std::ranges::find(inputs.roles->anchors, refdes) != inputs.roles->anchors.end();
}

// The symbol item a pin is drawn on, as KiCad counts exits (one per symbol, each unit one): "R1:1".
std::string SymbolOf(const PinPlace& pin)
{
    return std::format("{}:{}", pin.pin.refdes, pin.unit);
}

PointNm StepsOut(const PinPlace& pin, const std::int32_t steps)
{
    return Step(pin.atNm, pin.outward, steps * k_gridNm);
}

// A lane's piece (W2): its lane wire through the attach pin's room is closed to its own net (rule 8), the
// lane past the room may take a tee; its terminals are the free end of an open lane and every point of the
// lane past the room that no tap's stub meets, leaving at right angles either way.
void AddLane(const Lane& lane, NetPiece& out)
{
    const auto along = [&lane](const std::int32_t steps) {
        return Step(lane.fromNm, lane.way, steps * k_gridNm);
    };
    out.stubs.push_back({lane.fromNm, along(lane.roomSteps)});
    if (lane.lastSteps > lane.roomSteps) {
        out.wires.push_back({along(lane.roomSteps), along(lane.lastSteps)});
    }
    if (!lane.isClosed) {
        out.terminals.push_back({along(lane.lastSteps), lane.way});
    }
    std::set<PointNm> tapEnds;
    for (const WireNm& stub : out.stubs) {
        tapEnds.insert(stub.bNm);
    }
    const Direction left = TurnDirection(lane.way, SymbolTurn{1, false});
    for (std::int32_t steps = lane.roomSteps + 1; steps < lane.lastSteps; ++steps) {
        if (!tapEnds.contains(along(steps))) {
            out.terminals.push_back({along(steps), left});
            out.terminals.push_back({along(steps), Opposite(left)});
        }
    }
}

// W2: one piece for the router. A lone pin's wire leaves along its lane from the end of its room (an
// anchor's: its lane wire through the room is drawn by rule) or of its stub (a small part's).
NetPiece RouterPiece(const SheetInputs& inputs, const DrawnPiece& piece, const std::int32_t id)
{
    NetPiece out;
    out.id = id;
    for (const PinPlace* pin : piece.pins) {
        out.pins.push_back({pin->pin, pin->atNm, SymbolOf(*pin)});
        if (pin->kind == PinKind::k_Room) {
            for (std::int32_t step = 1; step <= pin->roomSteps; ++step) {
                out.roomPoints.push_back(StepsOut(*pin, step));
            }
        } else if (pin->kind == PinKind::k_Joined && pin->stubSteps > 0) {
            out.stubs.push_back({pin->atNm, StepsOut(*pin, pin->stubSteps)});
        }
    }
    if (piece.lane != nullptr) {
        AddLane(*piece.lane, out);
        return out;
    }
    const auto lone = std::ranges::find(piece.pins, PinKind::k_Room, &PinPlace::kind);
    if (lone != piece.pins.end()) {
        const PinPlace& pin = **lone;
        const PointNm end = StepsOut(pin, IsAnchor(inputs, pin.pin.refdes) ? pin.roomSteps : pin.labelSteps);
        out.stubs.push_back({pin.atNm, end});
        out.terminals.push_back({end, pin.outward});
    }
    return out;
}

bool IsStaggered(const DrawnPiece& piece)
{
    return std::ranges::any_of(piece.pins, &PinPlace::isStaggered);
}

// T2.9b W5 point 1's order of anchors: first those that are not the home of a small part on the net, then the
// one with more pins, then the lower reference (natural order).
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): a net, then a comparison's two sides
bool AnchorFirst(const SheetInputs& inputs, const std::string& net, const std::string& a,
                 const std::string& b)
{
    const auto isHomeOnNet = [&inputs, &net](const std::string& anchor) {
        return std::ranges::any_of(inputs.roles->small, [&](const SmallPart& small) {
            if (small.home != anchor) {
                return false;
            }
            const Part& part = *inputs.parts.at(small.refdes);
            return std::ranges::any_of(part.pins, [&](const Pin& pin) {
                const auto found = inputs.facts->netOf.find(PinRef{small.refdes, pin.number});
                return found != inputs.facts->netOf.end() && found->second == net;
            });
        });
    };
    if (isHomeOnNet(a) != isHomeOnNet(b)) {
        return !isHomeOnNet(a);
    }
    const std::size_t pinsA = inputs.parts.at(a)->pins.size();
    const std::size_t pinsB = inputs.parts.at(b)->pins.size();
    if (pinsA != pinsB) {
        return pinsA > pinsB;
    }
    return NaturalRefLess(a, b);
}

// W5 point 1: the net's label pin, chosen before any wire: of its anchor pins, by AnchorFirst, then the lower
// pin by PinRef; with no anchor pin, its first pin by PinRef.
PinRef LabelPinOf(const SheetInputs& inputs, const std::string& net,
                  const std::vector<const DrawnPiece*>& pieces)
{
    std::vector<PinRef> anchorPins;
    std::vector<PinRef> pins;
    for (const DrawnPiece* piece : pieces) {
        for (const PinPlace* pin : piece->pins) {
            pins.push_back(pin->pin);
            if (IsAnchor(inputs, pin->pin.refdes)) {
                anchorPins.push_back(pin->pin);
            }
        }
    }
    if (anchorPins.empty()) {
        return *std::ranges::min_element(pins);
    }
    return *std::ranges::min_element(anchorPins, [&](const PinRef& a, const PinRef& b) {
        if (a.refdes != b.refdes) {
            return AnchorFirst(inputs, net, a.refdes, b.refdes);
        }
        return a < b;
    });
}

// W3: a net whose pins all lie in one block takes that block's place; any other comes after every block.
std::int32_t GroupOf(const PageDrawing& page, const std::vector<DrawnPiece>& pieces)
{
    std::set<std::int32_t> blocks;
    for (const DrawnPiece& piece : pieces) {
        for (const PinPlace* pin : piece.pins) {
            const auto found = page.blockOf.find(pin->pin.refdes);
            blocks.insert(found == page.blockOf.end() ? k_betweenBlocks : found->second);
        }
    }
    return blocks.size() == 1 ? *blocks.begin() : k_betweenBlocks;
}

} // namespace

bool IsAnchorPin(const SheetInputs& inputs, const PinPlace& pin)
{
    return IsAnchor(inputs, pin.pin.refdes);
}

bool AnchorPinFirst(const SheetInputs& inputs, const std::string& net, const PinPlace& a, const PinPlace& b)
{
    if (a.pin.refdes != b.pin.refdes) {
        return AnchorFirst(inputs, net, a.pin.refdes, b.pin.refdes);
    }
    return a.pin < b.pin;
}

SheetNets PlanNets(const SheetInputs& inputs, const PageDrawing& page, const PagePieces& pieces,
                   const std::map<std::string, std::set<PinRef>>& notCarriers)
{
    SheetNets nets;
    for (const auto& [name, netPieces] : pieces) {
        NetPieces known;
        if (const auto tried = notCarriers.find(name); tried != notCarriers.end()) {
            known.notCarriers = tried->second;
        }
        for (const DrawnPiece& piece : netPieces) {
            (IsStaggered(piece) ? known.kept : known.routed).push_back(&piece);
        }
        if (known.routed.size() < 2) {
            continue;
        }
        NetToRoute net;
        net.name = name;
        net.group = GroupOf(page, netPieces);
        known.labelPin = LabelPinOf(inputs, name, known.routed);
        net.labelPin = known.labelPin;
        for (std::size_t id = 0; id < known.routed.size(); ++id) {
            net.pieces.push_back(RouterPiece(inputs, *known.routed[id], static_cast<std::int32_t>(id)));
        }
        nets.toRoute.push_back(std::move(net));
        nets.pieces.emplace(name, std::move(known));
    }
    return nets;
}

std::optional<Box> ExactWallOf(const DrawnItem& item)
{
    switch (item.kind) {
    case DrawnKind::k_PowerSymbol:
        return PowerBodyBoxNm(item.text, item.aNm, item.direction);
    case DrawnKind::k_PwrFlag:
        return PwrFlagBodyBoxNm(item.aNm, item.direction);
    case DrawnKind::k_NoConnect:
        return NoConnectBoxNm(item.aNm);
    case DrawnKind::k_Field:
    case DrawnKind::k_Title:
    case DrawnKind::k_SheetSymbol:
        return Box{item.aNm, item.bNm};
    case DrawnKind::k_Wire:
    case DrawnKind::k_Junction:
    case DrawnKind::k_GlobalLabel:
    case DrawnKind::k_LocalLabel:
    case DrawnKind::k_Symbol: // its body box comes from the part's drawing
        return std::nullopt;
    }
    return std::nullopt;
}

RoutingGrid GridOfPage(const PageDrawing& page, const PageSize size, const std::vector<DrawnItem>& labelled)
{
    RoutingGrid grid(size);
    for (const PartDrawing& part : page.parts) {
        for (const auto& [unit, box] : part.bodyBoxes) {
            grid.AddWall(box);
        }
        for (const PinPlace& pin : part.pins) {
            grid.AddConnectionPoint(pin.atNm, pin.net); // an open pin's empty net is another net to every net
            if (pin.kind == PinKind::k_Room) {
                for (std::int32_t step = 1; step <= pin.roomSteps; ++step) {
                    grid.Reserve(StepsOut(pin, step), pin.net);
                }
            }
        }
    }
    for (const DrawnItem& item : labelled) {
        switch (item.kind) {
        case DrawnKind::k_Wire:
            grid.AddWire(item.text, item.aNm, item.bNm);
            break;
        case DrawnKind::k_Junction:
        case DrawnKind::k_PowerSymbol:
        case DrawnKind::k_PwrFlag:
            grid.AddConnectionPoint(item.aNm, item.text);
            break;
        case DrawnKind::k_GlobalLabel:
        case DrawnKind::k_LocalLabel:
            grid.AddConnectionPoint(item.aNm, item.text);
            grid.AddLabelBox(
                LabelBoxNm(item.kind == DrawnKind::k_GlobalLabel, item.text, item.aNm, item.direction),
                item.text);
            break;
        case DrawnKind::k_NoConnect:
        case DrawnKind::k_Field:
        case DrawnKind::k_Title:
        case DrawnKind::k_SheetSymbol:
        case DrawnKind::k_Symbol: // its body box and pins come from the part's drawing above
            break;
        }
        if (const std::optional<Box> wall = ExactWallOf(item)) {
            const bool isText = item.kind == DrawnKind::k_Field || item.kind == DrawnKind::k_Title ||
                                item.kind == DrawnKind::k_SheetSymbol;
            grid.AddWall(isText ? RoundedOut(*wall) : *wall); // rule 2: a text box rounded out to the grid
        }
    }
    return grid;
}

std::int32_t CountSharedRoomPoints(const std::vector<NetToRoute>& nets)
{
    std::map<PointNm, std::int32_t> rooms;
    for (const NetToRoute& net : nets) {
        for (const NetPiece& piece : net.pieces) {
            for (const PointNm point : piece.roomPoints) {
                ++rooms[point];
            }
        }
    }
    return static_cast<std::int32_t>(
        std::ranges::count_if(rooms, [](const auto& entry) { return entry.second > 1; }));
}

} // namespace perfboard::schematic::tidy_detail
