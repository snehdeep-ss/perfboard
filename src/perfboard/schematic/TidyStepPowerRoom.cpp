// The step-by-step drawing places a changed net's power symbol again (M8b2-T8d; T2.11 rule 5d, the lead's
// rule of 2026-11-28): a power symbol made again at an old pin that does not fit the room the old one had
// goes further out along its pin's lane or some rows aside on a longer stub, then to the nearest free place
// the wiring search reaches, with its Value text clear of everything. Rule 5b's places and search are used
// again (SearchPlaces, TidyStepRoom.hpp); A13's ways and Value forms are the at-once rule's. And a changed
// part's shown fields that fit neither where they stand nor at A6's places take the next free place of A6's
// list. See TidyStep.hpp.

#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/TidyShapes.hpp"
#include "perfboard/schematic/TidyStep.hpp"
#include "perfboard/schematic/TidyStepRoom.hpp"
#include "perfboard/schematic/TidyUnit.hpp"
#include "perfboard/schematic/TidyWiring.hpp"
#include "perfboard/schematic/WireTree.hpp"

#include <algorithm>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::schematic::tidy_detail {

namespace {

// The net a candidate's points and boxes get on the canvas: no other item's, so it touches nothing, not even
// an item of its own net (a new item that met an old one would change how KiCad joins it).
std::string CandidateNet(const std::string& net)
{
    return "#placed-again:" + net;
}

// The places of `places` (rule 5b's), each point once, with every way a wire may arrive at it (LabelSpot's
// `runs`: the way the last wire step moves, so the step before it is EntryOf). None where the search starts.
std::vector<LabelSpot> PowerSpots(const PinPlace& pin, const std::vector<LabelSpot>& places)
{
    std::vector<LabelSpot> spots;
    std::set<PointNm> seen;
    for (const LabelSpot& place : places) {
        if (!seen.insert(place.atNm).second) {
            continue;
        }
        for (const Direction arrives :
             {Direction::k_Left, Direction::k_Right, Direction::k_Up, Direction::k_Down}) {
            const LabelSpot spot{place.atNm, arrives};
            if (!IsWhereTheSearchStarts(pin, spot.atNm) && !IsWhereTheSearchStarts(pin, EntryOf(spot))) {
                spots.push_back(spot);
            }
        }
    }
    return spots;
}

// The ways the symbol may point at `spot`: A13's (PowerWays), never back over the wire that reaches it.
std::vector<Direction> WaysAt(const PinPlace& pin, const LabelSpot& spot)
{
    std::vector<Direction> ways = PowerWays(pin);
    std::erase(ways, Opposite(spot.runs));
    return ways;
}

// The power symbol, its Value field and its wires (in KiCad's form) at `spot` pointing `way`, its Value in
// `form`: the pin's stub to the search's start, the search's wires, the turn-in step.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the symbol and its Value, named at every call
std::vector<DrawnItem> ItemsAt(const PinPlace& pin, const DrawnItem& symbol, const DrawnItem& value,
                               const LabelSpot& spot, const std::vector<WireNm>& found, const Direction way,
                               const ValueForm form)
{
    std::vector<WireNm> wires{{pin.atNm, Step(pin.atNm, pin.outward, k_stubSteps * k_gridNm)}};
    wires.insert(wires.end(), found.begin(), found.end());
    wires.push_back({EntryOf(spot), spot.atNm});
    const NetWires canonical =
        CanonicalWires(wires, {ExitPin{std::format("{}:{}", pin.pin.refdes, pin.unit), pin.atNm}});
    std::vector<DrawnItem> items;
    items.reserve(canonical.wires.size() + 2);
    for (const WireNm& wire : canonical.wires) {
        items.push_back(WireItem(symbol.sheet, symbol.text, wire.aNm, wire.bNm));
    }
    DrawnItem power = symbol;
    power.aNm = spot.atNm;
    power.direction = way;
    items.push_back(std::move(power));
    const Box box = PowerValueBoxNm(symbol.text, spot.atNm, way, form);
    DrawnItem field = value;
    field.aNm = box.minNm;
    field.bNm = box.maxNm;
    items.push_back(std::move(field));
    return items;
}

// Whether `items` stand free on `canvas`: every point and box of theirs (but the pin's own end) clashes with
// nothing there, and the symbol's Value text lies on none of its own wires (B923, M8b2-T8e: the canvas sees
// the candidate's items as one, so it would not find that).
bool IsFreeOn(const Canvas& canvas, const PinPlace& pin, const std::vector<DrawnItem>& items)
{
    if (IsValueOnOwnWires(items)) {
        return false;
    }
    Footprint footprint;
    for (const DrawnItem& item : items) {
        AddItemFootprint(item, CandidateNet(item.text), footprint);
    }
    std::erase_if(footprint.points, [&pin](const FootPoint& point) { return point.atNm == pin.atNm; });
    for (FootPoint& point : footprint.points) {
        point.part = pin.pin.refdes;
    }
    for (FootBox& box : footprint.boxes) {
        box.part = pin.pin.refdes;
    }
    return canvas.IsFree(footprint, {});
}

// The first drawing of the symbol at `spot` reached by `wires` that stands free: by A13's ways in order, its
// Value along its body first, else across it (FreeSymbol's order).
std::optional<std::vector<DrawnItem>> FreeAt(const Canvas& canvas, const PinPlace& pin,
                                             const DrawnItem& symbol, const DrawnItem& value,
                                             const LabelSpot& spot, const std::vector<WireNm>& wires)
{
    for (const Direction way : WaysAt(pin, spot)) {
        for (const ValueForm form : {ValueForm::k_Along, ValueForm::k_Across}) {
            std::vector<DrawnItem> items = ItemsAt(pin, symbol, value, spot, wires, way, form);
            if (IsFreeOn(canvas, pin, items)) {
                return items;
            }
        }
    }
    return std::nullopt;
}

} // namespace

bool IsValueOnOwnWires(const std::vector<DrawnItem>& items)
{
    for (const DrawnItem& value : items) {
        if (value.kind != DrawnKind::k_Field) {
            continue;
        }
        const Box box{value.aNm, value.bNm};
        for (const DrawnItem& wire : items) {
            const bool meets = wire.kind == DrawnKind::k_Wire &&
                               std::min(wire.aNm.xNm, wire.bNm.xNm) < box.maxNm.xNm &&
                               std::max(wire.aNm.xNm, wire.bNm.xNm) > box.minNm.xNm &&
                               std::min(wire.aNm.yNm, wire.bNm.yNm) < box.maxNm.yNm &&
                               std::max(wire.aNm.yNm, wire.bNm.yNm) > box.minNm.yNm;
            if (meets) {
                return true;
            }
        }
    }
    return false;
}

bool IsOnePowerSymbol(const PinPlace& pin, const std::vector<DrawnItem>& own)
{
    const std::string valueName = PowerFieldName(DrawnKind::k_PowerSymbol, pin.pin.pin);
    const auto isValue = [&valueName](const DrawnItem& item) {
        return item.kind == DrawnKind::k_Field && item.pin == valueName;
    };
    const bool isOnlyThat = std::ranges::all_of(own, [&isValue](const DrawnItem& item) {
        return item.kind == DrawnKind::k_Wire || item.kind == DrawnKind::k_PowerSymbol || isValue(item);
    });
    return pin.kind == PinKind::k_Power && isOnlyThat &&
           std::ranges::count(own, DrawnKind::k_PowerSymbol, &DrawnItem::kind) == 1 &&
           std::ranges::count_if(own, isValue) == 1;
}

std::optional<std::vector<DrawnItem>> PlacePowerAgain(const LivePage& page, const PinPlace& pin,
                                                      const std::vector<DrawnItem>& own, LabelNotMoved& why)
{
    why = LabelNotMoved::k_NotLone;
    if (!IsOnePowerSymbol(pin, own)) {
        return std::nullopt; // a PWR_FLAG or a no-connect mark is not this rule's
    }
    const auto symbol = std::ranges::find(own, DrawnKind::k_PowerSymbol, &DrawnItem::kind);
    const std::string valueName = PowerFieldName(DrawnKind::k_PowerSymbol, pin.pin.pin);
    const auto value = std::ranges::find_if(
        own, [&](const DrawnItem& item) { return item.kind == DrawnKind::k_Field && item.pin == valueName; });
    PageDrawing drawing;
    drawing.parts = page.oldParts;
    drawing.lanes = page.lanes;
    std::vector<DrawnItem> rest = page.kept;
    rest.insert(rest.end(), page.remade.begin(), page.remade.end());
    const RoutingGrid grid = GridOfPage(drawing, page.size, rest);
    const std::int32_t netId = grid.FindNetId(symbol->text);
    const Canvas canvas = CanvasOf(page, AreaOf(page.size));
    SpotTests tests;
    tests.leaves = {pin.outward, TurnedQuarter(pin.outward, 1), TurnedQuarter(pin.outward, 3)};
    tests.quickLook = [&](const LabelSpot& spot) {
        return std::ranges::any_of(WaysAt(pin, spot), [&](const Direction way) {
            return GridAllowsBox(grid, page.size, netId, spot, PowerBodyBoxNm(symbol->text, spot.atNm, way));
        });
    };
    tests.isFree = [&](const LabelSpot& spot) {
        return FreeAt(canvas, pin, *symbol, *value, spot, {}).has_value();
    };
    tests.keep = [&](const LabelSpot& spot, const std::vector<WireNm>& wires) {
        return FreeAt(canvas, pin, *symbol, *value, spot, wires);
    };
    // Further out along the pin's lane on a longer straight stub (A13's own way to make room, on the page as
    // it is): no search is needed for a straight wire. The canvas sees its grid points; MeetsAWall the wire
    // between them (B929 item 3, M8b2-T8f: a box narrower than a grid step across the lane).
    const StartWalls walls = StartWallsOf(drawing, rest, pin);
    const PointNm start = Step(pin.atNm, pin.outward, k_stubSteps * k_gridNm);
    for (std::int32_t out = k_stubSteps + 1; out <= k_stubSteps + k_placeScanSteps; ++out) {
        const LabelSpot spot{Step(pin.atNm, pin.outward, out * k_gridNm), pin.outward};
        if (MeetsAWall(walls, pin, {start, spot.atNm})) {
            break; // the lane is closed from here on
        }
        const std::vector<WireNm> straight =
            start == EntryOf(spot) ? std::vector<WireNm>{} : std::vector<WireNm>{{start, EntryOf(spot)}};
        if (std::optional<std::vector<DrawnItem>> items =
                FreeAt(canvas, pin, *symbol, *value, spot, straight)) {
            return items;
        }
    }
    return SearchPlaces(grid, walls, symbol->text, pin,
                        {SpotPass{PowerSpots(pin, StaggerSpots(pin)), true},
                         SpotPass{PowerSpots(pin, NearSpots(pin, true)), true}},
                        tests, why);
}

std::optional<std::vector<DrawnItem>> PlaceFieldsAgain(const LivePage& page, const PartDrawing& part,
                                                       const bool isTwoPins,
                                                       const std::vector<DrawnItem>& byA6)
{
    Canvas canvas = CanvasOf(page, AreaOf(page.size));
    std::vector<DrawnItem> placed;
    std::map<std::int32_t, std::size_t> indexInUnit;
    std::map<std::int32_t, std::int64_t> movedDownNm; // by unit: how far the field before went from its place
    for (const DrawnItem& field : byA6) {
        const auto pins = part.pinsBoxes.find(field.unit);
        const bool isLying =
            pins != part.pinsBoxes.end() &&
            pins->second.maxNm.xNm - pins->second.minNm.xNm > pins->second.maxNm.yNm - pins->second.minNm.yNm;
        const std::size_t index = indexInUnit[field.unit]++;
        const Direction away = FieldAway(isTwoPins, isLying, index);
        // A6 (AddFields): the third field and each after it stand one row under where the one before landed,
        // so they go as far down as it went.
        const std::int64_t downNm = index >= 2 ? movedDownNm[field.unit] : 0;
        const PointNm minNm{field.aNm.xNm, field.aNm.yNm + downNm};
        const PointNm maxNm{field.bNm.xNm, field.bNm.yNm + downNm};
        bool isPut = false;
        for (std::int32_t step = 0; step <= k_maxFieldMoveSteps && !isPut; ++step) {
            DrawnItem moved = field;
            moved.aNm = Step(minNm, away, step * k_gridNm);
            moved.bNm = Step(maxNm, away, step * k_gridNm);
            movedDownNm[field.unit] = moved.aNm.yNm - field.aNm.yNm;
            Footprint footprint;
            footprint.boxes.push_back(FootBox{Box{moved.aNm, moved.bNm}, BoxKind::k_Text, {}, part.refdes});
            if (canvas.IsFree(footprint, {})) {
                canvas.Add(footprint, {}); // the next field must clear it too
                placed.push_back(std::move(moved));
                isPut = true;
            }
        }
        if (!isPut) {
            return std::nullopt;
        }
    }
    return placed;
}

} // namespace perfboard::schematic::tidy_detail
