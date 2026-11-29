// The step-by-step drawing's renamed power nets (M8b2-T7, T2.11 rule 5, the lead's decision of 2026-11-27): a
// power net renamed and still a power net keeps its items where they are with the new name, its Value texts
// grown; one that then meets another item has its symbol placed again by rule 5d (M8b2-T8d) when that is a
// pin's own on a lone stub with no PWR_FLAG, else the refusal says which of these holds (M8b2-T8e, B923).
// Moved out of TidyStepPowerRoom.cpp for its length at M8b2-T8e. See TidyStep.hpp.

#include "perfboard/schematic/SchematicRelayout.hpp"
#include "perfboard/schematic/TidyShapes.hpp"
#include "perfboard/schematic/TidyStep.hpp"

#include <algorithm>
#include <cstdint>
#include <format>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace perfboard::schematic::tidy_detail {

namespace {

// Why rule 5d did not place a renamed power net's symbol again (B923 items 3 and 4, M8b2-T8e), and its words.
enum class RetextNotPlaced : std::uint8_t {
    k_NotLoneStub,    // not a pin's own symbol on a lone stub: its wires join other pins (a rail row's)
    k_HasFlag,        // a PWR_FLAG of the same pin stands with it: rule 5d moves a power symbol alone
    k_NoPlace,        // the wiring search reaches no free place for it
    k_FailsChecks,    // each free place the search reached had its wire meet another item
    k_WireMeetsAWall, // each place the search reached had its wire cross a box of the page
};
std::string_view WordsOf(const RetextNotPlaced why)
{
    switch (why) {
    case RetextNotPlaced::k_NotLoneStub:
        return "its symbol is not a pin's own on a lone stub (its wires join other pins)";
    case RetextNotPlaced::k_HasFlag:
        return "a PWR_FLAG stands on its pin's stub with it, and only a power symbol standing alone is "
               "placed elsewhere";
    case RetextNotPlaced::k_NoPlace:
        return "the wiring search reaches no free place for it";
    case RetextNotPlaced::k_FailsChecks:
        return "each free place the wiring search reached for it has its wire meet another item";
    case RetextNotPlaced::k_WireMeetsAWall:
        return "each place the wiring search reached for it has its wire cross a box of the page";
    }
    return "?";
}

// A renamed power net's Value field `field` (kept) and its power symbol, when the symbol is an old power
// pin's own on a lone straight stub (the stub the only wire of its net at both its ends) with no PWR_FLAG of
// the same pin: the pin and the three items' places in `kept`. Else why not.
struct KeptSymbol
{
    const PinPlace* pin = nullptr;
    std::size_t symbol = 0;
    std::size_t stub = 0;
};
std::variant<KeptSymbol, RetextNotPlaced> LoneSymbolOf(const LivePage& page, const DrawnItem& field)
{
    const auto symbol = std::ranges::find_if(page.kept, [&](const DrawnItem& item) {
        return item.kind == DrawnKind::k_PowerSymbol && !item.owner.empty() && item.owner == field.owner &&
               PowerFieldName(item.kind, item.pin) == field.pin;
    });
    const auto part = symbol == page.kept.end()
                          ? page.oldParts.end()
                          : std::ranges::find(page.oldParts, symbol->owner, &PartDrawing::refdes);
    const PinPlace* pin = part == page.oldParts.end() ? nullptr : LeaderOf(*part, symbol->pin);
    if (pin == nullptr || pin->kind != PinKind::k_Power) {
        return RetextNotPlaced::k_NotLoneStub;
    }
    const auto endsAt = [&](const PointNm at) {
        return std::ranges::count_if(page.kept, [&](const DrawnItem& item) {
            return item.text == symbol->text &&
                   ((item.kind == DrawnKind::k_Wire && (item.aNm == at || item.bNm == at)) ||
                    (item.kind == DrawnKind::k_Junction && item.aNm == at));
        });
    };
    const auto stub = std::ranges::find_if(page.kept, [&](const DrawnItem& item) {
        return item.kind == DrawnKind::k_Wire && item.text == symbol->text &&
               ((item.aNm == pin->atNm && item.bNm == symbol->aNm) ||
                (item.bNm == pin->atNm && item.aNm == symbol->aNm));
    });
    if (stub == page.kept.end() || endsAt(pin->atNm) != 1 || endsAt(symbol->aNm) != 1) {
        return RetextNotPlaced::k_NotLoneStub;
    }
    const bool hasFlag = std::ranges::any_of(page.kept, [&](const DrawnItem& item) {
        return item.kind == DrawnKind::k_PwrFlag && item.owner == symbol->owner && item.pin == symbol->pin;
    });
    if (hasFlag) {
        return RetextNotPlaced::k_HasFlag;
    }
    return KeptSymbol{pin, static_cast<std::size_t>(std::distance(page.kept.begin(), symbol)),
                      static_cast<std::size_t>(std::distance(page.kept.begin(), stub))};
}

// Rule 5d for a kept power net's longer Value text (`index`: the field in page.kept): its symbol, when it is
// a pin's own on a lone stub with no PWR_FLAG, placed again with the new text like a changed net's symbol
// (PlacePowerAgain); the three items out of page.kept, the new ones into page.remade. Why it was not placed,
// or nullopt: placed.
std::optional<RetextNotPlaced> PlaceRetextedAgain(LivePage& page, const std::size_t index)
{
    const std::variant<KeptSymbol, RetextNotPlaced> found = LoneSymbolOf(page, page.kept[index]);
    if (const auto* why = std::get_if<RetextNotPlaced>(&found)) {
        return *why;
    }
    const auto& lone = std::get<KeptSymbol>(found);
    const std::vector<std::size_t> own{index, lone.symbol, lone.stub};
    LivePage seen = page;
    seen.kept.clear();
    for (std::size_t item = 0; item < page.kept.size(); ++item) {
        if (std::ranges::find(own, item) == own.end()) {
            seen.kept.push_back(page.kept[item]);
        }
    }
    const PinPlace pin = *lone.pin;
    LabelNotMoved why = LabelNotMoved::k_NotLone;
    std::optional<std::vector<DrawnItem>> placed =
        PlacePowerAgain(seen, pin, {page.kept[lone.stub], page.kept[lone.symbol], page.kept[index]}, why);
    if (!placed) {
        switch (why) {
        case LabelNotMoved::k_NotLone: // not one power symbol with its Value: not a pin's own on a lone stub
            return RetextNotPlaced::k_NotLoneStub;
        case LabelNotMoved::k_NoPlace:
            return RetextNotPlaced::k_NoPlace;
        case LabelNotMoved::k_FailsChecks:
            return RetextNotPlaced::k_FailsChecks;
        case LabelNotMoved::k_WireMeetsAWall:
            return RetextNotPlaced::k_WireMeetsAWall;
        }
        return RetextNotPlaced::k_NoPlace;
    }
    page.kept = std::move(seen.kept);
    page.remade.insert(page.remade.end(), placed->begin(), placed->end());
    return std::nullopt;
}

} // namespace

// A power net renamed (NetChanges::retexted) keeps its items where they are, its Value fields with the new
// text: a longer name grows their boxes. One whose box would then meet another item, a body or the walls
// round the drawing area has its symbol placed again by rule 5d (M8b2-T8d) when that symbol is a pin's own on
// a lone stub with no PWR_FLAG of the same pin (LoneSymbolOf); each one placed takes three items out of
// page.kept, so the look starts again from the first. Else it is "a name too long for its room" (T2.11 rule
// 5): SHEET_FULL with its hint, the message saying which reason holds (RetextNotPlaced, B923 item 4).
std::optional<SchErrorInfo> CheckRetexted(const SheetInputs& inputs, const StepInputs& step, LivePage& page)
{
    std::set<std::string> renamed;
    for (const auto& [before, after] : step.changes->retexted) {
        renamed.insert(after);
    }
    std::size_t index = 0;
    while (index < page.kept.size()) {
        const DrawnItem field = page.kept[index];
        if (field.kind != DrawnKind::k_Field || !renamed.contains(field.text)) {
            ++index;
            continue;
        }
        Footprint all;
        for (std::size_t other = 0; other < page.kept.size(); ++other) {
            if (other != index) {
                AddItemFootprint(page.kept[other], OldNet(page.kept[other].text), all);
            }
        }
        for (const PartDrawing& part : page.oldParts) {
            for (const auto& [unit, box] : part.bodyBoxes) {
                all.boxes.push_back(FootBox{box, BoxKind::k_Body, {}, part.refdes});
            }
        }
        AddWalls(AreaOf(page.size), all);
        Canvas canvas;
        canvas.Add(all, {});
        Footprint own;
        own.boxes.push_back(FootBox{Box{field.aNm, field.bNm}, BoxKind::k_Text, {}, field.owner});
        if (canvas.IsFree(own, {})) {
            ++index;
            continue;
        }
        const std::optional<RetextNotPlaced> notPlaced = PlaceRetextedAgain(page, index);
        if (!notPlaced) {
            index = 0; // page.kept lost three items: look again from the start (each is placed once)
            continue;
        }
        return SchErrorInfo{
            std::string(draw_error_code::k_sheetFull),
            std::format(R"(the power symbol of net "{}" at {}.{} on the page of sheet "{}" shows a )"
                        "name that does not fit where it stands: the \"name too long for its "
                        "room\" case; not placed elsewhere: {}",
                        field.text, field.owner, field.pin, inputs.sheet, WordsOf(*notPlaced)),
            "a shorter name, or leave this change out. " + RelayoutNote(inputs.sheet)};
    }
    return std::nullopt;
}

} // namespace perfboard::schematic::tidy_detail
