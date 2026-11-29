// What a transaction changes on the drawing before any page is laid out step by step (M8b2-T7; T2.11 T7 rules
// 1 and 5; moved out of SchematicDrawing.cpp at M8b2-T8d): the parts added and gone, the renames, the pages
// it touches, the items taken away and a renamed power net's items given their new name. See TidyStep.hpp.

#include "perfboard/schematic/TidyShapes.hpp"
#include "perfboard/schematic/TidyStep.hpp"

#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace perfboard::schematic::tidy_detail {

namespace {

// The pages of the pins whose no-connect mark changed.
std::set<std::string> SheetsOfMarkChanges(const Design& after, const NetFacts& factsBefore,
                                          const NetFacts& factsAfter)
{
    std::set<std::string> sheets;
    for (const Part& part : after.parts) {
        const bool isChanged = std::ranges::any_of(part.pins, [&](const Pin& pin) {
            const PinRef ref{part.refdes, pin.number};
            return factsBefore.noConnects.contains(ref) != factsAfter.noConnects.contains(ref);
        });
        if (isChanged) {
            sheets.insert(part.sheet);
        }
    }
    return sheets;
}

// An item of a net's drawing: a wire, a junction or a label.
bool IsNetItem(const DrawnItem& item)
{
    return item.kind == DrawnKind::k_Wire || item.kind == DrawnKind::k_Junction ||
           item.kind == DrawnKind::k_LocalLabel || item.kind == DrawnKind::k_GlobalLabel;
}

} // namespace

std::set<std::string> TouchedSheets(const SchematicLayout& before, const SchematicPlan& plan,
                                    const NetChanges& changes, const std::set<std::string>& gone,
                                    const NetFacts& factsBefore, const NetFacts& factsAfter)
{
    std::set<std::string> sheets;
    std::map<std::string, std::string> sheetOf;
    for (const Part& part : plan.designAfter.parts) {
        sheetOf.emplace(part.refdes, part.sheet);
    }
    for (const PartPlacement& placed : before.parts) {
        if (gone.contains(placed.refdes)) {
            sheets.insert(placed.sheet);
        }
    }
    for (const SchChange& change : plan.changes) {
        if (std::holds_alternative<AddSymbol>(change.op)) {
            sheets.insert(sheetOf.at(change.reference));
        } else if (std::holds_alternative<AddSheet>(change.op)) {
            sheets.insert(std::string());
        } else if (const auto* fields = std::get_if<SetFields>(&change.op); fields != nullptr) {
            const auto part = sheetOf.find(fields->symbol);
            if (part != sheetOf.end()) {
                sheets.insert(part->second); // what it shows may change (RedrawFieldsIfChanged)
            }
        }
    }
    for (const DrawnItem& item : before.items) {
        if (changes.redrawnBefore.contains(item.text) || changes.pruned.contains(item.text)) {
            sheets.insert(item.sheet);
        }
    }
    for (const Net& net : plan.designAfter.nets) {
        if (changes.redrawn.contains(net.name) || changes.pruned.contains(net.name)) {
            for (const PinRef& pin : net.pins) {
                sheets.insert(sheetOf.at(pin.refdes));
            }
        }
    }
    const std::set<std::string> marked = SheetsOfMarkChanges(plan.designAfter, factsBefore, factsAfter);
    sheets.insert(marked.begin(), marked.end());
    return sheets;
}

void TakeAway(SchematicLayout& after, const std::set<std::string>& gone, const NetChanges& changes)
{
    std::erase_if(after.parts, [&gone](const PartPlacement& part) { return gone.contains(part.refdes); });
    std::set<std::pair<std::string, std::string>> powerFields; // (owner, field name) of power items that go
    for (const DrawnItem& item : after.items) {
        const bool isPower = item.kind == DrawnKind::k_PowerSymbol || item.kind == DrawnKind::k_PwrFlag;
        if (isPower && changes.redrawnBefore.contains(item.text)) {
            powerFields.emplace(item.owner, PowerFieldName(item.kind, item.pin));
        }
    }
    std::erase_if(after.items, [&](const DrawnItem& item) {
        const bool isPower = item.kind == DrawnKind::k_PowerSymbol || item.kind == DrawnKind::k_PwrFlag;
        return (gone.contains(item.owner) && item.kind != DrawnKind::k_SheetSymbol) ||
               ((IsNetItem(item) || isPower) && changes.redrawnBefore.contains(item.text)) ||
               (IsNetItem(item) && changes.redrawn.contains(item.text)) ||
               (item.kind == DrawnKind::k_Field && powerFields.contains({item.owner, item.pin}));
    });
}

std::map<std::string, std::string> RenamesOf(const SchematicPlan& plan)
{
    std::map<std::string, std::string> renames;
    for (const SchChange& change : plan.changes) {
        if (const auto* name = std::get_if<NameNet>(&change.op)) {
            const auto chained =
                std::ranges::find(renames, name->oldName, [](const auto& entry) { return entry.second; });
            if (chained != renames.end()) {
                chained->second = name->newName;
            } else {
                renames.emplace(name->oldName, name->newName);
            }
        }
    }
    return renames;
}

void Retext(SchematicLayout& after, const NetChanges& changes)
{
    std::map<std::pair<std::string, std::string>, const DrawnItem*> symbols; // (owner, field name) -> symbol
    for (DrawnItem& item : after.items) {
        const auto renamed = changes.retexted.find(item.text);
        const bool isPower = item.kind == DrawnKind::k_PowerSymbol || item.kind == DrawnKind::k_PwrFlag;
        if (renamed == changes.retexted.end() || !(isPower || IsNetItem(item))) {
            continue;
        }
        if (item.kind == DrawnKind::k_PowerSymbol) {
            symbols.emplace(std::pair{item.owner, PowerFieldName(item.kind, item.pin)}, &item);
        }
        item.text = renamed->second;
    }
    for (DrawnItem& field : after.items) {
        const auto symbol =
            field.kind == DrawnKind::k_Field ? symbols.find({field.owner, field.pin}) : symbols.end();
        const auto renamed = changes.retexted.find(field.text);
        if (symbol == symbols.end() || renamed == changes.retexted.end()) {
            continue;
        }
        const DrawnItem& power = *symbol->second;
        const Box was{field.aNm, field.bNm};
        const ValueForm form =
            was == PowerValueBoxNm(field.text, power.aNm, power.direction, ValueForm::k_Across)
                ? ValueForm::k_Across
                : ValueForm::k_Along;
        const Box now = PowerValueBoxNm(renamed->second, power.aNm, power.direction, form);
        field.text = renamed->second;
        field.aNm = now.minNm;
        field.bNm = now.maxNm;
    }
}

PartChanges PartChangesOf(const SchematicLayout& before, const SchematicPlan& plan)
{
    PartChanges parts;
    for (const SchChange& change : plan.changes) {
        if (std::holds_alternative<AddSymbol>(change.op)) {
            parts.added.insert(change.reference);
        }
    }
    parts.gone = parts.added;
    for (const PartPlacement& placed : before.parts) {
        if (std::ranges::find(plan.designAfter.parts, placed.refdes, &Part::refdes) ==
            plan.designAfter.parts.end()) {
            parts.gone.insert(placed.refdes);
        }
    }
    return parts;
}

} // namespace perfboard::schematic::tidy_detail
