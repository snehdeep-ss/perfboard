// One part of the readable drawing drawn alone, with its footprint (M8b2-T6a-1). See TidyParts.hpp; one
// unit's rooms, stubs and fields are in TidyUnit.cpp, its power pins' symbols in TidyPower.cpp.

#include "perfboard/schematic/TidyParts.hpp"

#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/PowerNets.hpp"
#include "perfboard/schematic/TidyUnit.hpp"

#include <algorithm>
#include <format>
#include <utility>

namespace perfboard::schematic::tidy_detail {

namespace {

// The gap between two units of a part, in steps.
constexpr std::int32_t k_unitGapSteps = 2;

// The pins of the unit with their kinds; stacked pins (B525) must all be on one net.
std::variant<std::vector<PinPlace>, SchErrorInfo> PlacesOf(const UnitContext& context,
                                                           const SymbolGeometry& geometry,
                                                           const SymbolTurn turn,
                                                           const std::map<std::string, std::int32_t>& joined)
{
    const NetFacts& facts = *context.facts;
    std::vector<PinPlace> places;
    std::map<PointNm, std::size_t> leaderAt;
    for (const TurnedPin& turned : PinsOfUnit(geometry, context.unit, turn)) {
        PinPlace place;
        place.pin = PinRef{context.part->refdes, turned.end->number};
        place.unit = context.unit;
        place.atNm = turned.atNm;
        place.outward = turned.outward;
        const auto net = facts.netOf.find(place.pin);
        const bool isNoConnect = facts.noConnects.contains(place.pin);
        place.net = net == facts.netOf.end() || isNoConnect ? std::string() : net->second;
        const auto join = joined.find(turned.end->number);
        if (isNoConnect) {
            place.kind = PinKind::k_NoConnect;
        } else if (join != joined.end()) {
            place.kind = PinKind::k_Joined;
            place.stubSteps = join->second;
        } else if (!place.net.empty() && facts.powerNets.contains(place.net)) {
            place.kind = PinKind::k_Power;
        }
        const auto [leader, isFirst] = leaderAt.emplace(place.atNm, places.size());
        if (!isFirst) {
            const PinPlace& first = places[leader->second];
            if (place.net.empty() || place.net != first.net) {
                return Overlap(*context.part,
                               std::format("pins {} and {} end at one point and are not on one net",
                                           first.pin.pin, place.pin.pin));
            }
            place.kind = PinKind::k_Stacked;
        }
        places.push_back(std::move(place));
    }
    return places;
}

// The no-connect flags and the joined pins' stubs; a refusal when a stub meets another pin.
std::optional<SchErrorInfo> AddFlagsAndJoinedStubs(UnitContext& context, std::vector<PinPlace>& pins)
{
    for (PinPlace& pin : pins) {
        if (pin.kind == PinKind::k_NoConnect) {
            context.Put(FootBox{NoConnectBoxNm(pin.atNm), BoxKind::k_Power, NetOrOpen(pin), {}});
            DrawnItem flag = context.PinItem(DrawnKind::k_NoConnect, pin);
            flag.text.clear();
            flag.aNm = pin.atNm;
            context.out.items.push_back(std::move(flag));
        } else if (pin.kind == PinKind::k_Joined) {
            if (!StubIsFree(context, pin, pin.stubSteps)) {
                return Overlap(*context.part, std::format("pin {}'s stub meets another pin", pin.pin.pin));
            }
            PutStub(context, pin, pin.stubSteps);
        }
    }
    return std::nullopt;
}

// A5: the rooms, global labels first, so a local label beside one is the one staggered.
std::optional<SchErrorInfo> AddRooms(UnitContext& context, std::vector<PinPlace>& pins)
{
    for (const bool isGlobal : {true, false}) {
        for (PinPlace& pin : pins) {
            if (pin.kind != PinKind::k_Room || pin.isGlobal != isGlobal) {
                continue;
            }
            if (auto refusal = AddRoom(context, pin)) {
                return refusal;
            }
        }
    }
    return std::nullopt;
}

// A13: every power pin's stub and symbols. Every power pin's lane is kept while they are placed (not in the
// footprint), so no symbol lies across another power pin's way out, however long that stub grows. A stacked
// pin's flag goes on its leader's stub.
std::optional<SchErrorInfo> AddPowerPins(UnitContext& context, std::vector<PinPlace>& pins)
{
    for (const PinPlace& pin : pins) {
        if (pin.kind != PinKind::k_Power) {
            continue;
        }
        if (!StubIsFree(context, pin, k_stubSteps)) {
            return Overlap(*context.part, std::format("pin {}'s stub meets another pin", pin.pin.pin));
        }
        for (std::int32_t step = 1; step <= k_stubSteps + k_maxStubGrowSteps + k_maxFlagGapSteps; ++step) {
            context.Reserve(FootPoint{Step(pin.atNm, pin.outward, step * k_gridNm), pin.net,
                                      PointKind::k_Wire, context.part->refdes});
        }
    }
    for (PinPlace& pin : pins) {
        if (pin.kind != PinKind::k_Power) {
            continue;
        }
        const bool isFlagged = std::ranges::any_of(pins, [&](const PinPlace& other) {
            return other.atNm == pin.atNm && context.facts->flagPins.contains(other.pin);
        });
        if (auto refusal = AddPower(context, pin, isFlagged)) {
            return refusal;
        }
    }
    return std::nullopt;
}

std::variant<UnitDrawing, SchErrorInfo> DrawUnit(UnitContext& context, const SymbolGeometry& geometry,
                                                 const SymbolTurn turn,
                                                 const std::map<std::string, std::int32_t>& joined)
{
    auto read = PlacesOf(context, geometry, turn, joined);
    if (auto* refusal = std::get_if<SchErrorInfo>(&read)) {
        return std::move(*refusal);
    }
    auto& pins = std::get<std::vector<PinPlace>>(read);
    context.out.bodyBox = BodyBoxNm(geometry, context.unit, turn);
    context.out.pinsBox = PinsBoxNm(geometry, context.unit, turn);
    context.Put(FootBox{context.out.bodyBox, BoxKind::k_Body, {}, context.part->refdes});
    for (PinPlace& pin : pins) {
        pin.isGlobal = context.facts->crossSheetNets.contains(pin.net);
        if (pin.kind != PinKind::k_Stacked) {
            context.Put(FootPoint{pin.atNm, NetOrOpen(pin), PointKind::k_PinEnd, context.part->refdes});
        }
    }
    std::optional<SchErrorInfo> refusal = AddFlagsAndJoinedStubs(context, pins);
    refusal = refusal ? refusal : AddRooms(context, pins);
    refusal = refusal ? refusal : AddFields(context);
    refusal = refusal ? refusal : AddPowerPins(context, pins);
    if (refusal) {
        return *std::move(refusal);
    }
    context.out.pins = std::move(pins);
    return std::move(context.out);
}

} // namespace

NetFacts FactsOfDesign(const Design& design)
{
    NetFacts facts;
    std::map<std::string, std::string> sheetOf;
    for (const Part& part : design.parts) {
        sheetOf.emplace(part.refdes, part.sheet);
    }
    for (const Net& net : design.nets) {
        std::set<std::string> sheets;
        for (const PinRef& pin : net.pins) {
            facts.netOf.emplace(pin, net.name);
            const auto sheet = sheetOf.find(pin.refdes);
            sheets.insert(sheet == sheetOf.end() ? std::string() : sheet->second);
        }
        if (sheets.size() > 1) {
            facts.crossSheetNets.insert(net.name);
        }
    }
    for (const PowerNet& power : FindPowerNets(design)) {
        facts.powerNets.insert(power.name);
        if (power.needsPwrFlag && !power.feedPins.empty()) {
            facts.flagPins.insert(power.feedPins.front());
        }
    }
    facts.noConnects.insert(design.noConnectPins.begin(), design.noConnectPins.end());
    return facts;
}

std::string OpenNetOf(const PinRef& pin)
{
    return "?" + pin.ToText();
}

std::variant<PartDrawing, SchErrorInfo> DrawPartAlone(const NetFacts& facts, const Part& part,
                                                      const SymbolGeometry& geometry, const SymbolTurn turn,
                                                      const std::map<std::string, std::int32_t>& joined,
                                                      const std::optional<Direction> fieldRow)
{
    PartDrawing drawing;
    drawing.refdes = part.refdes;
    drawing.sheet = part.sheet;
    drawing.turn = turn;
    Canvas canvas;
    for (const std::int32_t unit : geometry.units) {
        UnitContext context;
        context.facts = &facts;
        context.part = &part;
        context.unit = unit;
        context.fieldRow = fieldRow;
        auto drawn = DrawUnit(context, geometry, turn, joined);
        if (auto* refusal = std::get_if<SchErrorInfo>(&drawn)) {
            return std::move(*refusal);
        }
        auto& unitDrawing = std::get<UnitDrawing>(drawn);
        PointNm origin{};
        const std::optional<Box> placed = canvas.Bounds();
        const std::optional<Box> own = unitDrawing.footprint.Bounds();
        if (placed && own) {
            origin.xNm = RoundUpToGrid(placed->maxNm.xNm + (k_unitGapSteps * k_gridNm) - own->minNm.xNm);
            while (!canvas.IsFree(unitDrawing.footprint, origin)) {
                origin.xNm += k_gridNm;
            }
        }
        canvas.Add(unitDrawing.footprint, origin);
        drawing.unitOrigins.emplace(unit, origin);
        DrawnItem symbol;
        symbol.kind = DrawnKind::k_Symbol;
        symbol.sheet = part.sheet;
        symbol.owner = part.refdes;
        symbol.unit = unit;
        symbol.text = part.libId;
        symbol.aNm = origin;
        symbol.turn = turn;
        drawing.items.push_back(std::move(symbol));
        PartDrawing moved;
        moved.items = std::move(unitDrawing.items);
        moved.pins = std::move(unitDrawing.pins);
        moved.footprint = std::move(unitDrawing.footprint);
        moved.bodyBoxes.emplace(unit, unitDrawing.bodyBox);
        moved.pinsBoxes.emplace(unit, unitDrawing.pinsBox);
        MovePart(moved, origin);
        drawing.items.insert(drawing.items.end(), moved.items.begin(), moved.items.end());
        drawing.pins.insert(drawing.pins.end(), moved.pins.begin(), moved.pins.end());
        drawing.footprint.Append(moved.footprint);
        drawing.bodyBoxes.insert(moved.bodyBoxes.begin(), moved.bodyBoxes.end());
        drawing.pinsBoxes.insert(moved.pinsBoxes.begin(), moved.pinsBoxes.end());
        drawing.staggeredPairs += unitDrawing.staggeredPairs;
    }
    return drawing;
}

const PinPlace* LeaderOf(const PartDrawing& drawing, const std::string& number)
{
    const auto found =
        std::ranges::find(drawing.pins, number, [](const PinPlace& pin) { return pin.pin.pin; });
    if (found == drawing.pins.end() || found->kind != PinKind::k_Stacked) {
        return found == drawing.pins.end() ? nullptr : &*found;
    }
    const auto leader = std::ranges::find_if(drawing.pins, [&found](const PinPlace& pin) {
        return pin.unit == found->unit && pin.atNm == found->atNm && pin.kind != PinKind::k_Stacked;
    });
    return leader == drawing.pins.end() ? nullptr : &*leader;
}

void MovePart(PartDrawing& drawing, const PointNm by)
{
    for (DrawnItem& item : drawing.items) {
        item.aNm = Plus(item.aNm, by);
        if (item.kind == DrawnKind::k_Wire || item.kind == DrawnKind::k_Field ||
            item.kind == DrawnKind::k_Title) {
            item.bNm = Plus(item.bNm, by);
        }
    }
    for (PinPlace& pin : drawing.pins) {
        pin.atNm = Plus(pin.atNm, by);
    }
    for (auto& [unit, origin] : drawing.unitOrigins) {
        origin = Plus(origin, by);
    }
    for (FootPoint& point : drawing.footprint.points) {
        point.atNm = Plus(point.atNm, by);
    }
    for (FootBox& box : drawing.footprint.boxes) {
        box.box = Moved(box.box, by);
    }
    for (auto& [unit, box] : drawing.bodyBoxes) {
        box = Moved(box, by);
    }
    for (auto& [unit, box] : drawing.pinsBoxes) {
        box = Moved(box, by);
    }
}

} // namespace perfboard::schematic::tidy_detail
