#include "perfboard/schematic/ScoredSheetFromLayout.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/schematic/SymbolText.hpp"

#include <algorithm>
#include <map>
#include <string>
#include <variant>

namespace perfboard::schematic {

namespace {

[[noreturn]] void ThrowBadInput(const std::string& message)
{
    throw core::EngineException(core::ErrorCode::k_InvalidArgument, message);
}

PointNm Plus(const PointNm a, const PointNm b) noexcept
{
    return {a.xNm + b.xNm, a.yNm + b.yNm};
}

// The box round both ends of the unit's pins (and unit 0's), after the unit's turn, rounded out to the grid,
// at `origin`.
ScoredBoxNm UnitBox(const std::vector<PinEnd>& ends, const std::int32_t unit, const PointNm origin,
                    const SymbolTurn turn)
{
    std::optional<ScoredBoxNm> box;
    for (const PinEnd& end : ends) {
        if (end.unit != unit && end.unit != 0) {
            continue;
        }
        for (const PointNm point : {TurnPoint(end.endNm, turn), TurnPoint(end.RootNm(), turn)}) {
            box =
                box ? ScoredBoxNm{{std::min(box->minNm.xNm, point.xNm), std::min(box->minNm.yNm, point.yNm)},
                                  {std::max(box->maxNm.xNm, point.xNm), std::max(box->maxNm.yNm, point.yNm)}}
                    : ScoredBoxNm{point, point};
        }
    }
    if (!box) {
        return ScoredBoxNm{origin, origin};
    }
    return ScoredBoxNm{Plus(origin, {RoundDownToGrid(box->minNm.xNm), RoundDownToGrid(box->minNm.yNm)}),
                       Plus(origin, {RoundUpToGrid(box->maxNm.xNm), RoundUpToGrid(box->maxNm.yNm)})};
}

// The pin ends of a part's symbol, each text read once (by libId).
const std::vector<PinEnd>& EndsOf(const Part& part, const SymbolTexts& symbolTexts,
                                  std::map<std::string, std::vector<PinEnd>>& endsOf)
{
    auto ends = endsOf.find(part.libId);
    if (ends != endsOf.end()) {
        return ends->second;
    }
    const auto text = symbolTexts.find(part.libId);
    if (text == symbolTexts.end()) {
        ThrowBadInput("no symbol text for " + part.libId);
    }
    auto read = ReadSymbolText(text->second);
    if (const auto* reason = std::get_if<std::string>(&read)) {
        ThrowBadInput("the symbol text of " + part.libId + " does not read: " + *reason);
    }
    return endsOf.emplace(part.libId, std::get<SymbolInfo>(std::move(read)).pinEnds).first->second;
}

// One drawn unit of a part: its box, and its pins (of the unit and of unit 0) at their ends.
void AddUnit(const DrawnItem& item, const Design& design, const SymbolTexts& symbolTexts,
             const std::map<PinRef, std::string>& netOf, std::map<std::string, std::vector<PinEnd>>& endsOf,
             ScoredPart& scoredPart, ScoredSheet& scored)
{
    const auto part = std::ranges::find(design.parts, item.owner, &Part::refdes);
    if (part == design.parts.end()) {
        ThrowBadInput("the layout draws " + item.owner + ", which the design does not have");
    }
    const std::vector<PinEnd>& ends = EndsOf(*part, symbolTexts, endsOf);
    scoredPart.refdes = item.owner;
    scoredPart.boxesNm.push_back(UnitBox(ends, item.unit, item.aNm, item.turn));
    for (const PinEnd& end : ends) {
        if (end.unit != item.unit && end.unit != 0) {
            continue;
        }
        const PinRef pin{item.owner, end.number};
        const auto net = netOf.find(pin);
        scored.pins.push_back({pin, net == netOf.end() ? std::string() : net->second,
                               Plus(item.aNm, TurnPoint(end.endNm, item.turn))});
    }
}

} // namespace

ScoredSheet MakeScoredSheet(const SchematicLayout& layout, const Design& design,
                            const SymbolTexts& symbolTexts, const std::string_view sheet)
{
    std::map<PinRef, std::string> netOf;
    for (const Net& net : design.nets) {
        for (const PinRef& pin : net.pins) {
            netOf.emplace(pin, net.name);
        }
    }
    ScoredSheet scored;
    scored.name = std::string(sheet);
    std::map<std::string, ScoredPart> parts;
    std::map<std::string, std::vector<PinEnd>> endsOf; // by libId, each text read once
    for (const DrawnItem& item : layout.items) {
        if (item.sheet != sheet) {
            continue;
        }
        switch (item.kind) {
        case DrawnKind::k_Symbol:
            AddUnit(item, design, symbolTexts, netOf, endsOf, parts[item.owner], scored);
            break;
        case DrawnKind::k_Wire:
            scored.wires.push_back({item.aNm, item.bNm});
            break;
        case DrawnKind::k_GlobalLabel:
            scored.labels.push_back({ScoredLabelKind::k_Global, item.text, item.aNm});
            break;
        case DrawnKind::k_LocalLabel:
            scored.labels.push_back({ScoredLabelKind::k_Local, item.text, item.aNm});
            break;
        case DrawnKind::k_Junction:
            scored.junctions.push_back(item.aNm);
            break;
        case DrawnKind::k_PowerSymbol:
            scored.powerSymbolsNm.push_back(item.aNm);
            break;
        case DrawnKind::k_PwrFlag:
            ++scored.pwrFlags;
            break;
        case DrawnKind::k_SheetSymbol:
            scored.sheetSymbolsNm.push_back({item.aNm, item.bNm});
            break;
        case DrawnKind::k_NoConnect:
        case DrawnKind::k_Field: // fields and titles are shown, not scored
        case DrawnKind::k_Title:
            break;
        }
    }
    for (auto& [refdes, part] : parts) {
        scored.parts.push_back(std::move(part));
    }
    return scored;
}

} // namespace perfboard::schematic
