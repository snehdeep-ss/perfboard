// schematic LayoutSheets (M8b2-T6a-1, T2.9 A8 and A9; M8b2-T6a-1b D5): a part that finds no place in its
// block goes to the page's loose row (A12), drawn alone with its labels and power symbols, by both ways a
// part is placed: a small part (SmallPlacer) and a rail row (PutRow, B586); and a k_RailOther part stands
// beside its block's rail row (B588).

#include "TidyTestSupport.hpp"
#include "perfboard/schematic/LayoutRules.hpp"

#include <algorithm>
#include <cstdint>
#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::Of;
using test_support::P;
using test_support::Placed;
using test_support::TidyCase;

// U1 shares four signal nets with U2, so it has the most and comes first in A11's order (U2 has three of them
// and its own `extra`).
void TwoChips(TidyCase& tidy)
{
    tidy.Add("U1", "MCU:Chip8");
    tidy.Add("U2", "MCU:Chip8");
    for (const char* pin : {"3", "4", "5"}) {
        tidy.Connect(std::string("S") + pin, {P("U1", pin), P("U2", pin)});
    }
    tidy.Connect("S6", {P("U1", "6")});
}

// The parts of the page's bottom line: those whose origin is lowest on the page.
std::vector<std::string> BottomParts(const SchematicLayout& layout)
{
    std::int64_t lowestNm = 0;
    for (const PartPlacement& part : layout.parts) {
        lowestNm = std::max(lowestNm, part.originNm.yNm);
    }
    std::vector<std::string> bottom;
    for (const PartPlacement& part : layout.parts) {
        if (part.originNm.yNm == lowestNm) {
            bottom.push_back(part.refdes);
        }
    }
    return bottom;
}

// The number of items of `kind` that belong to `refdes`'s pin `pin`.
std::size_t ItemsAt(const SchematicLayout& layout, const DrawnKind kind, const std::string& refdes,
                    const std::string& pin)
{
    return static_cast<std::size_t>(std::ranges::count_if(layout.items, [&](const DrawnItem& item) {
        return item.kind == kind && item.owner == refdes && item.pin == pin;
    }));
}

// The page's laid-out notes: the parts in its loose row.
std::int32_t LooseParts(const DrawResult& result)
{
    std::int32_t loose = 0;
    for (const SheetLayoutNote& note : result.sheetNotes) {
        loose += note.looseParts;
    }
    return loose;
}

TEST(TidyFullBlockTest, APartWithNoPlaceInItsBlockStandsInTheLooseRowWithItsLabels)
{
    // 62 resistors from U2's rail, each to a net of its own (k_RailOther; the block has no rail row, so each
    // goes to the free place nearest its wanted place). 60 find a place within k_placeScanSteps; the last two
    // stand in the loose row, each with its rail's power symbol and its own net's label.
    TidyCase tidy;
    TwoChips(tidy);
    std::vector<PinRef> rail{P("U2", "1")};
    for (std::int32_t index = 1; index <= 62; ++index) {
        const std::string refdes = "R" + std::to_string(index);
        tidy.Add(refdes, "Device:R");
        rail.push_back(P(refdes, "1"));
        tidy.Connect("L" + std::to_string(index), {P(refdes, "2")});
    }
    tidy.Connect("+3V3", rail);
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << test_support::TidyRefusalText(result);
    EXPECT_EQ(tidy.Check(result.layoutAfter), std::vector<DrawingProblem>{});
    EXPECT_EQ(CountOverlaps(result.layoutAfter, tidy.GetDesignConst(), tidy.GetTextsConst(), "s"), 0);
    EXPECT_EQ(LooseParts(result), 2);
    const std::vector<std::string> bottom = BottomParts(result.layoutAfter);
    ASSERT_EQ(bottom.size(), 2U);
    for (const std::string& refdes : bottom) {
        EXPECT_EQ(refdes.front(), 'R') << refdes;
        EXPECT_EQ(ItemsAt(result.layoutAfter, DrawnKind::k_PowerSymbol, refdes, "1"), 1U) << refdes;
        const std::string net = "L" + refdes.substr(1);
        EXPECT_EQ(Of(result.layoutAfter, DrawnKind::k_LocalLabel, net).size(), 1U) << net;
    }
}

TEST(TidyFullBlockTest, ARailRowWithNoPlaceSendsItsPartsToTheLooseRow)
{
    // 84 capacitors on U2's rail: rows take the chip's four sides in turn, each row as wide as R4's range
    // allows, and later rows go to the nearest free place; the last row finds none, and its two parts stand
    // in the loose row, each with its own two power symbols.
    TidyCase tidy;
    TwoChips(tidy);
    std::vector<PinRef> rail{P("U2", "1")};
    std::vector<PinRef> ground{P("U2", "8")};
    for (std::int32_t index = 1; index <= 84; ++index) {
        const std::string refdes = "C" + std::to_string(index);
        tidy.Add(refdes, "Device:C");
        rail.push_back(P(refdes, "1"));
        ground.push_back(P(refdes, "2"));
    }
    tidy.Connect("+3V3", rail);
    tidy.Connect("GND", ground);
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << test_support::TidyRefusalText(result);
    EXPECT_EQ(tidy.Check(result.layoutAfter), std::vector<DrawingProblem>{});
    EXPECT_EQ(CountOverlaps(result.layoutAfter, tidy.GetDesignConst(), tidy.GetTextsConst(), "s"), 0);
    EXPECT_EQ(LooseParts(result), 2);
    const std::vector<std::string> bottom = BottomParts(result.layoutAfter);
    ASSERT_EQ(bottom.size(), 2U);
    for (const std::string& refdes : bottom) {
        EXPECT_EQ(refdes.front(), 'C') << refdes;
        EXPECT_EQ(ItemsAt(result.layoutAfter, DrawnKind::k_PowerSymbol, refdes, "1"), 1U) << refdes;
        EXPECT_EQ(ItemsAt(result.layoutAfter, DrawnKind::k_PowerSymbol, refdes, "2"), 1U) << refdes;
    }
}

TEST(TidyFullBlockTest, ARailOtherPartStandsBesideItsBlocksRailRow)
{
    // C1 decouples U1's +3V3 (a row of one); R1 joins +3V3 to +5V (k_RailOther). R1 stands just right of the
    // row, level with it, its up pin up, a power symbol on each of its two rail pins.
    TidyCase tidy;
    tidy.Add("U1", "MCU:Chip8");
    tidy.Add("C1", "Device:C");
    tidy.Add("R1", "Device:R");
    tidy.Connect("+3V3", {P("U1", "1"), P("C1", "1"), P("R1", "1")});
    tidy.Connect("GND", {P("U1", "8"), P("C1", "2")});
    tidy.Connect("+5V", {P("R1", "2")});
    tidy.Connect("A", {P("U1", "2")});
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << test_support::TidyRefusalText(result);
    EXPECT_EQ(tidy.Check(result.layoutAfter), std::vector<DrawingProblem>{});
    const PointNm row = Placed(result.layoutAfter, "C1").originNm;
    const PointNm part = Placed(result.layoutAfter, "R1").originNm;
    EXPECT_GT(part.xNm, row.xNm);
    EXPECT_LE(part.xNm - row.xNm, 12 * k_gridNm); // beside it: a part's width and a few steps
    EXPECT_LE(std::max(part.yNm, row.yNm) - std::min(part.yNm, row.yNm), 4 * k_gridNm);
    EXPECT_EQ(Placed(result.layoutAfter, "R1").turn, SymbolTurn{}); // pin 1 (+3V3) up, as drawn
    EXPECT_EQ(ItemsAt(result.layoutAfter, DrawnKind::k_PowerSymbol, "R1", "1"), 1U);
    EXPECT_EQ(ItemsAt(result.layoutAfter, DrawnKind::k_PowerSymbol, "R1", "2"), 1U);
}

} // namespace
