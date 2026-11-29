// License: GPL-3.0-or-later (links KiCad).
//
// SchematicPush.hpp: one push's items, built and staged in one commit, and put back for an undo.

#include "perfboard/kicad_sch/SchematicPush.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/schematic/DrawnGeometry.hpp"

#include <algorithm>
#include <cstddef>
#include <lib_symbol.h>
#include <ranges>
#include <sch_label.h>
#include <sch_screen.h>
#include <sch_sheet.h>
#include <sch_symbol.h>
#include <schematic.h>
#include <set>
#include <tool/tool_manager.h>
#include <tuple>
#include <utility>

namespace perfboard::kicad_sch::push_detail {

namespace {

using schematic::DrawEdit;
using schematic::DrawnItem;
using schematic::DrawnKind;

[[noreturn]] void ThrowInternal(const std::string& message)
{
    throw core::EngineException(core::ErrorCode::k_Internal, message);
}

std::map<std::string, const schematic::Part*> PartsByReference(const schematic::Design& design)
{
    std::map<std::string, const schematic::Part*> parts;
    for (const schematic::Part& part : design.parts) {
        parts.emplace(part.refdes, &part);
    }
    return parts;
}

// The layout's field items of each part's unit, by (sheet, owner, unit), and of each power symbol or flag,
// by that symbol's item.
struct FieldPlaces
{
    std::map<std::tuple<std::string, std::string, std::int32_t>, std::vector<const DrawnItem*>> ofParts;
    std::map<const DrawnItem*, const DrawnItem*> ofPowerSymbols;
};

FieldPlaces FieldPlacesOf(const schematic::SchematicLayout& layout)
{
    FieldPlaces places;
    for (const DrawnItem& item : layout.items) {
        if (item.kind != DrawnKind::k_Field) {
            continue;
        }
        if (const DrawnItem* symbol = schematic::PowerSymbolOfField(layout, item)) {
            places.ofPowerSymbols.emplace(symbol, &item);
        } else {
            places.ofParts[{item.sheet, item.owner, item.unit}].push_back(&item);
        }
    }
    return places;
}

// The layout's item equal to `item` (an edit's copy), or null.
const DrawnItem* InLayout(const schematic::SchematicLayout& layout, const DrawnItem& item)
{
    const auto found = std::ranges::find(layout.items, item);
    return found == layout.items.end() ? nullptr : &*found;
}

// A sheet symbol taken away and added again in one push is a move (the readable drawing's root page).
std::map<std::string, const DrawnItem*> SheetAdds(const std::vector<DrawEdit>& edits)
{
    std::map<std::string, const DrawnItem*> adds;
    for (const DrawEdit& edit : edits) {
        if (edit.action == DrawEdit::Action::k_Add && edit.item.kind == DrawnKind::k_SheetSymbol) {
            adds.emplace(edit.item.owner, &edit.item);
        }
    }
    return adds;
}

// What the edits take away, move or change, and the new sheets (first, so the parts on their pages find
// them). A field's removal takes nothing away: a field goes with its symbol, or is placed again by an add.
void FindRemovalsAndSheets(const std::vector<DrawEdit>& edits, items::Pages& pages, StagedPush& staged)
{
    const std::map<std::string, const DrawnItem*> sheetAdds = SheetAdds(edits);
    std::set<std::string> moved;
    for (const DrawEdit& edit : edits) {
        const DrawnItem& item = edit.item;
        if (edit.action == DrawEdit::Action::k_Remove) {
            if (item.kind == DrawnKind::k_Field) {
                continue;
            }
            if (item.kind == DrawnKind::k_SheetSymbol) {
                const auto to = sheetAdds.find(item.owner);
                const bool isSameSize =
                    to != sheetAdds.end() &&
                    to->second->bNm.xNm - to->second->aNm.xNm == item.bNm.xNm - item.aNm.xNm &&
                    to->second->bNm.yNm - to->second->aNm.yNm == item.bNm.yNm - item.aNm.yNm;
                if (!isSameSize) {
                    ThrowInternal("a sheet symbol can be moved, not taken away or made another size: " +
                                  item.owner);
                }
                // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): FindItem matched a sheet
                auto* sheet = static_cast<SCH_SHEET*>(items::FindItem(item, pages));
                staged.sheetMoves.push_back(
                    SheetMove{sheet, pages.GetScreen(""),
                              items::ToKicadPoint(to->second->aNm) - items::ToKicadPoint(item.aNm)});
                moved.insert(item.owner);
                continue;
            }
            staged.toRemove.push_back(OnPage{items::FindItem(item, pages), pages.GetScreen(item.sheet)});
        } else if (edit.action == DrawEdit::Action::k_SetText) {
            DrawnItem old = item;
            old.text = edit.oldText;
            // FindItem matched a label.
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast)
            auto* label = static_cast<SCH_LABEL_BASE*>(items::FindItem(old, pages));
            staged.texts.push_back(TextChange{label, pages.GetScreen(item.sheet), label->GetText(),
                                              wxString::FromUTF8(item.text)});
        }
    }
    for (const DrawEdit& edit : edits) {
        if (edit.action == DrawEdit::Action::k_Add && edit.item.kind == DrawnKind::k_SheetSymbol &&
            !moved.contains(edit.item.owner)) {
            staged.newItemScreens.push_back(pages.GetScreen(""));
            staged.newItems.push_back(pages.MakeSheet(edit.item));
        }
    }
}

// A field change of an existing symbol, made once: fields as they were kept for the undo.
FieldChange& ChangeOf(SCH_SYMBOL& symbol, SCH_SCREEN* screen, StagedPush& staged)
{
    const auto found = std::ranges::find(staged.fields, &symbol, &FieldChange::symbol);
    if (found != staged.fields.end()) {
        return *found;
    }
    return staged.fields.emplace_back(
        FieldChange{&symbol, screen, nullptr, {}, nullptr, symbol.GetFields(), symbol.GetFieldsAutoplaced()});
}

// A new symbol's fields placed where the layout's field items say: a part's (else KiCad's field placement,
// as part 1's plain drawing does), a power symbol's or flag's Value. The field items placed are noted.
void PlaceNewFields(const DrawnItem& item, SCH_ITEM& made, const schematic::SchematicLayout& layoutAfter,
                    const FieldPlaces& places, std::set<const DrawnItem*>& placed)
{
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): MakeItem made a symbol of these kinds
    auto& symbol = static_cast<SCH_SYMBOL&>(made);
    if (item.kind == DrawnKind::k_Symbol) {
        const auto fields = places.ofParts.find({item.sheet, item.owner, item.unit});
        if (fields == places.ofParts.end()) {
            symbol.AutoplaceFields(nullptr, AUTOPLACE_AUTO); // as KiCad's placement tool does
            return;
        }
        items::PlacePartFields(symbol, fields->second);
        placed.insert(fields->second.begin(), fields->second.end());
        return;
    }
    const DrawnItem* inLayout = InLayout(layoutAfter, item);
    const auto value =
        inLayout == nullptr ? places.ofPowerSymbols.end() : places.ofPowerSymbols.find(inLayout);
    if (value != places.ofPowerSymbols.end()) {
        items::PlaceValueField(symbol, *value->second);
        placed.insert(value->second);
    }
}

// Every other new item, built, its fields placed. Returns the parts whose symbols are new (their fields are
// set when made); `placed` gets the field items placed with their new symbol.
std::set<std::string> BuildNewItems(const std::vector<DrawEdit>& edits, const schematic::Design& intended,
                                    const schematic::SchematicLayout& layoutAfter, const items::Pages& pages,
                                    StagedPush& staged, std::set<const DrawnItem*>& placed)
{
    items::LibrarySymbols library;
    const std::map<std::string, const schematic::Part*> parts = PartsByReference(intended);
    const FieldPlaces places = FieldPlacesOf(layoutAfter);
    std::set<std::string> drawnAnew;
    for (const DrawEdit& edit : edits) {
        const DrawnItem& item = edit.item;
        if (edit.action != DrawEdit::Action::k_Add || item.kind == DrawnKind::k_SheetSymbol ||
            item.kind == DrawnKind::k_Field) {
            continue;
        }
        const auto part = parts.find(item.owner);
        const bool isPart = item.kind == DrawnKind::k_Symbol;
        const LIB_SYMBOL* symbol = edit.symbolText.empty() ? nullptr : &library.Get(edit.symbolText);
        std::unique_ptr<SCH_ITEM> made =
            items::MakeItem(item, symbol, isPart && part != parts.end() ? part->second : nullptr, pages);
        if (isPart) {
            drawnAnew.insert(item.owner);
        }
        if (isPart || item.kind == DrawnKind::k_PowerSymbol || item.kind == DrawnKind::k_PwrFlag) {
            PlaceNewFields(item, *made, layoutAfter, places, placed);
        }
        staged.newItemScreens.push_back(pages.GetScreen(item.sheet));
        staged.newItems.push_back(std::move(made));
    }
    return drawnAnew;
}

// A field item added for a symbol that stays (not placed with a new one): its symbol's field change places
// it.
void PlaceFieldsOfKeptSymbols(const std::vector<DrawEdit>& edits, const schematic::Design& intended,
                              const schematic::SchematicLayout& layoutAfter, const items::Pages& pages,
                              const std::set<const DrawnItem*>& placed, StagedPush& staged)
{
    const std::map<std::string, const schematic::Part*> parts = PartsByReference(intended);
    const FieldPlaces places = FieldPlacesOf(layoutAfter);
    for (const DrawEdit& edit : edits) {
        const DrawnItem& item = edit.item;
        const DrawnItem* field = InLayout(layoutAfter, item);
        if (edit.action != DrawEdit::Action::k_Add || item.kind != DrawnKind::k_Field || field == nullptr ||
            placed.contains(field)) {
            continue;
        }
        if (const DrawnItem* power = schematic::PowerSymbolOfField(layoutAfter, *field)) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): FindItem matched a symbol
            auto& symbol = static_cast<SCH_SYMBOL&>(*items::FindItem(*power, pages));
            ChangeOf(symbol, pages.GetScreen(item.sheet), staged).valuePlace = field;
            continue;
        }
        const auto owner = parts.find(item.owner);
        if (owner == parts.end()) {
            ThrowInternal("the layout places a field of a part the design does not have: " + item.owner);
        }
        for (const items::PlacedSymbol& kept : items::FindPartSymbols(*owner->second, pages)) {
            if (kept.symbol->GetUnit() == item.unit) {
                ChangeOf(*kept.symbol, kept.screen, staged).partPlaces =
                    places.ofParts.at({item.sheet, item.owner, item.unit});
            }
        }
    }
}

// The parts that stay whose fields differ from the intended design's (a SetFields op).
void FindFieldChanges(const schematic::Design& intended, const std::set<std::string>& drawnAnew,
                      const items::Pages& pages, StagedPush& staged)
{
    std::set<SCH_ITEM*> goingAway;
    for (const OnPage& item : staged.toRemove) {
        goingAway.insert(item.item);
    }
    for (const schematic::Part& part : intended.parts) {
        if (drawnAnew.contains(part.refdes)) {
            continue;
        }
        for (const items::PlacedSymbol& placed : items::FindPartSymbols(part, pages)) {
            if (!goingAway.contains(placed.symbol) && items::FieldsDiffer(*placed.symbol, part)) {
                ChangeOf(*placed.symbol, placed.screen, staged).part = &part;
            }
        }
    }
}

// A staged symbol's fields set from its part and placed where the layout says. D3: when the set of visible
// fields changes (a field shown or hidden, a shown field gone) and the layout places none, the fields are
// placed again as KiCad's field editor does (eeschema/tools/sch_edit_tool.cpp, after a field edit): only
// when they were auto-placed before, with the same way of placing, so fields placed by hand stay.
// PutChangedBack puts the fields and that flag back.
void SetFieldsAndPlace(const FieldChange& change)
{
    const std::set<std::string> visibleBefore = items::VisibleFieldNames(*change.symbol);
    if (change.part != nullptr) {
        static_cast<void>(items::SetPartFields(*change.symbol, *change.part));
    }
    if (!change.partPlaces.empty()) {
        items::PlacePartFields(*change.symbol, change.partPlaces);
    }
    if (change.valuePlace != nullptr) {
        items::PlaceValueField(*change.symbol, *change.valuePlace);
    }
    const AUTOPLACE_ALGO placed = change.autoplacedBefore;
    if (change.partPlaces.empty() && change.valuePlace == nullptr &&
        (placed == AUTOPLACE_AUTO || placed == AUTOPLACE_MANUAL) &&
        items::VisibleFieldNames(*change.symbol) != visibleBefore) {
        change.symbol->AutoplaceFields(nullptr, placed);
    }
}

// All of it into one commit: removals, text and field changes, sheet moves, then the new items.
void StageInCommit(TOOL_MANAGER& toolManager, StagedPush& staged)
{
    staged.commit = std::make_unique<SCH_COMMIT>(&toolManager);
    // `toRemove` becomes `removed` (ours) only once the push has taken them off the pages (Apply).
    for (const OnPage& item : staged.toRemove) {
        staged.commit->Remove(item.item, item.screen);
    }
    for (const TextChange& change : staged.texts) {
        staged.commit->Modify(change.label, change.screen);
        change.label->SetText(change.after);
    }
    for (const FieldChange& change : staged.fields) {
        staged.commit->Modify(change.symbol, change.screen);
        SetFieldsAndPlace(change);
    }
    for (const SheetMove& move : staged.sheetMoves) {
        staged.commit->Modify(move.sheet, move.screen);
        move.sheet->Move(move.by);
    }
    staged.areSheetsMoved = true;
    for (std::size_t index = 0; index < staged.newItems.size(); ++index) {
        SCH_ITEM* item = staged.newItems[index].release();
        staged.commit->Add(item, staged.newItemScreens[index]);
        staged.added.push_back(OnPage{item, staged.newItemScreens[index]});
    }
    staged.newItems.clear();
}

} // namespace

StagedPush::~StagedPush()
{
    for (const OnPage& item : removed) {
        delete item.item; // NOLINT(cppcoreguidelines-owning-memory): KiCad's push handed them back to us
    }
}

void StageEdits(SCHEMATIC& schematic, TOOL_MANAGER& toolManager, const std::vector<DrawEdit>& edits,
                const schematic::Design& intended, const schematic::SchematicLayout& layoutAfter,
                StagedPush& staged)
{
    // 1. Everything that can fail, with no change to the schematic: find what goes or changes, build what
    //    comes. 2. Stage it all in one commit.
    items::Pages pages(schematic);
    FindRemovalsAndSheets(edits, pages, staged);
    std::set<const DrawnItem*> placed;
    const std::set<std::string> drawnAnew =
        BuildNewItems(edits, intended, layoutAfter, pages, staged, placed);
    PlaceFieldsOfKeptSymbols(edits, intended, layoutAfter, pages, placed, staged);
    FindFieldChanges(intended, drawnAnew, pages, staged);
    StageInCommit(toolManager, staged);
}

void PutChangedBack(StagedPush& staged)
{
    for (const TextChange& change : staged.texts) {
        change.label->SetText(change.before);
    }
    for (const FieldChange& change : staged.fields) {
        change.symbol->GetFields() = change.before;
        change.symbol->SetFieldsAutoplaced(change.autoplacedBefore);
        for (SCH_FIELD& field : change.symbol->GetFields()) {
            field.SetParent(change.symbol);
        }
    }
    if (staged.areSheetsMoved) {
        for (const SheetMove& move : staged.sheetMoves) {
            move.sheet->Move(-move.by);
        }
        staged.areSheetsMoved = false;
    }
}

void StageUndo(SCH_COMMIT& undo, StagedPush& staged)
{
    // Added items go (deleted by the push): the parts on a new page before its sheet symbol, so the page is
    // empty when the sheet takes it down with it.
    for (const OnPage& item : std::views::reverse(staged.added)) {
        undo.Remove(item.item, item.screen);
    }
    for (const OnPage& item : staged.removed) {
        undo.Add(item.item, item.screen); // the same objects, with their IDs
    }
    staged.removed.clear(); // the schematic owns them again
    for (const TextChange& change : staged.texts) {
        undo.Modify(change.label, change.screen);
    }
    for (const FieldChange& change : staged.fields) {
        undo.Modify(change.symbol, change.screen);
    }
    for (const SheetMove& move : staged.sheetMoves) {
        undo.Modify(move.sheet, move.screen);
    }
    PutChangedBack(staged);
}

} // namespace perfboard::kicad_sch::push_detail
