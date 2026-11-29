#include "perfboard/schematic/DrawnGeometry.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/schematic/TidyShapes.hpp"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <map>
#include <set>
#include <string_view>
#include <variant>

namespace perfboard::schematic {

namespace {

constexpr std::string_view k_powerFieldPrefix = "power ";
constexpr std::string_view k_flagFieldPrefix = "flag ";

[[noreturn]] void ThrowBadInput(const std::string& message)
{
    throw core::EngineException(core::ErrorCode::k_InvalidArgument, message);
}

tidy_detail::SymbolGeometry GeometryOf(const DrawnItem& symbol, const Design& design,
                                       const SymbolTexts& symbolTexts)
{
    const auto part = std::ranges::find(design.parts, symbol.owner, &Part::refdes);
    if (part == design.parts.end()) {
        ThrowBadInput("the layout draws " + symbol.owner + ", which the design does not have");
    }
    const auto text = symbolTexts.find(part->libId);
    if (text == symbolTexts.end()) {
        ThrowBadInput("no symbol text for " + part->libId);
    }
    auto read = tidy_detail::ReadGeometry(*part, text->second);
    if (auto* refusal = std::get_if<SchErrorInfo>(&read)) {
        ThrowBadInput(refusal->message);
    }
    return std::get<tidy_detail::SymbolGeometry>(std::move(read));
}

} // namespace

LocalNetNames LocalLabelNetNames(const SchematicLayout& layout, const Design& design)
{
    std::set<std::string> named;
    for (const Net& net : design.nets) {
        if (!net.name.empty() && !IsEngineNetName(net.name)) {
            named.insert(net.name);
        }
    }
    std::map<std::string, std::set<std::string>> kicadNames;
    for (const DrawnItem& item : layout.items) {
        if (item.kind == DrawnKind::k_LocalLabel && named.contains(item.text)) {
            kicadNames[item.text].insert(item.sheet.empty() ? "/" + item.text
                                                            : "/" + item.sheet + "/" + item.text);
        }
    }
    LocalNetNames names;
    for (const auto& [net, kicad] : kicadNames) {
        if (kicad.size() == 1) {
            names.emplace(net, *kicad.begin());
        }
    }
    return names;
}

bool TextRunsAlongX(const DrawnItem& item)
{
    const std::int64_t lengthNm = tidy_detail::TextBoxLengthNm(item.text);
    const std::int64_t widthNm = item.bNm.xNm - item.aNm.xNm;
    const std::int64_t heightNm = item.bNm.yNm - item.aNm.yNm;
    return std::abs(widthNm - lengthNm) <= std::abs(heightNm - lengthNm);
}

const DrawnItem* PowerSymbolOfField(const SchematicLayout& layout, const DrawnItem& field)
{
    if (field.kind != DrawnKind::k_Field) {
        return nullptr;
    }
    DrawnKind kind = DrawnKind::k_PowerSymbol;
    std::string pin;
    if (field.pin.starts_with(k_powerFieldPrefix)) {
        pin = field.pin.substr(k_powerFieldPrefix.size());
    } else if (field.pin.starts_with(k_flagFieldPrefix)) {
        kind = DrawnKind::k_PwrFlag;
        pin = field.pin.substr(k_flagFieldPrefix.size());
    } else {
        return nullptr;
    }
    // One owner's pin can carry two symbols of a kind (its own and a rail row's): the field is the one whose
    // box is where the layout puts that symbol's Value (along its body or across it).
    const ScoredBoxNm box{field.aNm, field.bNm};
    const auto isItsValue = [&box, kind](const DrawnItem& symbol) {
        return std::ranges::any_of(
            std::array{tidy_detail::ValueForm::k_Along, tidy_detail::ValueForm::k_Across},
            [&](const tidy_detail::ValueForm form) {
                return (kind == DrawnKind::k_PwrFlag
                            ? tidy_detail::PwrFlagValueBoxNm(symbol.aNm, symbol.direction, form)
                            : tidy_detail::PowerValueBoxNm(symbol.text, symbol.aNm, symbol.direction,
                                                           form)) == box;
            });
    };
    const auto found = std::ranges::find_if(layout.items, [&](const DrawnItem& item) {
        return item.kind == kind && item.sheet == field.sheet && item.owner == field.owner &&
               item.pin == pin && isItsValue(item);
    });
    return found == layout.items.end() ? nullptr : &*found;
}

std::vector<DrawnPinEnd> LayoutPinEnds(const DrawnItem& symbol, const Design& design,
                                       const SymbolTexts& symbolTexts)
{
    const tidy_detail::SymbolGeometry geometry = GeometryOf(symbol, design, symbolTexts);
    std::vector<DrawnPinEnd> ends;
    for (const tidy_detail::TurnedPin& pin : tidy_detail::PinsOfUnit(geometry, symbol.unit, symbol.turn)) {
        ends.push_back({pin.end->number, tidy_detail::Plus(symbol.aNm, pin.atNm)});
    }
    return ends;
}

std::optional<ScoredBoxNm> LayoutBoxOf(const DrawnItem& item, const Design& design,
                                       const SymbolTexts& symbolTexts)
{
    switch (item.kind) {
    case DrawnKind::k_Symbol:
        return tidy_detail::Moved(
            tidy_detail::BodyBoxNm(GeometryOf(item, design, symbolTexts), item.unit, item.turn), item.aNm);
    case DrawnKind::k_GlobalLabel:
    case DrawnKind::k_LocalLabel:
        return tidy_detail::LabelBoxNm(item.kind == DrawnKind::k_GlobalLabel, item.text, item.aNm,
                                       item.direction);
    case DrawnKind::k_PowerSymbol:
        return tidy_detail::PowerBodyBoxNm(item.text, item.aNm, item.direction);
    case DrawnKind::k_PwrFlag:
        return tidy_detail::PwrFlagBodyBoxNm(item.aNm, item.direction);
    case DrawnKind::k_NoConnect:
        return tidy_detail::NoConnectBoxNm(item.aNm);
    case DrawnKind::k_Field:
    case DrawnKind::k_Title:
        return ScoredBoxNm{item.aNm, item.bNm};
    case DrawnKind::k_SheetSymbol:
    case DrawnKind::k_Wire:
    case DrawnKind::k_Junction:
        break;
    }
    return std::nullopt;
}

} // namespace perfboard::schematic
