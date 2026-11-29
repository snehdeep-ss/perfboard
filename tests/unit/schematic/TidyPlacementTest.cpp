// schematic LayoutSheets (M8b2-T6a-1, T2.9 A8 to A12): where blocks, rows and parts go, and the refusals when
// they find no place. Each test holds a rule a review round (2026-11-23) found broken or untested.

#include "ItemBoxSupport.hpp"
#include "TidyTestSupport.hpp"
#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/TidyParts.hpp"

#include <algorithm>
#include <cstdint>
#include <format>
#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::EndOf;
using test_support::GeoPin;
using test_support::GeoSymbol;
using test_support::Of;
using test_support::P;
using test_support::Placed;
using test_support::TidyCase;

std::string RefusalText(const DrawResult& result)
{
    return test_support::TidyRefusalText(result);
}

// The area's right and bottom edges (LayoutRules.hpp).
constexpr std::int64_t k_areaRightNm = AreaOf(PageSize::k_A3).MaxNm().xNm;

// A connector with two rows of pins, `perSide` on the left (odd numbers) and as many on the right (even).
std::string DualRowHeader(const std::string& name, const std::int32_t perSide)
{
    std::vector<GeoPin> pins;
    pins.reserve(2 * static_cast<std::size_t>(perSide));
    for (std::int32_t row = 0; row < perSide; ++row) {
        const double y = 1.27 - (2.54 * row);
        pins.push_back({std::to_string((2 * row) + 1), "passive", std::format("-5.08 {} 0", y)});
        pins.push_back({std::to_string((2 * row) + 2), "passive", std::format("5.08 {} 180", y)});
    }
    return GeoSymbol(name, pins);
}

// An item's box on the page (a label's, a body's, a field's: ItemBoxSupport.hpp).
tidy_detail::Box BoxOf(const TidyCase& tidy, const DrawnItem& item)
{
    return test_support::ItemBoxNm(tidy.GetDesignConst(), tidy.GetTextsConst(), item);
}

// ---- A10 and A11.3: blocks against the area's edges ----

TEST(TidyPlacementTest, AConnectorWithPinsOnTheOuterSideIsMirrored)
{
    // Connector:Conn2 has its pins on its left. In the left column that side faces the page's edge, so it is
    // mirrored and its pins face the page's inside (A10).
    TidyCase tidy;
    tidy.Add("U1", "MCU:Chip8");
    tidy.Add("J1", "Connector:Conn2");
    tidy.Connect("A", {P("U1", "2"), P("J1", "1")});
    tidy.Connect("B", {P("U1", "3"), P("J1", "2")});
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << RefusalText(result);
    EXPECT_EQ(tidy.Check(result.layoutAfter), std::vector<DrawingProblem>{});
    EXPECT_TRUE(Placed(result.layoutAfter, "J1").turn.isMirrored);
    EXPECT_LT(Placed(result.layoutAfter, "J1").originNm.xNm, Placed(result.layoutAfter, "U1").originNm.xNm);
    EXPECT_GT(EndOf(tidy, result.layoutAfter, P("J1", "1")).xNm,
              Placed(result.layoutAfter, "J1").originNm.xNm);
    // The left column stands against the area's left edge: its block's box (the connector's body, fields and
    // labels) starts inside the area, less than one grid step from the edge (A11.3's smallest offset).
    std::int64_t blockLeftNm = k_areaRightNm;
    for (const DrawnItem& item : result.layoutAfter.items) {
        if (item.owner == "J1") {
            blockLeftNm = std::min(blockLeftNm, BoxOf(tidy, item).minNm.xNm);
        }
    }
    EXPECT_GE(blockLeftNm, k_pageAreaMinNm.xNm);
    EXPECT_LT(blockLeftNm, k_pageAreaMinNm.xNm + k_gridNm);
    // Equal pins on both sides: not mirrored.
    TidyCase dual;
    dual.AddSymbol("Conn:Dual2", DualRowHeader("Conn:Dual2", 2));
    dual.Add("U1", "MCU:Chip8");
    dual.Add("J1", "Conn:Dual2");
    dual.Connect("A", {P("U1", "2"), P("J1", "1")});
    dual.Connect("B", {P("U1", "3"), P("J1", "2")});
    const DrawResult notMirrored = dual.Layout();
    ASSERT_FALSE(notMirrored.refusal) << RefusalText(notMirrored);
    EXPECT_FALSE(Placed(notMirrored.layoutAfter, "J1").turn.isMirrored);
}

// Two chips; the connector shares its nets with the one the order puts second, so it stands in the right
// column (A10). Its right-hand labels make its box's right edge fall off the grid for some names.
TEST(TidyPlacementTest, AConnectorInTheRightColumnStaysInsideTheArea)
{
    for (const std::string name : {"+5V", "+3V3", "+12V", "VBUS", "VCC", "+1V8", "+3.3VA", "VDDIO"}) {
        TidyCase tidy;
        tidy.AddSymbol("Conn:Dual2", DualRowHeader("Conn:Dual2", 2));
        tidy.Add("U1", "MCU:Chip8");
        tidy.Add("U2", "MCU:Chip8");
        tidy.Add("J1", "Conn:Dual2");
        // U1 has the most signal nets (three to U2, three to its resistors), so it comes first in the order
        // and U2 second; the connector shares its nets with U2 only.
        tidy.Connect("A1", {P("U1", "2"), P("U2", "2")});
        tidy.Connect("A2", {P("U1", "3"), P("U2", "3")});
        tidy.Connect("A3", {P("U1", "4"), P("U2", "4")});
        for (const char* pin : {"5", "6", "7"}) {
            const std::string resistor = std::string("R") + pin;
            tidy.Add(resistor, "Device:R");
            tidy.Connect(std::string("S") + pin, {P("U1", pin), P(resistor, "1")});
        }
        tidy.Connect("Q1", {P("U2", "6"), P("J1", "2")});
        tidy.Connect("Q2", {P("U2", "7"), P("J1", "3")});
        tidy.Connect(name, {P("J1", "4")}); // a power net: its symbol and Value on the connector's right
        const DrawResult result = tidy.Layout();
        ASSERT_FALSE(result.refusal) << name << ": " << RefusalText(result);
        EXPECT_EQ(tidy.Check(result.layoutAfter), std::vector<DrawingProblem>{}) << name;
        const PartPlacement connector = Placed(result.layoutAfter, "J1");
        EXPECT_FALSE(connector.turn.isMirrored) << name;
        EXPECT_GT(connector.originNm.xNm, Placed(result.layoutAfter, "U2").originNm.xNm) << name;
        for (const DrawnItem& item : result.layoutAfter.items) {
            EXPECT_LE(BoxOf(tidy, item).maxNm.xNm, k_areaRightNm) << name << ": " << ToString(item.kind);
        }
    }
}

// A chip with its five pins on the right only: its block's left edge is its Value field, off the grid.
std::string RightPinsChip()
{
    std::vector<GeoPin> pins;
    pins.reserve(5);
    for (std::int32_t index = 0; index < 5; ++index) {
        pins.push_back({std::to_string(index + 1), "bidirectional",
                        std::format("10.16 {:.2f} 180", 5.08 - (2.54 * index))});
    }
    std::string text = GeoSymbol("Test:Right5", pins);
    text.insert(
        text.find("  (symbol \"Right5_1_1\""),
        "  (symbol \"Right5_0_1\" (rectangle (start -5.08 7.62) (end 7.62 -7.62) (stroke (width 0.254))))\n");
    return text;
}

// A row of chips whose last block would end a little past the right limit for some Values: the block's
// offset is rounded to the grid after its left edge (off the grid) is put at the row's place, so the test of
// the width is made on the box after the offset. Such a block starts a new row, and every item stays inside
// the area.
TEST(TidyPlacementTest, ARowsLastBlockThatWouldPassTheRightLimitStartsANewRow)
{
    for (std::int32_t extra = 0; extra < 120; ++extra) {
        TidyCase tidy;
        tidy.AddSymbol("Test:Right5", RightPinsChip());
        for (std::int32_t index = 1; index <= 7; ++index) {
            const std::string chip = std::format("U{}", index);
            const std::int32_t length = 1 + ((extra * (index + 2)) % 13);
            tidy.Add(chip, "Test:Right5", std::string(static_cast<std::size_t>(length), 'v'));
            for (const char* pin : {"1", "2", "3"}) {
                tidy.Connect(std::format("N{}{}", index, pin), {P(chip, pin)});
            }
        }
        // Each chip's pin 5 on a power net: its symbol's Value is the block's right edge, off the grid too.
        const std::string rail = "+" + std::string(static_cast<std::size_t>(1 + (extra % 7)), '1') + "V";
        tidy.Connect(rail, {P("U1", "5"), P("U2", "5"), P("U3", "5"), P("U4", "5"), P("U5", "5"),
                            P("U6", "5"), P("U7", "5")});
        const DrawResult result = tidy.Layout();
        ASSERT_FALSE(result.refusal) << extra << ": " << RefusalText(result);
        EXPECT_EQ(tidy.Check(result.layoutAfter), std::vector<DrawingProblem>{}) << extra;
        for (const DrawnItem& item : result.layoutAfter.items) {
            EXPECT_LE(BoxOf(tidy, item).maxNm.xNm, k_areaRightNm)
                << extra << ": " << ToString(item.kind) << " " << item.owner;
        }
    }
}

// ---- A12: the loose row ----

TEST(TidyPlacementTest, TheLooseRowKeepsTheRowGapFromEveryBlock)
{
    // A chip made taller step by step brings its block's bottom nearer the loose row at the page's bottom,
    // under it. At every height the loose row keeps k_rowGapSteps from the block (measured by the items'
    // boxes: bodies, fields, labels, power symbols) on A3, or A3 is full and the sheet is laid out on A2
    // (Q103 a, A17), where it keeps the gap too. Both must happen in the range, so the test sees the rule at
    // work on both sides of the line.
    std::int32_t onA3 = 0;
    std::int32_t onA2 = 0;
    for (std::int32_t steps = 140; steps <= 170; ++steps) {
        TidyCase tidy;
        const double half = 1.27 * steps / 2.0;
        std::string tall = GeoSymbol("Test:Tall", {{"1", "bidirectional", "-10.16 1.27 0"},
                                                   {"2", "bidirectional", "-10.16 -1.27 0"},
                                                   {"3", "bidirectional", "-10.16 -3.81 0"},
                                                   {"4", "bidirectional", "10.16 1.27 180"},
                                                   {"5", "bidirectional", "10.16 -1.27 180"}});
        tall.insert(
            tall.find("  (symbol \"Tall_1_1\""),
            std::format("  (symbol \"Tall_0_1\" (rectangle (start -7.62 {:.3f}) (end 7.62 {:.3f}) (stroke "
                        "(width 0.254))))\n",
                        half, -half));
        tidy.AddSymbol("Test:Tall", tall);
        tidy.Add("U1", "Test:Tall");
        tidy.Add("U2", "MCU:Chip8");
        tidy.Add("R1", "Device:R");
        tidy.Add("R2", "Device:R");
        // U1 has the most signal nets, so its block is first, at the top left, over the loose row (R1).
        tidy.Connect("A", {P("U1", "1"), P("U2", "2")});
        tidy.Connect("B", {P("U1", "4"), P("U2", "3")});
        tidy.Connect("C", {P("U1", "2"), P("R2", "1")});
        tidy.Connect("L1", {P("R1", "1")});
        tidy.Connect("L2", {P("R1", "2")});
        const DrawResult result = tidy.Layout();
        ASSERT_FALSE(result.refusal) << steps << ": " << RefusalText(result);
        const PageSize page = PageOfSheet(result.layoutAfter, "s");
        EXPECT_TRUE(page == PageSize::k_A3 || page == PageSize::k_A2) << steps << ": " << ToString(page);
        ++(page == PageSize::k_A3 ? onA3 : onA2);
        EXPECT_EQ(tidy.Check(result.layoutAfter), std::vector<DrawingProblem>{}) << steps;
        std::int64_t blockBottomNm = 0;
        std::int64_t looseTopNm = AreaOf(page).MaxNm().yNm;
        for (const DrawnItem& item : result.layoutAfter.items) {
            if (item.sheet != "s") {
                continue; // the root page's sheet symbols
            }
            const tidy_detail::Box box = BoxOf(tidy, item);
            const bool isLoose = item.owner == "R1" || item.text == "L1" || item.text == "L2";
            if (isLoose) {
                looseTopNm = std::min(looseTopNm, box.minNm.yNm);
            } else {
                blockBottomNm = std::max(blockBottomNm, box.maxNm.yNm);
            }
        }
        EXPECT_GE(looseTopNm - blockBottomNm, k_rowGapSteps * k_gridNm) << steps;
    }
    EXPECT_GT(onA3, 0);
    EXPECT_GT(onA2, 0);
}

// ---- A9: rail rows ----

// A chip with its pins on four sides (QuadChip): `rail` on pin 7 (top), GND on pin 8, GNDA on pin 3, and two
// capacitors on the rail, C1 to GND and C2 to GNDA.
DrawResult TwoGroundsOnOneRail(TidyCase& tidy, const std::string& rail)
{
    tidy.Add("U1", "Test:Quad");
    tidy.Add("C1", "Device:C");
    tidy.Add("C2", "Device:C");
    tidy.Connect(rail, {P("U1", "7"), P("C1", "1"), P("C2", "1")});
    tidy.Connect("GND", {P("U1", "8"), P("C1", "2")});
    tidy.Connect("GNDA", {P("U1", "3"), P("C2", "2")});
    tidy.Connect("SIG", {P("U1", "1")});
    return tidy.Layout();
}

TEST(TidyPlacementTest, TwoCapacitorsOnOneRailToTwoGroundsStandInTwoRows)
{
    for (const std::string rail : {"+3V3", "-5V"}) {
        TidyCase tidy;
        const DrawResult result = TwoGroundsOnOneRail(tidy, rail);
        ASSERT_FALSE(result.refusal) << rail << ": " << RefusalText(result);
        EXPECT_EQ(tidy.Check(result.layoutAfter), std::vector<DrawingProblem>{}) << rail;
        // Each capacitor's ground pin meets a wire of its own ground: one row each, each with its own
        // symbols.
        EXPECT_EQ(Of(result.layoutAfter, DrawnKind::k_PowerSymbol, "GNDA").size(), 2U) << rail;
        EXPECT_EQ(Of(result.layoutAfter, DrawnKind::k_PowerSymbol, rail).size(), 3U) << rail;
    }
}

TEST(TidyPlacementTest, TwoRowsOfOneRailTakeTheTopThenTheBottom)
{
    // A9: Chip8 has pins on its left and right only, none on a signal net here, so its sides rank top,
    // bottom, left, right. Eight capacitors on one rail make more than one row in range: the first row (C1
    // on, in natural order) stands above the chip's body, the row of the parts left over below it.
    TidyCase tidy;
    tidy.Add("U1", "MCU:Chip8");
    std::vector<PinRef> rail{P("U1", "1")};
    std::vector<PinRef> ground{P("U1", "8")};
    for (std::int32_t index = 1; index <= 8; ++index) {
        const std::string refdes = "C" + std::to_string(index);
        tidy.Add(refdes, "Device:C");
        rail.push_back(P(refdes, "1"));
        ground.push_back(P(refdes, "2"));
    }
    tidy.Connect("+3V3", rail);
    tidy.Connect("GND", ground);
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << RefusalText(result);
    EXPECT_EQ(tidy.Check(result.layoutAfter), std::vector<DrawingProblem>{});
    std::vector<tidy_detail::Box> bodies; // C1 to C8: the layout's items are in order of their owner
    tidy_detail::Box chip{};
    for (const DrawnItem& item : Of(result.layoutAfter, DrawnKind::k_Symbol)) {
        (item.owner == "U1" ? chip : bodies.emplace_back()) = BoxOf(tidy, item);
    }
    ASSERT_EQ(bodies.size(), 8U);
    // Each capacitor's side of the chip: over it, under it, or beside it.
    const auto sideOf = [&chip](const tidy_detail::Box& body) -> std::string {
        if (body.maxNm.yNm < chip.minNm.yNm) {
            return "top";
        }
        return body.minNm.yNm > chip.maxNm.yNm ? "bottom" : "beside";
    };
    std::vector<std::string> sides;
    sides.reserve(bodies.size());
    for (const tidy_detail::Box& body : bodies) {
        sides.push_back(sideOf(body));
    }
    const auto firstBottom = std::ranges::find(sides, "bottom");
    EXPECT_EQ(sides.front(), "top");
    ASSERT_NE(firstBottom, sides.end()) << "every capacitor fitted one row";
    EXPECT_TRUE(
        std::all_of(sides.begin(), firstBottom, [](const std::string& side) { return side == "top"; }));
    EXPECT_TRUE(
        std::all_of(firstBottom, sides.end(), [](const std::string& side) { return side == "bottom"; }));
}

TEST(TidyPlacementTest, ARowsNetsArePowerNetsByTheDrawingsOneRule)
{
    // "/x/+3V3" is a rail by its base name for the roles (T4), but not a power net for the drawing: no pin on
    // it is a power pin and the name is not on the list. So its pin carries a label, and no power symbol of
    // it is drawn: the capacitor goes the general way, not into a row.
    TidyCase tidy;
    tidy.Add("U1", "Test:Quad");
    tidy.Add("C1", "Device:C");
    tidy.Connect("/x/+3V3", {P("U1", "7"), P("C1", "1")});
    tidy.Connect("GND", {P("U1", "8"), P("C1", "2")});
    tidy.Connect("SIG", {P("U1", "1"), P("U1", "2")});
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << RefusalText(result);
    EXPECT_EQ(tidy.Check(result.layoutAfter), std::vector<DrawingProblem>{});
    EXPECT_TRUE(Of(result.layoutAfter, DrawnKind::k_PowerSymbol, "/x/+3V3").empty());
    EXPECT_FALSE(Of(result.layoutAfter, DrawnKind::k_LocalLabel, "/x/+3V3").empty());
}

// ---- A8: stacked pins ----

TEST(TidyPlacementTest, AStackedPinStandsForItsLeader)
{
    // X1's pins 9 and 10 end at one point (B525) and are on SIG with U1.2. The part lies in line on U1.2's
    // lane, joined at the leader of that point ("10": PinsOfUnit orders numbers by their bytes, and so do the
    // roles, so both name the same pin).
    TidyCase tidy;
    tidy.AddSymbol("Odd:Stack910", GeoSymbol("Odd:Stack910", {{"9", "passive", "-5.08 0 0"},
                                                              {"10", "passive", "-5.08 0 0"},
                                                              {"1", "passive", "5.08 0 180"}}));
    tidy.Add("U1", "MCU:Chip8");
    tidy.Add("X1", "Odd:Stack910");
    tidy.Connect("SIG", {P("U1", "2"), P("X1", "9"), P("X1", "10")});
    tidy.Connect("OUT", {P("X1", "1")});
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << RefusalText(result);
    EXPECT_EQ(tidy.Check(result.layoutAfter), std::vector<DrawingProblem>{});
    EXPECT_EQ(result.sheetNotes.at(1).partsOffLane, 0);
    EXPECT_EQ(EndOf(tidy, result.layoutAfter, P("X1", "9")).yNm,
              EndOf(tidy, result.layoutAfter, P("U1", "2"))
                  .yNm); // Any pin of the point stands for its leader: the stacked one too.
    tidy_detail::PartDrawing drawing;
    drawing.pins.push_back(
        {PinRef{"X1", "10"}, 1, {}, Direction::k_Left, "SIG", tidy_detail::PinKind::k_Room});
    drawing.pins.push_back(
        {PinRef{"X1", "9"}, 1, {}, Direction::k_Left, "SIG", tidy_detail::PinKind::k_Stacked});
    const tidy_detail::PinPlace* leader = tidy_detail::LeaderOf(drawing, "9");
    ASSERT_NE(leader, nullptr);
    EXPECT_EQ(leader->pin.pin, "10");
    EXPECT_EQ(tidy_detail::LeaderOf(drawing, "8"), nullptr);
}

// ---- A6: a field with no free place ----

TEST(TidyPlacementTest, AFieldThatFindsNoFreePlaceIsRefused)
{
    // A pin at the top left, 1.27 mm in from the body's edge, with a long local label standing up: the
    // Reference field's place over the top left corner and every place above it lie on that label.
    TidyCase tidy;
    std::string text = GeoSymbol("Test:Corner", {{"1", "bidirectional", "-3.81 10.16 270"},
                                                 {"2", "bidirectional", "10.16 0 180"},
                                                 {"3", "bidirectional", "10.16 -2.54 180"},
                                                 {"4", "bidirectional", "10.16 -5.08 180"},
                                                 {"5", "bidirectional", "10.16 2.54 180"}});
    text.insert(text.find("  (symbol \"Corner_1_1\""), "  (symbol \"Corner_0_1\" (rectangle (start -4.445 "
                                                       "7.62) (end 7.62 -7.62) (stroke (width 0.254))))\n");
    tidy.AddSymbol("Test:Corner", text);
    tidy.Add("U1", "Test:Corner");
    tidy.Add("U2", "Test:Corner");
    tidy.Connect("A_VERY_LONG_NET_NAME_OF_FORTY_CHARACTERS", {P("U1", "1"), P("U2", "1")});
    const DrawResult result = tidy.Layout();
    ASSERT_TRUE(result.refusal);
    EXPECT_EQ(result.refusal.value_or(SchErrorInfo{}).code, draw_error_code::k_drawingOverlap)
        << RefusalText(result);
    EXPECT_NE(result.refusal.value_or(SchErrorInfo{})
                  .message.find("U1 (Test:Corner) cannot be drawn: its Reference field finds no free place"),
              std::string::npos)
        << RefusalText(result);
}

} // namespace
