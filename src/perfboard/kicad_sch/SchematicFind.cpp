// License: GPL-3.0-or-later (links KiCad).
//
// SchematicItems.hpp's finding: the KiCad items a drawing's items are, found again on their pages (split from
// SchematicItems.cpp for its length, M8b2-T6b).

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad_sch/SchematicItems.hpp"

#include <format>
#include <layer_ids.h>
#include <sch_junction.h>
#include <sch_label.h>
#include <sch_line.h>
#include <sch_no_connect.h>
#include <sch_screen.h>
#include <sch_sheet.h>
#include <sch_symbol.h>
#include <sch_text.h>
#include <string>
#include <vector>

namespace perfboard::kicad_sch::items {

namespace {

using schematic::DrawnItem;
using schematic::DrawnKind;

wxString Wx(const std::string& text)
{
    return wxString::FromUTF8(text);
}

bool IsSymbolOf(const SCH_SYMBOL& symbol, const SCH_SHEET_PATH& path, const std::string& reference)
{
    return symbol.GetRef(&path) == Wx(reference);
}

std::vector<SCH_ITEM*> Matching(SCH_SCREEN& screen, const KICAD_T type, const auto& isMatch)
{
    std::vector<SCH_ITEM*> found;
    for (SCH_ITEM* candidate : screen.Items().OfType(type)) {
        if (isMatch(*candidate)) {
            found.push_back(candidate);
        }
    }
    return found;
}

// A part's unit, a power symbol or a PWR_FLAG: by its reference, its place and (a part's) its unit.
std::vector<SCH_ITEM*> FindSymbols(const DrawnItem& item, const SCH_SHEET_PATH& path)
{
    const bool isPart = item.kind == DrawnKind::k_Symbol;
    const std::string& reference = isPart ? item.owner : item.reference;
    const VECTOR2I at = ToKicadPoint(item.aNm);
    return Matching(*path.LastScreen(), SCH_SYMBOL_T, [&](const SCH_ITEM& candidate) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): type checked (OfType)
        const auto& symbol = static_cast<const SCH_SYMBOL&>(candidate);
        return IsSymbolOf(symbol, path, reference) && symbol.GetPosition() == at &&
               (!isPart || symbol.GetUnit() == item.unit);
    });
}

// A label of KiCad's `type` at the item's point with its text.
std::vector<SCH_ITEM*> FindLabels(const DrawnItem& item, SCH_SCREEN& screen, const KICAD_T type)
{
    const VECTOR2I at = ToKicadPoint(item.aNm);
    return Matching(screen, type, [&](const SCH_ITEM& candidate) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): type checked (OfType)
        const auto& label = static_cast<const SCH_LABEL_BASE&>(candidate);
        return label.GetPosition() == at && label.GetText() == Wx(item.text);
    });
}

} // namespace

SCH_ITEM* FindItem(const DrawnItem& item, const Pages& pages)
{
    const SCH_SHEET_PATH& path = pages.GetPathConst(item.sheet);
    SCH_SCREEN& screen = *path.LastScreen();
    // A title's place is its box's middle (TextCentre): its box's corners need not be whole KiCad units.
    const VECTOR2I at = item.kind == DrawnKind::k_Title ? TextCentre(item) : ToKicadPoint(item.aNm);
    const auto isAt = [&at](const SCH_ITEM& candidate) { return candidate.GetPosition() == at; };
    std::vector<SCH_ITEM*> found;
    switch (item.kind) {
    case DrawnKind::k_Symbol:
    case DrawnKind::k_PowerSymbol:
    case DrawnKind::k_PwrFlag:
        found = FindSymbols(item, path);
        break;
    case DrawnKind::k_Wire: {
        const VECTOR2I end = ToKicadPoint(item.bNm);
        found = Matching(screen, SCH_LINE_T, [&](const SCH_ITEM& candidate) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): type checked (OfType)
            const auto& line = static_cast<const SCH_LINE&>(candidate);
            return line.GetLayer() == LAYER_WIRE && line.GetStartPoint() == at && line.GetEndPoint() == end;
        });
        break;
    }
    case DrawnKind::k_GlobalLabel:
        found = FindLabels(item, screen, SCH_GLOBAL_LABEL_T);
        break;
    case DrawnKind::k_LocalLabel:
        found = FindLabels(item, screen, SCH_LABEL_T);
        break;
    case DrawnKind::k_NoConnect:
        found = Matching(screen, SCH_NO_CONNECT_T, isAt);
        break;
    case DrawnKind::k_Junction:
        found = Matching(screen, SCH_JUNCTION_T, isAt);
        break;
    case DrawnKind::k_SheetSymbol:
        found = Matching(screen, SCH_SHEET_T, [&](const SCH_ITEM& candidate) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): type checked (OfType)
            return static_cast<const SCH_SHEET&>(candidate).GetName() == Wx(item.owner);
        });
        break;
    case DrawnKind::k_Title:
        found = Matching(screen, SCH_TEXT_T, [&](const SCH_ITEM& candidate) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): type checked (OfType)
            const auto& text = static_cast<const SCH_TEXT&>(candidate);
            return text.GetPosition() == at && text.GetText() == Wx(item.text);
        });
        break;
    case DrawnKind::k_Field: // not an item of its own: a field of its symbol
        break;
    }
    if (found.size() != 1) {
        throw core::EngineException(
            core::ErrorCode::k_Internal,
            std::format("the drawing and KiCad's schematic disagree: {} KiCad item(s) for {}", found.size(),
                        Describe(item)));
    }
    return found.front();
}

std::vector<PlacedSymbol> FindPartSymbols(const schematic::Part& part, const Pages& pages)
{
    std::vector<PlacedSymbol> placed;
    if (!pages.Has(part.sheet)) {
        return placed;
    }
    const SCH_SHEET_PATH& path = pages.GetPathConst(part.sheet);
    for (SCH_ITEM* item : path.LastScreen()->Items().OfType(SCH_SYMBOL_T)) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): type checked (OfType)
        auto* symbol = static_cast<SCH_SYMBOL*>(item);
        if (IsSymbolOf(*symbol, path, part.refdes)) {
            placed.push_back(PlacedSymbol{symbol, path.LastScreen()});
        }
    }
    return placed;
}

} // namespace perfboard::kicad_sch::items
