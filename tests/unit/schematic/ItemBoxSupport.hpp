// The box a drawn item of the readable drawing takes on its page, by the layout's own boxes (TidyShapes.hpp,
// the ones T3 measured in KiCad): for the tests that measure where items stand, and for the runner's
// pictures. Used by tests only.
#pragma once

#include "perfboard/schematic/Design.hpp"
#include "perfboard/schematic/SchematicLayout.hpp"
#include "perfboard/schematic/TidyShapes.hpp"

#include <algorithm>
#include <gtest/gtest.h>
#include <string>
#include <variant>

namespace perfboard::schematic::test_support {

// A part's symbol geometry as the layout reads it; a test failure (and an empty geometry) when it does not
// read.
inline tidy_detail::SymbolGeometry GeometryOf(const Design& design, const SymbolTexts& texts,
                                              const std::string& refdes)
{
    const auto part = std::ranges::find(design.parts, refdes, &Part::refdes);
    if (part == design.parts.end() || !texts.contains(part->libId)) {
        ADD_FAILURE() << "no part or no symbol text for " << refdes;
        return {};
    }
    auto read = tidy_detail::ReadGeometry(*part, texts.at(part->libId));
    if (const auto* refusal = std::get_if<SchErrorInfo>(&read)) {
        ADD_FAILURE() << refusal->message;
        return {};
    }
    return std::get<tidy_detail::SymbolGeometry>(std::move(read));
}

// The item's box on the page: a symbol's body box (A3), a label's, a power symbol's or a flag's body, a
// no-connect flag's, a field's, a title's and a sheet symbol's own box, a wire's two ends; a junction is its
// point.
inline tidy_detail::Box ItemBoxNm(const Design& design, const SymbolTexts& texts, const DrawnItem& item)
{
    using tidy_detail::Box;
    switch (item.kind) {
    case DrawnKind::k_Symbol:
        return tidy_detail::Moved(
            tidy_detail::BodyBoxNm(GeometryOf(design, texts, item.owner), item.unit, item.turn), item.aNm);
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
    case DrawnKind::k_Wire:
    case DrawnKind::k_Field:
    case DrawnKind::k_Title:
    case DrawnKind::k_SheetSymbol:
        return Box{PointNm{std::min(item.aNm.xNm, item.bNm.xNm), std::min(item.aNm.yNm, item.bNm.yNm)},
                   PointNm{std::max(item.aNm.xNm, item.bNm.xNm), std::max(item.aNm.yNm, item.bNm.yNm)}};
    case DrawnKind::k_Junction:
        return Box{item.aNm, item.aNm};
    }
    return Box{item.aNm, item.aNm};
}

} // namespace perfboard::schematic::test_support
