// The readable drawing's tests' made-up designs (M8b2-T6a-1): a chip with pins on four sides, a capacitor
// with its plates, and a small builder of one-sheet designs that lays them out and checks them.
#pragma once

#include "DrawingTestSupport.hpp"
#include "perfboard/schematic/SymbolText.hpp"
#include "perfboard/schematic/TidyLayout.hpp"

#include <algorithm>
#include <gtest/gtest.h>
#include <string>
#include <variant>
#include <vector>

namespace perfboard::schematic::test_support {

// A chip with two pins on each side, 2.54 mm apart: 1, 2 left; 3, 4 bottom; 5, 6 right; 7, 8 top. Its body a
// rectangle from (-5.08, -5.08) to (5.08, 5.08) in the library's axes.
inline std::string QuadChip()
{
    std::string text = GeoSymbol("Test:Quad", {{"1", "bidirectional", "-10.16 1.27 0"},
                                               {"2", "bidirectional", "-10.16 -1.27 0"},
                                               {"3", "bidirectional", "-1.27 -10.16 90"},
                                               {"4", "bidirectional", "1.27 -10.16 90"},
                                               {"5", "bidirectional", "10.16 -1.27 180"},
                                               {"6", "bidirectional", "10.16 1.27 180"},
                                               {"7", "bidirectional", "1.27 10.16 270"},
                                               {"8", "bidirectional", "-1.27 10.16 270"}});
    text.insert(
        text.find("  (symbol \"Quad_1_1\""),
        "  (symbol \"Quad_0_1\" (rectangle (start -5.08 5.08) (end 5.08 -5.08) (stroke (width 0.254))))\n");
    return text;
}

// A capacitor standing along y, its plates 2.032 mm wide: KiCad's Device:C geometry.
inline std::string Capacitor()
{
    std::string text = GeoSymbol(
        "Device:C", {{"1", "passive", "0 3.81 270", "2.794"}, {"2", "passive", "0 -3.81 90", "2.794"}});
    text.insert(
        text.find("  (symbol \"C_1_1\""),
        "  (symbol \"C_0_1\" (polyline (pts (xy -2.032 0.762) (xy 2.032 0.762)) (stroke (width 0.508)))\n"
        "    (polyline (pts (xy -2.032 -0.762) (xy 2.032 -0.762)) (stroke (width 0.508))))\n");
    return text;
}

// A made-up design on one sheet "s", its symbols' texts by libId.
class TidyCase
{
public:
    TidyCase()
    {
        m_texts["Test:Quad"] = QuadChip();
        m_texts["Device:C"] = Capacitor();
        for (const char* libId : {"Device:R", "MCU:Chip8", "Connector:Conn2"}) {
            m_texts[libId] = test_support::DrawLibrary().at(libId);
        }
        m_design.sheets = {{"s", ""}, {"t", ""}};
    }

    // One more sheet under the root page, after "s" and "t".
    void AddSheet(const std::string& name) { m_design.sheets.push_back({name, ""}); }
    // A made-up symbol of the test's own, by its library name.
    void AddSymbol(const std::string& libId, const std::string& text) { m_texts[libId] = text; }
    void Add(const std::string& refdes, const std::string& libId, const std::string& value = "v",
             const std::string& sheet = "s")
    {
        Part part;
        part.refdes = refdes;
        part.libId = libId;
        part.value = value;
        part.sheet = sheet;
        const SymbolInfo info = std::get<SymbolInfo>(ReadSymbolText(m_texts.at(libId)));
        part.pins = info.pins;
        std::ranges::sort(part.pins);
        m_design.parts.push_back(std::move(part));
    }
    // D3: the shown marks of a part added before: its Value's, and its user fields with their own.
    void Show(const std::string& refdes, const bool isValueShown, std::vector<Field> fields = {})
    {
        Part& part = *std::ranges::find(m_design.parts, refdes, &Part::refdes);
        part.isValueShown = isValueShown;
        part.fields = std::move(fields);
    }
    void Connect(const std::string& net, std::vector<PinRef> pins)
    {
        std::ranges::sort(pins);
        m_design.nets.push_back(Net{net, std::move(pins)});
    }
    DrawResult Layout()
    {
        SortDesign(m_design);
        return LayoutSheets({}, m_design, m_texts, Pages());
    }
    [[nodiscard]] const Design& GetDesignConst() const { return m_design; }
    [[nodiscard]] const SymbolTexts& GetTextsConst() const { return m_texts; }
    [[nodiscard]] std::vector<DrawingProblem> Check(const SchematicLayout& layout) const
    {
        return CheckLayout(layout, m_design, m_texts, Pages());
    }
    // Every page: the root and each sheet.
    [[nodiscard]] std::vector<std::string> Pages() const
    {
        std::vector<std::string> pages{""};
        for (const Sheet& sheet : m_design.sheets) {
            pages.push_back(sheet.name);
        }
        return pages;
    }

private:
    Design m_design;
    SymbolTexts m_texts;
};

inline std::vector<DrawnItem> Of(const SchematicLayout& layout, const DrawnKind kind,
                                 const std::string& text = "")
{
    std::vector<DrawnItem> items;
    for (const DrawnItem& item : layout.items) {
        if (item.kind == kind && (text.empty() || item.text == text)) {
            items.push_back(item);
        }
    }
    return items;
}

inline const PartPlacement& Placed(const SchematicLayout& layout, const std::string& refdes)
{
    return *std::ranges::find(layout.parts, refdes, &PartPlacement::refdes);
}

// A pin's end on the page, from the part's placement and its symbol.
inline PointNm EndOf(const TidyCase& tidy, const SchematicLayout& layout, const PinRef& pin)
{
    const PartPlacement& placed = Placed(layout, pin.refdes);
    const auto part = std::ranges::find(tidy.GetDesignConst().parts, pin.refdes, &Part::refdes);
    const SymbolInfo info = std::get<SymbolInfo>(ReadSymbolText(tidy.GetTextsConst().at(part->libId)));
    const auto end = std::ranges::find(info.pinEnds, pin.pin, &PinEnd::number);
    const PointNm turned = TurnPoint(end->endNm, placed.turn);
    return PointNm{placed.originNm.xNm + turned.xNm, placed.originNm.yNm + turned.yNm};
}

inline std::string TidyRefusalText(const DrawResult& result)
{
    return result.refusal ? result.refusal->code + ": " + result.refusal->message : std::string();
}

} // namespace perfboard::schematic::test_support
