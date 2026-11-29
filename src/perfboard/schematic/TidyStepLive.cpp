// The step-by-step drawing's live page (M8b2-T7, T2.11 T7 rules 2 and 5): the old parts drawn again where
// they are, with the pins a rule-made wire met as joined pins, the lanes of the nets drawn again, and each
// redrawn pin's own items and fields. See TidyStep.hpp; the joined pins and lanes are TidyStepLanes.cpp's,
// the canvas TidyStepCanvas.cpp's, the power nets' TidyStepPower.cpp's.

#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/TidyLayout.hpp"
#include "perfboard/schematic/TidyStep.hpp"
#include "perfboard/schematic/WireTree.hpp"

#include <algorithm>
#include <format>
#include <iterator>
#include <map>
#include <set>
#include <utility>

namespace perfboard::schematic::tidy_detail {

namespace {

// The pins of every old part of the page where they are (one pin a point of each unit: a stacked pin is
// served by its leader).
std::vector<OldPin> PinsOfOldParts(const SheetInputs& inputs, const StepInputs& step,
                                   const std::set<std::string>& rooms)
{
    std::vector<OldPin> pins;
    for (const DrawnItem& symbol : step.before->items) {
        if (symbol.kind != DrawnKind::k_Symbol || symbol.sheet != inputs.sheet ||
            !inputs.parts.contains(symbol.owner) || step.newParts.contains(symbol.owner)) {
            continue;
        }
        std::set<PointNm> seen;
        for (const TurnedPin& turned :
             PinsOfUnit(inputs.geometries.at(symbol.owner), symbol.unit, symbol.turn)) {
            const PointNm at = Plus(symbol.aNm, turned.atNm);
            if (!seen.insert(at).second) {
                continue;
            }
            const PinRef ref{symbol.owner, turned.end->number};
            const auto net = step.factsBefore->netOf.find(ref);
            const bool isOnNet =
                net != step.factsBefore->netOf.end() && !step.factsBefore->noConnects.contains(ref);
            const auto after = inputs.facts->netOf.find(ref);
            const bool isOnNetAfter =
                after != inputs.facts->netOf.end() && !inputs.facts->noConnects.contains(ref);
            pins.push_back(OldPin{ref, symbol.unit, at, turned.outward, isOnNet ? net->second : std::string(),
                                  isOnNetAfter ? after->second : std::string(),
                                  rooms.contains(ref.ToText())});
        }
    }
    return pins;
}

// A pin's own items: its label, power symbol, PWR_FLAG, no-connect flag, and those symbols' Value fields.
bool IsOwnItemOf(const DrawnItem& item, const PinRef& pin)
{
    if (item.owner != pin.refdes) {
        return false;
    }
    switch (item.kind) {
    case DrawnKind::k_GlobalLabel:
    case DrawnKind::k_LocalLabel:
    case DrawnKind::k_PowerSymbol:
    case DrawnKind::k_PwrFlag:
    case DrawnKind::k_NoConnect:
        return item.pin == pin.pin;
    case DrawnKind::k_Field:
        return item.pin == PowerFieldName(DrawnKind::k_PowerSymbol, pin.pin) ||
               item.pin == PowerFieldName(DrawnKind::k_PwrFlag, pin.pin);
    case DrawnKind::k_Symbol:
    case DrawnKind::k_SheetSymbol:
    case DrawnKind::k_Wire:
    case DrawnKind::k_Junction:
    case DrawnKind::k_Title:
        return false;
    }
    return false;
}

// The pin's net is drawn again, or its no-connect mark changed: its own items are made again.
bool IsRedrawnPin(const SheetInputs& inputs, const StepInputs& step, const OldPin& pin)
{
    const auto after = inputs.facts->netOf.find(pin.pin);
    const bool isMarkChanged =
        step.factsBefore->noConnects.contains(pin.pin) != inputs.facts->noConnects.contains(pin.pin);
    return isMarkChanged || step.changes->redrawnBefore.contains(pin.netBefore) ||
           (after != inputs.facts->netOf.end() && step.changes->redrawn.contains(after->second));
}

// The part `refdes` drawn by DrawPartAlone with `joined`, each unit moved to where the drawing before has it.
std::variant<PartDrawing, SchErrorInfo> DrawAgain(const SheetInputs& inputs, const StepInputs& step,
                                                  const std::string& refdes,
                                                  const std::map<std::string, std::int32_t>& joined)
{
    const auto placed = std::ranges::find(step.before->parts, refdes, &PartPlacement::refdes);
    auto drawn = DrawOne(inputs, refdes, placed->turn, joined, std::nullopt);
    if (auto* refusal = std::get_if<SchErrorInfo>(&drawn)) {
        return InternalFault(
            std::format("{}, drawn before, can't be drawn again where it is: {}", refdes, refusal->message));
    }
    auto& drawing = std::get<PartDrawing>(drawn);
    std::map<std::int32_t, PointNm> shift;
    for (const DrawnItem& symbol : step.before->items) {
        if (symbol.kind == DrawnKind::k_Symbol && symbol.owner == refdes && symbol.sheet == inputs.sheet &&
            drawing.unitOrigins.contains(symbol.unit)) {
            shift.emplace(symbol.unit, Minus(symbol.aNm, drawing.unitOrigins.at(symbol.unit)));
        }
    }
    if (shift.size() != drawing.unitOrigins.size()) {
        return InternalFault(std::format("{}'s units drawn before are not the units it has", refdes));
    }
    const auto shiftOfPoint = [&](const PointNm at) {
        for (const PinPlace& pin : drawing.pins) {
            if (pin.atNm == at) {
                return shift.at(pin.unit);
            }
        }
        return shift.begin()->second;
    };
    for (DrawnItem& item : drawing.items) {
        const PointNm by =
            item.owner == refdes && shift.contains(item.unit) ? shift.at(item.unit) : shiftOfPoint(item.aNm);
        item.aNm = Plus(item.aNm, by);
        if (item.kind == DrawnKind::k_Wire || item.kind == DrawnKind::k_Field) {
            item.bNm = Plus(item.bNm, by);
        }
    }
    for (PinPlace& pin : drawing.pins) {
        pin.atNm = Plus(pin.atNm, shift.at(pin.unit));
    }
    for (auto& [unit, origin] : drawing.unitOrigins) {
        origin = Plus(origin, shift.at(unit));
    }
    for (auto& [unit, box] : drawing.bodyBoxes) {
        box = Moved(box, shift.at(unit));
    }
    for (auto& [unit, box] : drawing.pinsBoxes) {
        box = Moved(box, shift.at(unit));
    }
    drawing.footprint = {}; // the canvas takes the page as it is, not this drawing's own reach
    return std::move(drawing);
}

// A part's own shown fields (Reference, Value, its shown user fields; not a power symbol's Value).
bool IsPartField(const DrawnItem& item, const std::string& refdes)
{
    return item.kind == DrawnKind::k_Field && item.owner == refdes && !item.pin.starts_with("power ") &&
           !item.pin.starts_with("flag ");
}

// `field` with the text `text`, its box the same form centred where it was (along x, or along y when it stood
// so).
DrawnItem TextInPlace(DrawnItem field, const std::string& text)
{
    const PointNm centre{field.aNm.xNm + ((field.bNm.xNm - field.aNm.xNm) / 2),
                         field.aNm.yNm + ((field.bNm.yNm - field.aNm.yNm) / 2)};
    const bool isAlongX = field.bNm.xNm - field.aNm.xNm >= field.bNm.yNm - field.aNm.yNm;
    Box box = TextBoxNm(text, centre);
    if (!isAlongX) {
        const std::int64_t halfX = (box.maxNm.xNm - box.minNm.xNm) / 2;
        const std::int64_t halfY = (box.maxNm.yNm - box.minNm.yNm) / 2;
        box = Box{{centre.xNm - halfY, centre.yNm - halfX}, {centre.xNm + halfY, centre.yNm + halfX}};
    }
    field.text = text;
    field.aNm = box.minNm;
    field.bNm = box.maxNm;
    return field;
}

// A SetFields that changes what a part shows (a field shown or hidden, a shown text changed): the part's own
// fields stay where they stand with their new texts, a field newly shown at its A6 place (the lead's decision
// of 2026-11-27 on T2.11 rule 1), checked by CheckRemade as a power symbol made again is; where that does not
// fit, every field at its A6 place (k_fieldsByA6), as on a part drawn alone; then SHEET_FULL. A part whose
// shown fields read the same keeps them byte for byte.
void RedrawFieldsIfChanged(const PartDrawing& drawing, std::vector<DrawnItem>& kept, LivePage& page,
                           std::map<PinRef, std::vector<DrawnItem>>& ownItems)
{
    std::map<std::string, DrawnItem> was; // by field name
    for (const DrawnItem& item : kept) {
        if (IsPartField(item, drawing.refdes)) {
            was.emplace(item.pin, item);
        }
    }
    std::vector<DrawnItem> fields;
    std::vector<DrawnItem> inPlace;
    bool isSame = true;
    for (const DrawnItem& item : drawing.items) {
        if (!IsPartField(item, drawing.refdes)) {
            continue;
        }
        fields.push_back(item);
        const auto old = was.find(item.pin);
        isSame = isSame && old != was.end() && old->second.text == item.text;
        inPlace.push_back(old == was.end() ? item : TextInPlace(old->second, item.text));
    }
    if (isSame && fields.size() == was.size()) {
        return;
    }
    std::erase_if(kept, [&drawing](const DrawnItem& item) { return IsPartField(item, drawing.refdes); });
    page.remade.insert(page.remade.end(), inPlace.begin(), inPlace.end());
    ownItems.emplace(PinRef{drawing.refdes, std::string(k_fields)}, std::move(inPlace));
    ownItems.emplace(PinRef{drawing.refdes, std::string(k_fieldsByA6)}, std::move(fields));
}

// The own items of each old pin of `drawing` that is drawn again (its net changed, its mark, or it lost its
// rail row): the old ones out of `kept`, the new ones (DrawPartAlone's, at the part's place) into the page.
void RemakePins(const SheetInputs& inputs, const StepInputs& step, const PartDrawing& drawing,
                const std::vector<OldPin>& pins, const std::set<PinRef>& givenBack,
                std::vector<DrawnItem>& kept, LivePage& page,
                std::map<PinRef, std::vector<DrawnItem>>& ownItems)
{
    for (const OldPin& pin : pins) {
        if (pin.pin.refdes != drawing.refdes ||
            (!IsRedrawnPin(inputs, step, pin) && !givenBack.contains(pin.pin))) {
            continue;
        }
        std::erase_if(kept, [&pin](const DrawnItem& item) { return IsOwnItemOf(item, pin.pin); });
        page.redrawnPins.insert(pin.pin);
        const PinPlace* place = LeaderOf(drawing, pin.pin.pin);
        const bool isPower = place != nullptr && place->kind == PinKind::k_Power;
        std::vector<DrawnItem> own;
        std::ranges::copy_if(drawing.items, std::back_inserter(own), [&](const DrawnItem& item) {
            const bool isStub = isPower && item.kind == DrawnKind::k_Wire &&
                                (item.aNm == place->atNm || item.bNm == place->atNm);
            return IsOwnItemOf(item, pin.pin) || isStub;
        });
        page.remade.insert(page.remade.end(), own.begin(), own.end());
        ownItems.emplace(pin.pin, std::move(own));
        if (place != nullptr && place->kind == PinKind::k_Joined && place->stubSteps > 0) {
            page.remade.push_back(WireItem(inputs.sheet, place->net, place->atNm,
                                           Step(place->atNm, place->outward, place->stubSteps * k_gridNm)));
        }
    }
}

// A PWR_FLAG an old pin carries that the design after no longer asks for (a new part feeds its net now:
// FindPowerNets): taken away with its Value field, so two power outputs never meet (ERC's pin_to_pin). Its
// net's wires are then put in KiCad's form again (PrunePowerNet: the junction it needed goes).
void TakeAwayFlagsNoLongerNeeded(const SheetInputs& inputs, std::vector<DrawnItem>& kept)
{
    std::set<std::pair<std::string, std::string>> gone; // (owner, field name)
    std::erase_if(kept, [&](const DrawnItem& item) {
        const bool isStale = item.kind == DrawnKind::k_PwrFlag && !item.owner.empty() &&
                             !inputs.facts->flagPins.contains(PinRef{item.owner, item.pin});
        if (isStale) {
            gone.emplace(item.owner, PowerFieldName(DrawnKind::k_PwrFlag, item.pin));
        }
        return isStale;
    });
    std::erase_if(kept, [&gone](const DrawnItem& item) {
        return item.kind == DrawnKind::k_Field && gone.contains({item.owner, item.pin});
    });
}

} // namespace

std::variant<LivePage, SchErrorInfo> MakeLivePage(const SheetInputs& inputs, const StepInputs& step,
                                                  std::vector<DrawnItem> kept, const PageSize size)
{
    const std::set<std::string> rooms =
        PinsWithRooms(*step.before, *step.designBefore, *step.textsBefore, inputs.sheet);
    const std::vector<OldPin> pins = PinsOfOldParts(inputs, step, rooms);
    LivePage page;
    page.size = size;
    TakeAwayFlagsNoLongerNeeded(inputs, kept);
    std::set<PinRef> givenBack; // pins of a power net kept as it is that lost their power symbol
    for (const std::string& net : step.changes->pruned) {
        const std::set<PinRef> lost = PrunePowerNet(net, pins, kept);
        givenBack.insert(lost.begin(), lost.end());
    }
    Joins joins = FindJoins(inputs, step, pins, givenBack);
    std::set<std::string> parts;
    for (const OldPin& pin : pins) {
        parts.insert(pin.pin.refdes);
    }
    std::map<PinRef, std::vector<DrawnItem>> ownItems; // each redrawn pin's own items made again
    for (const std::string& refdes : parts) {
        const auto ownJoined = joins.joined.find(refdes);
        auto drawn = DrawAgain(inputs, step, refdes,
                               ownJoined == joins.joined.end() ? std::map<std::string, std::int32_t>{}
                                                               : ownJoined->second);
        if (auto* refusal = std::get_if<SchErrorInfo>(&drawn)) {
            return std::move(*refusal);
        }
        auto& drawing = std::get<PartDrawing>(drawn);
        RemakePins(inputs, step, drawing, pins, givenBack, kept, page, ownItems);
        RedrawFieldsIfChanged(drawing, kept, page, ownItems);
        drawing.items.clear();
        page.oldParts.push_back(std::move(drawing));
    }
    for (auto& [attach, lane] : joins.lanes) {
        const auto owner = std::ranges::find(page.oldParts, attach.refdes, &PartDrawing::refdes);
        const PinPlace* place = owner == page.oldParts.end() ? nullptr : LeaderOf(*owner, attach.pin);
        lane.roomSteps = place == nullptr ? 0 : place->roomSteps;
        page.lanes.push_back(std::move(lane));
    }
    page.kept = std::move(kept);
    std::optional<SchErrorInfo> refusal = CheckRemade(inputs, page, ownItems);
    refusal = refusal ? refusal : CheckRetexted(inputs, step, page);
    if (refusal) {
        return *std::move(refusal);
    }
    return page;
}

} // namespace perfboard::schematic::tidy_detail
