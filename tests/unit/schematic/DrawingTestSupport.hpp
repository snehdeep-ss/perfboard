// Made-up symbols with real pin geometry, and a small session that plans and draws transactions one after
// another, for the drawing's tests (M8b-T6).

#pragma once

#include "PlannerTestSupport.hpp"
#include "SchematicTestSupport.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"
#include "perfboard/schematic/SchematicRelayout.hpp"

#include <cstdint>
#include <format>
#include <gtest/gtest.h>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::schematic::test_support {

// One pin of a made-up symbol: as KiCad's library writes it, (at x y angle) in mm with y up.
struct GeoPin
{
    std::string number;
    std::string type;
    std::string at; // "x y angle"
    std::string length = "2.54";
    std::int32_t unit = 1;
};

// A symbol's text with these pins, each unit in its own sub-symbol "<item>_<unit>_1".
inline std::string GeoSymbol(const std::string& name, const std::vector<GeoPin>& pins)
{
    const std::string item = name.substr(name.find(':') + 1);
    std::string text = std::format(
        "(symbol \"{}\"\n  (property \"Reference\" \"X\")\n  (property \"Value\" \"{}\")\n", name, item);
    std::set<std::int32_t> units;
    for (const GeoPin& pin : pins) {
        units.insert(pin.unit);
    }
    for (const std::int32_t unit : units) {
        text += std::format("  (symbol \"{}_{}_1\"\n", item, unit);
        for (const GeoPin& pin : pins) {
            if (pin.unit == unit) {
                text += std::format("    (pin {} line (at {}) (length {}) (name \"P{}\") (number \"{}\"))\n",
                                    pin.type, pin.at, pin.length, pin.number, pin.number);
            }
        }
        text += "  )\n";
    }
    return text + ")\n";
}

// The drawing's made-up library:
// - Device:R, KiCad's own resistor geometry: pin 1 at (0, 3.81) pointing down into the body, pin 2 at
//   (0, -3.81), length 1.27. On the page (y down): pin 1's end is 3.81 mm up, its wire goes up.
// - Regulator:LDO: 1 IN power_in on the left (-7.62, 0), 3 OUT power_out on the right (7.62, 0), 2 GND
// power_in
//   at the bottom (0, -7.62).
// - MCU:Chip8: pins 1 to 4 on the left (x -10.16, y 3.81 down to -3.81), 5 to 8 on the right (y -3.81 up to
//   3.81); 1 VDD power_in, 8 GND power_in, the others bidirectional.
// - Connector:Conn2: pins 1 and 2 on the left (x -5.08, y 1.27 and -1.27).
// - Odd:OffGrid: one pin at (0.635, 0): off the 1.27 mm grid.
// - Odd:Stacked: pins 1 and 2 stacked at (-5.08, 0) pointing right (B525), pin 3 at (5.08, 0) pointing left.
// - Odd:Crowded: pin 1 at (0, 0) pointing right, pin 2 at (-2.54, 0) pointing up: pin 1's stub ends on pin 2.
inline const std::map<std::string, std::string>& DrawLibrary()
{
    static const std::map<std::string, std::string> library = {
        {"Device:R", GeoSymbol("Device:R", {{"1", "passive", "0 3.81 270", "1.27"},
                                            {"2", "passive", "0 -3.81 90", "1.27"}})},
        {"Regulator:LDO", GeoSymbol("Regulator:LDO", {{"1", "power_in", "-7.62 0 0"},
                                                      {"2", "power_in", "0 -7.62 90"},
                                                      {"3", "power_out", "7.62 0 180"}})},
        {"MCU:Chip8", GeoSymbol("MCU:Chip8", {{"1", "power_in", "-10.16 3.81 0"},
                                              {"2", "bidirectional", "-10.16 1.27 0"},
                                              {"3", "bidirectional", "-10.16 -1.27 0"},
                                              {"4", "bidirectional", "-10.16 -3.81 0"},
                                              {"5", "bidirectional", "10.16 -3.81 180"},
                                              {"6", "bidirectional", "10.16 -1.27 180"},
                                              {"7", "bidirectional", "10.16 1.27 180"},
                                              {"8", "power_in", "10.16 3.81 180"}})},
        {"Connector:Conn2",
         GeoSymbol("Connector:Conn2", {{"1", "passive", "-5.08 1.27 0"}, {"2", "passive", "-5.08 -1.27 0"}})},
        {"Odd:OffGrid", GeoSymbol("Odd:OffGrid", {{"1", "passive", "0.635 0 0"}})},
        {"Odd:Stacked", GeoSymbol("Odd:Stacked", {{"1", "passive", "-5.08 0 0"},
                                                  {"2", "passive", "-5.08 0 0"},
                                                  {"3", "passive", "5.08 0 180"}})},
        {"Odd:Crowded",
         GeoSymbol("Odd:Crowded", {{"1", "passive", "0 0 0"}, {"2", "passive", "-2.54 0 270"}})},
    };
    return library;
}

inline std::optional<std::string> DrawLibraryLookup(const std::string& libId)
{
    const auto found = DrawLibrary().find(libId);
    return found == DrawLibrary().end() ? std::nullopt : std::optional<std::string>(found->second);
}

constexpr std::int64_t Mm(const double mm)
{
    // Only for test constants written in mm with at most 2 decimals: exact after rounding.
    return static_cast<std::int64_t>((mm * 1'000'000.0) + (mm < 0 ? -0.5 : 0.5));
}

inline PointNm AtMm(const double xMm, const double yMm)
{
    return PointNm{Mm(xMm), Mm(yMm)};
}

// Plans and draws transactions one after another, as the session (M8b-T7) will.
class DrawSession
{
public:
    // Plans `ops` (every op must be accepted) and draws them; keeps the result unless it was refused.
    DrawResult Apply(std::vector<SchOp> ops)
    {
        const SchematicPlan plan =
            PlanSchematicTransaction(Transaction(std::move(ops)), m_design, m_revision, DrawLibraryLookup);
        EXPECT_FALSE(plan.transactionError.has_value());
        for (const SchOpResult& result : plan.results) {
            EXPECT_EQ(result.status, SchOpResult::Status::k_Ok)
                << result.opId << ": "
                << (result.error ? result.error->code + " " + result.error->message : "");
        }
        DrawResult drawn = DrawTransaction(m_layout, plan, DrawLibrary());
        if (!drawn.refusal) {
            m_design = plan.designAfter;
            m_layout = drawn.layoutAfter;
            ++m_revision;
        }
        return drawn;
    }

    // M8b2-T8: the re-layout op on the session (RelayoutSheets with the library's texts); kept unless
    // refused, as one revision.
    Relayout Tidy(const std::vector<std::string>& sheets)
    {
        Relayout relayout = RelayoutSheets(m_layout, m_design, DrawLibrary(), sheets);
        if (!relayout.drawn.refusal) {
            m_layout = relayout.drawn.layoutAfter;
            ++m_revision;
        }
        return relayout;
    }

    [[nodiscard]] const SchematicLayout& GetLayoutConst() const { return m_layout; }
    [[nodiscard]] const Design& GetDesignConst() const { return m_design; }
    // FOR A TEST'S MADE-UP STATE: the session goes on from `layout`.
    void SetLayout(SchematicLayout layout) { m_layout = std::move(layout); }

private:
    Design m_design;
    SchematicLayout m_layout;
    std::uint64_t m_revision = 0;
};

// The items of one owner, in the layout's order.
inline std::vector<DrawnItem> ItemsOf(const SchematicLayout& layout, const std::string& owner)
{
    std::vector<DrawnItem> items;
    for (const DrawnItem& item : layout.items) {
        if (item.owner == owner) {
            items.push_back(item);
        }
    }
    return items;
}

// The one item of this kind for this pin; a default item (and a test failure) when there is not exactly one.
inline DrawnItem ItemAt(const SchematicLayout& layout, const DrawnKind kind, const std::string& owner,
                        const std::string& pin)
{
    std::vector<DrawnItem> found;
    for (const DrawnItem& item : layout.items) {
        if (item.kind == kind && item.owner == owner && item.pin == pin) {
            found.push_back(item);
        }
    }
    EXPECT_EQ(found.size(), 1U) << ToString(kind) << " of " << owner << "." << pin;
    return found.size() == 1 ? found.front() : DrawnItem{};
}

// A refusal's message and hint; empty when the result is not refused.
inline std::string RefusalText(const DrawResult& result)
{
    return result.refusal ? result.refusal->message : "";
}

inline std::string HintText(const DrawResult& result)
{
    return result.refusal ? result.refusal->hint : "";
}

inline std::optional<PartPlacement> PlacementOf(const SchematicLayout& layout, const std::string& refdes)
{
    for (const PartPlacement& placed : layout.parts) {
        if (placed.refdes == refdes) {
            return placed;
        }
    }
    return std::nullopt;
}

} // namespace perfboard::schematic::test_support
