// The step-by-step drawing's items made again at an old pin or part (M8b2-T7, T2.11 T7 rules 1 and 5): a
// pin whose net turned into a power net (or whose no-connect mark changed) gets its power symbol, PWR_FLAG
// and their Value fields by A13 on its stub, "inside the room it had"; a part whose shown fields changed
// keeps them where they stand with their new texts; a renamed power net's Value fields grow with its name.
// Each is checked against the live page; where it meets an item kept there, the refusal (SHEET_FULL) says
// which of its items meets what (M8b2-T8d). See TidyStep.hpp.

#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/SchematicRelayout.hpp"
#include "perfboard/schematic/TidyLayout.hpp"
#include "perfboard/schematic/TidyStep.hpp"

#include <algorithm>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::schematic::tidy_detail {

namespace {

// One remade set's points and boxes, its own part's body and pins never against it.
Footprint RemadeFootprint(const LivePage& page, const PinRef& pin, const std::vector<DrawnItem>& items)
{
    Footprint footprint;
    for (const DrawnItem& item : items) {
        AddItemFootprint(item, item.text, footprint);
    }
    std::erase_if(footprint.points, [&](const FootPoint& point) {
        return std::ranges::any_of(page.oldParts, [&](const PartDrawing& part) {
            return std::ranges::any_of(part.pins,
                                       [&](const PinPlace& place) { return place.atNm == point.atNm; });
        });
    });
    for (FootBox& box : footprint.boxes) {
        box.part = pin.refdes;
    }
    for (FootPoint& point : footprint.points) {
        point.part = pin.refdes;
    }
    return footprint;
}

// A part's fields where they stand, with their new texts, do not fit: their second form (every field at its
// A6 place), if that fits, takes their place in page.remade. The footprint of what stays.
Footprint TryFieldsByA6(const Canvas& canvas, LivePage& page, const PinRef& pin,
                        const std::vector<DrawnItem>& items,
                        const std::map<PinRef, std::vector<DrawnItem>>& ownItems, Footprint footprint)
{
    const auto byA6 = ownItems.find(PinRef{pin.refdes, std::string(k_fieldsByA6)});
    if (pin.pin != k_fields || byA6 == ownItems.end() || canvas.IsFree(footprint, {})) {
        return footprint;
    }
    Footprint second = RemadeFootprint(page, pin, byA6->second);
    if (!canvas.IsFree(second, {})) {
        return footprint;
    }
    std::erase_if(page.remade,
                  [&items](const DrawnItem& item) { return std::ranges::find(items, item) != items.end(); });
    page.remade.insert(page.remade.end(), byA6->second.begin(), byA6->second.end());
    return second;
}

// An item of the page in a caller's words.
std::string ItemWords(const DrawnItem& item)
{
    switch (item.kind) {
    case DrawnKind::k_Field:
        if (item.pin.starts_with("power ") || item.pin.starts_with("flag ")) {
            return std::format(R"(the Value text "{}" of the {} at {}.{})", item.text,
                               item.pin.starts_with("power ") ? "power symbol" : "PWR_FLAG", item.owner,
                               item.pin.substr(item.pin.find(' ') + 1));
        }
        return std::format("the field {}.{}", item.owner, item.pin);
    case DrawnKind::k_GlobalLabel:
    case DrawnKind::k_LocalLabel:
        return std::format(R"(the label of net "{}" at {}.{})", item.text, item.owner, item.pin);
    case DrawnKind::k_PowerSymbol:
        return std::format(R"(the power symbol of net "{}" at {}.{})", item.text, item.owner, item.pin);
    case DrawnKind::k_PwrFlag:
        return std::format("the PWR_FLAG at {}.{}", item.owner, item.pin);
    case DrawnKind::k_NoConnect:
        return std::format("the no-connect mark at {}.{}", item.owner, item.pin);
    case DrawnKind::k_Wire:
        return std::format(R"(a wire of net "{}")", item.text);
    case DrawnKind::k_Junction:
        return std::format(R"(a junction of net "{}")", item.text);
    case DrawnKind::k_Title:
        return std::format(R"(the group title "{}")", item.text);
    case DrawnKind::k_SheetSymbol:
        return std::format(R"(the sheet symbol of "{}")", item.owner);
    case DrawnKind::k_Symbol:
        return "the symbol of " + item.owner;
    }
    return "an item";
}

// One of a pin's or part's own items made again, in words ("its power symbol").
std::string OwnWords(const DrawnItem& item)
{
    switch (item.kind) {
    case DrawnKind::k_PowerSymbol:
        return "its power symbol";
    case DrawnKind::k_PwrFlag:
        return "its PWR_FLAG";
    case DrawnKind::k_Wire:
        return "its stub";
    case DrawnKind::k_NoConnect:
        return "its no-connect mark";
    case DrawnKind::k_Field:
        if (item.pin.starts_with("power ")) {
            return "its power symbol's Value text";
        }
        return item.pin.starts_with("flag ") ? "its PWR_FLAG's Value text" : "its field " + item.pin;
    case DrawnKind::k_GlobalLabel:
    case DrawnKind::k_LocalLabel:
    case DrawnKind::k_Junction:
    case DrawnKind::k_Title:
    case DrawnKind::k_SheetSymbol:
    case DrawnKind::k_Symbol: // never a pin's own item made again; named by its kind
        break;
    }
    return "its " + std::string(ToString(item.kind));
}

// What stands on the live page, each thing in words with its footprint, in the canvas's order.
struct Obstacle
{
    std::string words;
    Footprint footprint;
};
std::vector<Obstacle> ObstaclesOf(const LivePage& page)
{
    std::vector<Obstacle> obstacles;
    for (const DrawnItem& item : page.kept) {
        Obstacle obstacle{ItemWords(item), {}};
        AddItemFootprint(item, OldNet(item.text), obstacle.footprint);
        obstacles.push_back(std::move(obstacle));
    }
    for (const PartDrawing& part : page.oldParts) {
        for (const auto& [unit, box] : part.bodyBoxes) {
            Obstacle obstacle{"the body of " + part.refdes, {}};
            obstacle.footprint.boxes.push_back(FootBox{box, BoxKind::k_Body, {}, part.refdes});
            obstacles.push_back(std::move(obstacle));
        }
    }
    Obstacle walls{"the edge of the page's drawing area", {}};
    AddWalls(AreaOf(page.size), walls.footprint);
    obstacles.push_back(std::move(walls));
    return obstacles;
}

// Which of `items` does not fit and what it meets: "its power symbol meets the field R1.Value".
std::string WhyItDoesNotFit(const std::vector<Obstacle>& obstacles, const LivePage& page, const PinRef& pin,
                            const std::vector<DrawnItem>& items)
{
    for (const DrawnItem& item : items) {
        const Footprint own = RemadeFootprint(page, pin, {item});
        for (const Obstacle& obstacle : obstacles) {
            Canvas alone;
            alone.Add(obstacle.footprint, {});
            if (!alone.IsFree(own, {})) {
                return std::format("{} meets {}", OwnWords(item), obstacle.words);
            }
        }
    }
    return "what it meets is not found";
}

// Why rule 5d did not place a pin's power symbol again, as the refusal's last words ("" when the rule is
// not for it: a PWR_FLAG, a no-connect mark, a part's fields).
std::string NotPlacedWords(const LabelNotMoved why)
{
    switch (why) {
    case LabelNotMoved::k_NotLone:
        return {};
    case LabelNotMoved::k_NoPlace:
        return "; not placed elsewhere: the wiring search reaches no free place for its power symbol and its "
               "Value text from the pin";
    case LabelNotMoved::k_FailsChecks:
        return "; not placed elsewhere: each free place the wiring search reached for its power symbol has "
               "its wire meet another item";
    case LabelNotMoved::k_WireMeetsAWall:
        return "; not placed elsewhere: each place the wiring search reached for its power symbol has its "
               "wire cross a box of the page";
    }
    return {};
}

// What of a pin checked after the one rule 5d places again can never move, and so must stay on the page that
// placement sees (M8b2-T8e): of a pin rule 5d may place again (IsOnePowerSymbol) its stub, from the pin's end
// to where rule 5d's own wire would start (its symbol and Value text may still move); of any other pin every
// own item (a PWR_FLAG, a no-connect mark: rule 5d does not move them). A part's fields are never asked for
// (PlaceAgain skips them, B929 item 1, M8b2-T8f): rule 5d moves fields too.
std::vector<DrawnItem> FixedPartOf(const LivePage& page, const PinRef& pin,
                                   const std::vector<DrawnItem>& items)
{
    const auto part = std::ranges::find(page.oldParts, pin.refdes, &PartDrawing::refdes);
    const PinPlace* place = part == page.oldParts.end() ? nullptr : LeaderOf(*part, pin.pin);
    if (place == nullptr || !IsOnePowerSymbol(*place, items)) {
        return items;
    }
    const auto symbol = std::ranges::find(items, DrawnKind::k_PowerSymbol, &DrawnItem::kind);
    return {WireItem(symbol->sheet, symbol->text, place->atNm,
                     Step(place->atNm, place->outward, k_stubSteps * k_gridNm))};
}

// T2.11 rule 5d (M8b2-T8d) for the own items `items` of an old pin or part (`pin`) that do not fit the room
// they had: a power pin's symbol placed again (PlacePowerAgain), or a part's fields at the next free places
// of A6's list (PlaceFieldsAgain), on the page as CheckRemade sees it so far: the own items of the pins
// checked after it are left out, as CheckRemade's own canvas leaves them out, but for what of them can never
// move (FixedPartOf, M8b2-T8e: a place over a later pin's stub would only refuse that pin; a later part's
// fields are not among it, as rule 5d may move them in their turn: B929 item 1, M8b2-T8f); the items in
// page.remade swapped for the new ones. The new items, or nullopt (page.remade as it was), with `notPlaced`
// saying why ("" when the rule is not for them: a PWR_FLAG, a no-connect mark).
std::optional<std::vector<DrawnItem>> PlaceAgain(const SheetInputs& inputs, LivePage& page, const PinRef& pin,
                                                 const std::map<PinRef, std::vector<DrawnItem>>& ownItems,
                                                 std::string& notPlaced)
{
    const std::vector<DrawnItem>& items = ownItems.at(pin);
    std::vector<DrawnItem> notYet;
    std::vector<DrawnItem> fixed;
    for (auto entry = ownItems.upper_bound(pin); entry != ownItems.end(); ++entry) {
        notYet.insert(notYet.end(), entry->second.begin(), entry->second.end());
        if (entry->first.pin != k_fieldsByA6 && entry->first.pin != k_fields) {
            const std::vector<DrawnItem> stays = FixedPartOf(page, entry->first, entry->second);
            fixed.insert(fixed.end(), stays.begin(), stays.end());
        }
    }
    LivePage seen = page;
    std::erase_if(seen.remade, [&](const DrawnItem& item) {
        return std::ranges::find(items, item) != items.end() ||
               std::ranges::find(notYet, item) != notYet.end();
    });
    seen.remade.insert(seen.remade.end(), fixed.begin(), fixed.end());
    const auto part = std::ranges::find(page.oldParts, pin.refdes, &PartDrawing::refdes);
    if (part == page.oldParts.end()) {
        return std::nullopt;
    }
    std::optional<std::vector<DrawnItem>> placed;
    if (pin.pin == k_fields) {
        const auto byA6 = ownItems.find(PinRef{pin.refdes, std::string(k_fieldsByA6)});
        const auto designPart = inputs.parts.find(pin.refdes);
        if (byA6 != ownItems.end() && designPart != inputs.parts.end()) {
            placed = PlaceFieldsAgain(seen, *part, designPart->second->pins.size() == 2, byA6->second);
            notPlaced =
                "; not placed elsewhere: no free place among those a fresh layout would give its fields";
        }
    } else if (const PinPlace* place = LeaderOf(*part, pin.pin); place != nullptr) {
        LabelNotMoved why = LabelNotMoved::k_NotLone;
        placed = PlacePowerAgain(seen, *place, items, why);
        notPlaced = NotPlacedWords(why);
    }
    if (placed) {
        std::erase_if(page.remade, [&items](const DrawnItem& item) {
            return std::ranges::find(items, item) != items.end();
        });
        page.remade.insert(page.remade.end(), placed->begin(), placed->end());
    }
    return placed;
}

} // namespace

std::optional<SchErrorInfo> CheckRemade(const SheetInputs& inputs, LivePage& page,
                                        const std::map<PinRef, std::vector<DrawnItem>>& ownItems)
{
    if (ownItems.empty()) {
        return std::nullopt;
    }
    std::vector<Obstacle> obstacles = ObstaclesOf(page);
    Canvas canvas;
    for (const Obstacle& obstacle : obstacles) {
        canvas.Add(obstacle.footprint, {});
    }
    for (const auto& [pin, items] : ownItems) {
        if (pin.pin == k_fieldsByA6) {
            continue; // the fields' second form, tried by TryFieldsByA6
        }
        Footprint footprint =
            TryFieldsByA6(canvas, page, pin, items, ownItems, RemadeFootprint(page, pin, items));
        if (!canvas.IsFree(footprint, {})) {
            const std::string why = WhyItDoesNotFit(obstacles, page, pin, items);
            std::string notPlaced;
            const std::optional<std::vector<DrawnItem>> placed =
                PlaceAgain(inputs, page, pin, ownItems, notPlaced);
            if (!placed) {
                const bool isFields = pin.pin == k_fields;
                return SchErrorInfo{
                    std::string(draw_error_code::k_sheetFull),
                    std::format(
                        R"({} on the page of sheet "{}" is drawn again for its change, and what it shows )"
                        "now (its power symbol or flag, or its fields) does not fit the room it had: {}{}",
                        isFields ? "the fields of " + pin.refdes : "pin " + pin.ToText(), inputs.sheet, why,
                        notPlaced),
                    "leave this change out, and it keeps what it shows now. " + RelayoutNote(inputs.sheet)};
            }
            footprint = RemadeFootprint(page, pin, *placed);
        }
        canvas.Add(footprint, {}); // the next pin's items must clear these too
        obstacles.push_back(Obstacle{pin.pin == k_fields ? "the fields of " + pin.refdes
                                                         : "the items made again at pin " + pin.ToText(),
                                     footprint});
    }
    return std::nullopt;
}

} // namespace perfboard::schematic::tidy_detail
