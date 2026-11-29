// schematic MakeScoredSheet (M8b2-T3, T2.6 rule 5): the score's form filled from a hand-made layout of two
// units of one part, a wire, a global label, a power symbol and a PWR_FLAG; every box and point worked out by
// hand.

#include "perfboard/schematic/ScoredSheetFromLayout.hpp"

#include "DrawingTestSupport.hpp"
#include "SchematicTestSupport.hpp"
#include "perfboard/core/EngineException.hpp"

#include <gtest/gtest.h>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::GeoSymbol;
using test_support::P;

constexpr std::int64_t k_mmNm = 1'000'000;

// Dual:Gate, two units: unit 1 pin 1 at (-5.08, 0) pointing right, length 2.54; unit 2 pin 2 at (5.08, 1.27)
// pointing left, length 2.54 (library y up, so on the page (5.08, -1.27)).
std::string DualGate()
{
    return GeoSymbol("Dual:Gate",
                     {{"1", "input", "-5.08 0 0", "2.54", 1}, {"2", "output", "5.08 1.27 180", "2.54", 2}});
}

Design TheDesign()
{
    Part part{"U1",   "Dual:Gate", "G",
              "",     "",          "",
              "page", {},          {{"1", "", PinType::k_Input}, {"2", "", PinType::k_Output}}};
    return Design{{part}, {{"A", {P("U1", "1"), P("U1", "2")}}}, {{"page", ""}}, {}};
}

DrawnItem Item(const DrawnKind kind, const std::string& owner, const std::int32_t unit, const PointNm a,
               const PointNm b = {})
{
    DrawnItem item;
    item.kind = kind;
    item.sheet = "page";
    item.owner = owner;
    item.unit = unit;
    item.aNm = a;
    item.bNm = b;
    return item;
}

TEST(ScoredSheetFromLayoutTest, EachUnitHasItsOwnBoxAndItsPinsAtTheirEnds)
{
    SchematicLayout layout;
    layout.items = {Item(DrawnKind::k_Symbol, "U1", 1, {100 * k_mmNm, 50 * k_mmNm}),
                    Item(DrawnKind::k_Symbol, "U1", 2, {150 * k_mmNm, 50 * k_mmNm}),
                    Item(DrawnKind::k_Wire, "U1", 0, {94'920'000, 50 * k_mmNm}, {92'380'000, 50 * k_mmNm}),
                    Item(DrawnKind::k_GlobalLabel, "U1", 0, {92'380'000, 50 * k_mmNm}),
                    Item(DrawnKind::k_PowerSymbol, "U1", 0, {1, 2}),
                    Item(DrawnKind::k_PwrFlag, "U1", 0, {3, 4}),
                    Item(DrawnKind::k_Symbol, "R9", 1, {0, 0})};
    layout.items.back().sheet = "other"; // another page: left out
    const ScoredSheet sheet = MakeScoredSheet(layout, TheDesign(), {{"Dual:Gate", DualGate()}}, "page");

    // Unit 1: pin 1's end (-5.08, 0) and root (-2.54, 0) at origin (100, 50): box x 94.92..97.46, y 50..50.
    // Unit 2: pin 2's end (5.08, -1.27) and root (2.54, -1.27) at (150, 50): x 152.54..155.08, y 48.73.
    ASSERT_EQ(sheet.parts.size(), 1U);
    ASSERT_EQ(sheet.parts[0].boxesNm.size(), 2U);
    EXPECT_EQ(sheet.parts[0].boxesNm[0], (ScoredBoxNm{{94'920'000, 50'000'000}, {97'460'000, 50'000'000}}));
    EXPECT_EQ(sheet.parts[0].boxesNm[1], (ScoredBoxNm{{152'540'000, 48'730'000}, {155'080'000, 48'730'000}}));
    ASSERT_EQ(sheet.pins.size(), 2U);
    EXPECT_EQ(sheet.pins[0], (ScoredPin{P("U1", "1"), "A", {94'920'000, 50'000'000}}));
    EXPECT_EQ(sheet.pins[1], (ScoredPin{P("U1", "2"), "A", {155'080'000, 48'730'000}}));
    EXPECT_EQ(sheet.wires.size(), 1U);
    ASSERT_EQ(sheet.labels.size(), 1U);
    EXPECT_EQ(sheet.labels[0].kind, ScoredLabelKind::k_Global);
    EXPECT_EQ(sheet.powerSymbolsNm.size(), 1U);
    EXPECT_EQ(sheet.pwrFlags, 1);
}

TEST(ScoredSheetFromLayoutTest, APartTheDesignLacksIsRefused)
{
    SchematicLayout layout;
    layout.items = {Item(DrawnKind::k_Symbol, "U7", 1, {0, 0})};
    EXPECT_THROW(static_cast<void>(MakeScoredSheet(layout, TheDesign(), {}, "page")),
                 perfboard::core::EngineException);
}

} // namespace
