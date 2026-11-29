// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad_sch/DrawingCompare.hpp"

#include "perfboard/kicad_sch/KicadSchText.hpp"
#include "perfboard/kicad_sch/SchematicItems.hpp"
#include "perfboard/schematic/DrawnGeometry.hpp"
#include "perfboard/schematic/SchematicPage.hpp"

#include <algorithm>
#include <base_units.h>
#include <format>
#include <math/box2.h>
#include <optional>
#include <sch_field.h>
#include <sch_pin.h>
#include <sch_symbol.h>
#include <schematic.h>
#include <set>
#include <utility>

namespace perfboard::kicad_sch {

namespace {

using schematic::DrawnItem;
using schematic::DrawnKind;
using schematic::PointNm;
using schematic::ScoredBoxNm;

// KiCad's default title block (common/drawing_sheet/drawing_sheet_default_description.cpp): 110 x 34 mm,
// inside the 10 mm frame at the paper's bottom right.
constexpr std::int64_t k_frameNm = 10'000'000;
constexpr std::int64_t k_titleBlockWidthNm = 110'000'000;
constexpr std::int64_t k_titleBlockHeightNm = 34'000'000;

PointNm Nm(const VECTOR2I& point)
{
    return {schIUScale.IUToNm(point.x), schIUScale.IUToNm(point.y)};
}

ScoredBoxNm BoxNm(const BOX2I& box)
{
    return {Nm(box.GetOrigin()), Nm(box.GetEnd())};
}

std::string PointText(const PointNm point)
{
    return std::format("({}, {}) nm", point.xNm, point.yNm);
}

std::string Where(const DrawnItem& item)
{
    return std::format("{} {}{} on {}", schematic::ToString(item.kind),
                       item.owner.empty() ? item.text : item.owner,
                       item.pin.empty() ? std::string() : "." + item.pin,
                       item.sheet.empty() ? std::string("the root page") : "sheet " + item.sheet);
}

// How far `kicad` reaches past `layout` on its farthest side (0 when inside).
std::int64_t ReachNm(const ScoredBoxNm& kicad, const ScoredBoxNm& layout)
{
    return std::max({std::int64_t{0}, layout.minNm.xNm - kicad.minNm.xNm, layout.minNm.yNm - kicad.minNm.yNm,
                     kicad.maxNm.xNm - layout.maxNm.xNm, kicad.maxNm.yNm - layout.maxNm.yNm});
}

void AddReach(DrawingCompare& compare, const std::string& kind, const ScoredBoxNm& kicad,
              const ScoredBoxNm& layout, const DrawnItem& item)
{
    BoxReach& reach = compare.boxes[kind];
    ++reach.compared;
    const std::int64_t reachNm = ReachNm(kicad, layout);
    if (reachNm == 0) {
        return;
    }
    ++reach.reachingOut;
    if (reachNm > reach.worstNm) {
        reach.worstNm = reachNm;
        reach.worst = Where(item);
    }
}

void ComparePart(DrawingCompare& compare, const DrawnItem& item, SCH_SYMBOL& symbol,
                 const SCH_SHEET_PATH& path, const schematic::Design& design,
                 const schematic::SymbolTexts& texts)
{
    ++compare.symbolsCompared;
    std::multiset<std::pair<std::string, PointNm>> kicadPins;
    for (SCH_PIN* pin : symbol.GetPins(&path)) {
        kicadPins.emplace(ToText(pin->GetNumber()), Nm(pin->GetPosition()));
    }
    for (const schematic::DrawnPinEnd& end : schematic::LayoutPinEnds(item, design, texts)) {
        ++compare.pinsCompared;
        const auto found = kicadPins.find({end.number, end.endNm});
        if (found != kicadPins.end()) {
            kicadPins.erase(found);
            continue;
        }
        const auto other = std::ranges::find(kicadPins, end.number, &std::pair<std::string, PointNm>::first);
        compare.pinsOff.push_back(
            std::format("{}.{} on {}: KiCad at {}, the layout at {}", item.owner, end.number,
                        item.sheet.empty() ? std::string("the root page") : "sheet " + item.sheet,
                        other == kicadPins.end() ? std::string("nowhere") : PointText(other->second),
                        PointText(end.endNm)));
    }
    for (const auto& [number, at] : kicadPins) {
        compare.pinsOff.push_back(std::format("{}.{}: KiCad draws it at {}, the layout has no such pin",
                                              item.owner, number, PointText(at)));
    }
    const std::optional<ScoredBoxNm> body = schematic::LayoutBoxOf(item, design, texts);
    if (body && ReachNm(BoxNm(symbol.GetBodyAndPinsBoundingBox()), *body) > 0) {
        compare.bodiesNotHeld.push_back(
            std::format("{} unit {} on {}: KiCad's body and pins reach {} nm out", item.owner, item.unit,
                        item.sheet, ReachNm(BoxNm(symbol.GetBodyAndPinsBoundingBox()), *body)));
    }
}

// The KiCad symbol of a field item: its part's unit, or its power symbol.
SCH_SYMBOL* SymbolOfField(const DrawnItem& field, const schematic::SchematicLayout& layout,
                          const items::Pages& pages)
{
    if (const DrawnItem* power = schematic::PowerSymbolOfField(layout, field)) {
        return dynamic_cast<SCH_SYMBOL*>(items::FindItem(*power, pages));
    }
    const auto unit = std::ranges::find_if(layout.items, [&field](const DrawnItem& item) {
        return item.kind == DrawnKind::k_Symbol && item.sheet == field.sheet && item.owner == field.owner &&
               item.unit == field.unit;
    });
    return unit == layout.items.end() ? nullptr : dynamic_cast<SCH_SYMBOL*>(items::FindItem(*unit, pages));
}

void CompareField(DrawingCompare& compare, const DrawnItem& field, const schematic::SchematicLayout& layout,
                  const items::Pages& pages)
{
    SCH_SYMBOL* symbol = SymbolOfField(field, layout, pages);
    const bool isPower = schematic::PowerSymbolOfField(layout, field) != nullptr;
    const SCH_FIELD* kicad = nullptr;
    if (symbol != nullptr) {
        kicad = isPower ? symbol->GetField(FIELD_T::VALUE) : items::FindFieldNamed(*symbol, field.pin);
    }
    if (kicad == nullptr) {
        compare.fieldsNotFound.push_back(Where(field));
        return;
    }
    AddReach(compare, isPower ? "power value" : "field", BoxNm(kicad->GetBoundingBox()),
             ScoredBoxNm{field.aNm, field.bNm}, field);
}

// B872: the layout's items whose box (or a wire's run) reaches into the title block of their page.
void CheckTitleBlock(DrawingCompare& compare, const DrawnItem& item, const schematic::SchematicLayout& layout,
                     const schematic::Design& design, const schematic::SymbolTexts& texts)
{
    const schematic::PageArea& paper = schematic::AreaOf(schematic::PageOfSheet(layout, item.sheet));
    const ScoredBoxNm block{
        {paper.widthNm - k_frameNm - k_titleBlockWidthNm, paper.heightNm - k_frameNm - k_titleBlockHeightNm},
        {paper.widthNm - k_frameNm, paper.heightNm - k_frameNm}};
    std::optional<ScoredBoxNm> box;
    if (item.kind == DrawnKind::k_Wire || item.kind == DrawnKind::k_SheetSymbol) {
        box = ScoredBoxNm{{std::min(item.aNm.xNm, item.bNm.xNm), std::min(item.aNm.yNm, item.bNm.yNm)},
                          {std::max(item.aNm.xNm, item.bNm.xNm), std::max(item.aNm.yNm, item.bNm.yNm)}};
    } else if (item.kind == DrawnKind::k_Junction) {
        box = ScoredBoxNm{item.aNm, item.aNm};
    } else {
        box = schematic::LayoutBoxOf(item, design, texts);
    }
    const bool isIn = box && box->maxNm.xNm > block.minNm.xNm && box->minNm.xNm < block.maxNm.xNm &&
                      box->maxNm.yNm > block.minNm.yNm && box->minNm.yNm < block.maxNm.yNm;
    if (isIn) {
        compare.inTitleBlock.push_back(Where(item));
    }
}

} // namespace

DrawingCompare CompareDrawing(SCHEMATIC& schematic, const schematic::SchematicLayout& layout,
                              const schematic::Design& design, const schematic::SymbolTexts& symbolTexts)
{
    const items::Pages pages(schematic);
    DrawingCompare compare;
    for (const DrawnItem& item : layout.items) {
        CheckTitleBlock(compare, item, layout, design, symbolTexts);
        switch (item.kind) {
        case DrawnKind::k_Symbol: {
            auto* symbol = dynamic_cast<SCH_SYMBOL*>(items::FindItem(item, pages));
            if (symbol != nullptr) {
                ComparePart(compare, item, *symbol, pages.GetPathConst(item.sheet), design, symbolTexts);
            }
            break;
        }
        case DrawnKind::k_PowerSymbol:
        case DrawnKind::k_PwrFlag: {
            auto* symbol = dynamic_cast<SCH_SYMBOL*>(items::FindItem(item, pages));
            const std::optional<ScoredBoxNm> layoutBox = schematic::LayoutBoxOf(item, design, symbolTexts);
            if (symbol != nullptr && layoutBox) {
                AddReach(compare, std::string(schematic::ToString(item.kind)),
                         BoxNm(symbol->GetBodyAndPinsBoundingBox()), *layoutBox, item);
            }
            break;
        }
        case DrawnKind::k_GlobalLabel:
        case DrawnKind::k_LocalLabel:
        case DrawnKind::k_NoConnect:
        case DrawnKind::k_Title: {
            const std::optional<ScoredBoxNm> layoutBox = schematic::LayoutBoxOf(item, design, symbolTexts);
            if (layoutBox) {
                AddReach(compare, std::string(schematic::ToString(item.kind)),
                         BoxNm(items::FindItem(item, pages)->GetBoundingBox()), *layoutBox, item);
            }
            break;
        }
        case DrawnKind::k_Field:
            CompareField(compare, item, layout, pages);
            break;
        case DrawnKind::k_SheetSymbol:
        case DrawnKind::k_Wire:
        case DrawnKind::k_Junction:
            break;
        }
    }
    return compare;
}

} // namespace perfboard::kicad_sch
