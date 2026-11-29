// schematic LayoutSheets (M8b2-T6a-1; the lead's rules: T2.9 of
// docs/plan/milestones/M8b2-readable-drawing.md): turning and the body box, and the known answers of T2.9's
// "Tests" on made-up designs (TidyTestSupport.hpp). The faults a test must catch: TidyFaultsTest.cpp.

#include "TidyTestSupport.hpp"
#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/TidyBlocks.hpp"
#include "perfboard/schematic/TidyShapes.hpp"

#include <algorithm>
#include <cstdint>
#include <gtest/gtest.h>
#include <string>
#include <variant>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::Capacitor;
using test_support::EndOf;
using test_support::GeoSymbol;
using test_support::Of;
using test_support::P;
using test_support::Placed;
using test_support::TidyCase;

std::string RefusalText(const DrawResult& result)
{
    return test_support::TidyRefusalText(result);
}

// ---- Turning (A2) and the body box (A3) ----

TEST(TidyLayoutTest, EveryTurnMovesAPointAndAWayAlike)
{
    // (3, 1) in the page's axes; a quarter turn counter-clockwise takes (x, y) to (y, -x).
    const PointNm point{3, 1};
    EXPECT_EQ(TurnPoint(point, {0, false}), (PointNm{3, 1}));
    EXPECT_EQ(TurnPoint(point, {1, false}), (PointNm{1, -3}));
    EXPECT_EQ(TurnPoint(point, {2, false}), (PointNm{-3, -1}));
    EXPECT_EQ(TurnPoint(point, {3, false}), (PointNm{-1, 3}));
    EXPECT_EQ(TurnPoint(point, {0, true}), (PointNm{-3, 1})); // mirrored first: left and right swapped
    EXPECT_EQ(TurnPoint(point, {1, true}), (PointNm{1, 3}));
    for (const std::int32_t turns : {0, 1, 2, 3}) {
        for (const bool isMirrored : {false, true}) {
            const SymbolTurn turn{turns, isMirrored};
            // A way and a point one step along it turn the same.
            for (const Direction way :
                 {Direction::k_Right, Direction::k_Up, Direction::k_Left, Direction::k_Down}) {
                EXPECT_EQ(TurnPoint(Step({}, way, k_gridNm), turn),
                          Step({}, TurnDirection(way, turn), k_gridNm));
            }
        }
    }
}

TEST(TidyLayoutTest, ABodyBoxHoldsTheShapesNotOnlyThePins)
{
    // The capacitor's pins end at y -3.81 and 3.81 on x 0: a box of the pins alone is 0 wide. Its plates
    // reach 2.032 mm and half their 0.508 mm stroke to each side: 2.286, rounded out to 2.54. The pin ends
    // grown by 0.3811 mm reach 4.1911, rounded out to 5.08.
    const Part part{"C1", "Device:C", "",
                    "",   "",         "",
                    "s",  {},         {{"1", "", PinType::k_Passive}, {"2", "", PinType::k_Passive}}};
    const auto read = tidy_detail::ReadGeometry(part, Capacitor());
    ASSERT_TRUE(std::holds_alternative<tidy_detail::SymbolGeometry>(read));
    const auto& geometry = std::get<tidy_detail::SymbolGeometry>(read);
    EXPECT_EQ(tidy_detail::BodyBoxNm(geometry, 1, {}),
              (ScoredBoxNm{{-2'540'000, -5'080'000}, {2'540'000, 5'080'000}}));
    EXPECT_EQ(tidy_detail::PinsBoxNm(geometry, 1, {}), (ScoredBoxNm{{0, -3'810'000}, {0, 3'810'000}}));
    // Lying along x after a quarter turn.
    EXPECT_EQ(tidy_detail::BodyBoxNm(geometry, 1, {1, false}),
              (ScoredBoxNm{{-5'080'000, -2'540'000}, {5'080'000, 2'540'000}}));
}

TEST(TidyLayoutTest, AnArcCountsByItsWholeCircle)
{
    // Start (-1, 0), mid (0, 1), end (1, 0) mm: a half circle round (0, 0) of radius 1 mm. Its box is the
    // whole circle's, -1 to 1 both ways (a few nm out at most), not the half's.
    const std::string text = R"((symbol "T:A" (symbol "A_1_1" (arc (start -1 0) (mid 0 1) (end 1 0)))
                                  (pin passive line (at 0 0 0) (length 0) (number "1"))))";
    const auto read = ReadSymbolText(text);
    ASSERT_TRUE(std::holds_alternative<SymbolInfo>(read)) << std::get<std::string>(read);
    const std::vector<ShapeBox>& boxes = std::get<SymbolInfo>(read).shapeBoxes;
    ASSERT_EQ(boxes.size(), 1U);
    EXPECT_LE(boxes[0].minNm.yNm, -1'000'000);
    EXPECT_GE(boxes[0].maxNm.yNm, 1'000'000); // the half the arc does not draw
    EXPECT_GE(boxes[0].minNm.yNm, -1'000'010);
    EXPECT_LE(boxes[0].maxNm.xNm, 1'000'010);
}

// ---- Known answers (T2.9 "Tests") ----

TEST(TidyLayoutTest, AChipAndASeriesResistorInLine)
{
    TidyCase tidy;
    tidy.Add("U1", "MCU:Chip8");
    tidy.Add("R1", "Device:R");
    tidy.Connect("SIG", {P("U1", "2"), P("R1", "1")});
    tidy.Connect("OUT", {P("R1", "2")});
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << RefusalText(result);
    const SchematicLayout& layout = result.layoutAfter;
    EXPECT_EQ(tidy.Check(layout), std::vector<DrawingProblem>{});
    // R1 lies along U1.2's lane: one wire of SIG from U1.2's end to R1.1's end, one label on the lane at
    // U1.2.
    const PointNm chipEnd = EndOf(tidy, layout, P("U1", "2"));
    const PointNm partEnd = EndOf(tidy, layout, P("R1", "1"));
    EXPECT_EQ(partEnd.yNm, chipEnd.yNm);
    EXPECT_LT(partEnd.xNm, chipEnd.xNm); // pin 2 is on the chip's left side
    const std::vector<DrawnItem> wires = Of(layout, DrawnKind::k_Wire, "SIG");
    ASSERT_EQ(wires.size(), 1U);
    EXPECT_EQ(std::minmax(wires[0].aNm, wires[0].bNm), std::minmax(chipEnd, partEnd));
    const std::vector<DrawnItem> labels = Of(layout, DrawnKind::k_LocalLabel, "SIG");
    ASSERT_EQ(labels.size(), 1U);
    EXPECT_EQ(labels[0].aNm, chipEnd);
    EXPECT_EQ(labels[0].direction, Direction::k_Left);
    // Its far pin keeps its own label, at its stub's end.
    ASSERT_EQ(Of(layout, DrawnKind::k_LocalLabel, "OUT").size(), 1U);
    EXPECT_EQ(Placed(layout, "R1").turn.quarterTurns % 2, 1);
    EXPECT_EQ(Placed(layout, "U1").turn, SymbolTurn{}); // an anchor is never turned
}

TEST(TidyLayoutTest, APullUpOnALineMakesATeeWithOneJunction)
{
    TidyCase tidy;
    tidy.Add("U1", "MCU:Chip8");
    tidy.Add("R1", "Device:R");
    tidy.Add("R2", "Device:R");
    tidy.Connect("SIG", {P("U1", "2"), P("R1", "1"), P("R2", "1")}); // R1 a pull-up, R2 in line after it
    tidy.Connect("+3V3", {P("R1", "2")});
    tidy.Connect("OUT", {P("R2", "2")});
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << RefusalText(result);
    const SchematicLayout& layout = result.layoutAfter;
    EXPECT_EQ(tidy.Check(layout), std::vector<DrawingProblem>{});
    ASSERT_EQ(Of(layout, DrawnKind::k_Junction, "SIG").size(), 1U);
    EXPECT_EQ(Of(layout, DrawnKind::k_LocalLabel, "SIG").size(), 1U);
    // The pull-up stands over the lane, its rail's symbol above it.
    const PointNm signalEnd = EndOf(tidy, layout, P("R1", "1"));
    const PointNm railEnd = EndOf(tidy, layout, P("R1", "2"));
    EXPECT_EQ(signalEnd.xNm, railEnd.xNm);
    EXPECT_LT(railEnd.yNm, signalEnd.yNm);
    const std::vector<DrawnItem> rails = Of(layout, DrawnKind::k_PowerSymbol, "+3V3");
    ASSERT_EQ(rails.size(), 1U);
    EXPECT_EQ(rails[0].direction, Direction::k_Up);
    EXPECT_LT(rails[0].aNm.yNm, railEnd.yNm);
}

TEST(TidyLayoutTest, ALonePullUpLiesInLine)
{
    // SIG has only U1.2 and R1.1: no tee, R1 lies along U1.2's lane with its rail's symbol on the far end.
    TidyCase tidy;
    tidy.Add("U1", "MCU:Chip8");
    tidy.Add("R1", "Device:R");
    tidy.Connect("SIG", {P("U1", "2"), P("R1", "1")});
    tidy.Connect("+3V3", {P("R1", "2")});
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << RefusalText(result);
    const SchematicLayout& layout = result.layoutAfter;
    EXPECT_EQ(tidy.Check(layout), std::vector<DrawingProblem>{});
    EXPECT_EQ(Of(layout, DrawnKind::k_Junction, "SIG").size(), 0U);
    const PointNm chipEnd = EndOf(tidy, layout, P("U1", "2"));
    const PointNm signalEnd = EndOf(tidy, layout, P("R1", "1"));
    const PointNm railEnd = EndOf(tidy, layout, P("R1", "2"));
    EXPECT_EQ(signalEnd.yNm, chipEnd.yNm);
    EXPECT_EQ(railEnd.yNm, chipEnd.yNm);
    EXPECT_LT(signalEnd.xNm, chipEnd.xNm); // pin 2 is on the chip's left side
    EXPECT_LT(railEnd.xNm, signalEnd.xNm); // the rail pin is the far end
    const std::vector<DrawnItem> wires = Of(layout, DrawnKind::k_Wire, "SIG");
    ASSERT_EQ(wires.size(), 1U);
    EXPECT_EQ(std::minmax(wires[0].aNm, wires[0].bNm), std::minmax(chipEnd, signalEnd));
    const std::vector<DrawnItem> rails = Of(layout, DrawnKind::k_PowerSymbol, "+3V3");
    ASSERT_EQ(rails.size(), 1U);
    EXPECT_LE(rails[0].aNm.xNm, railEnd.xNm);
}

TEST(TidyLayoutTest, FourCapacitorsOnOneRailStandInOneRow)
{
    TidyCase tidy;
    tidy.Add("U1", "MCU:Chip8");
    std::vector<PinRef> rail{P("U1", "1")};
    std::vector<PinRef> ground{P("U1", "8")};
    for (const char* refdes : {"C1", "C2", "C3", "C4"}) {
        tidy.Add(refdes, "Device:C");
        rail.push_back(P(refdes, "1"));
        ground.push_back(P(refdes, "2"));
    }
    tidy.Connect("+3V3", rail);
    tidy.Connect("GND", ground);
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << RefusalText(result);
    const SchematicLayout& layout = result.layoutAfter;
    EXPECT_EQ(tidy.Check(layout), std::vector<DrawingProblem>{});
    // One row: the four stand on one line, each turned with its rail pin up; two wires, one symbol each.
    for (const char* refdes : {"C2", "C3", "C4"}) {
        EXPECT_EQ(Placed(layout, refdes).originNm.yNm, Placed(layout, "C1").originNm.yNm);
        EXPECT_LT(EndOf(tidy, layout, P(refdes, "1")).yNm, EndOf(tidy, layout, P(refdes, "2")).yNm);
    }
    std::int32_t rowSymbols = 0;
    for (const DrawnItem& item : Of(layout, DrawnKind::k_PowerSymbol)) {
        rowSymbols += item.owner == "C1" ? 1 : 0;
    }
    EXPECT_EQ(rowSymbols, 2);
    // Each row part's pins within R4's range less 2 steps of the chip's (A9: a row no wider than that).
    ScoredBoxNm chip{EndOf(tidy, layout, P("U1", "1")), EndOf(tidy, layout, P("U1", "1"))};
    for (const char* pin : {"2", "3", "4", "5", "6", "7", "8"}) {
        const PointNm end = EndOf(tidy, layout, P("U1", pin));
        chip = ScoredBoxNm{{std::min(chip.minNm.xNm, end.xNm), std::min(chip.minNm.yNm, end.yNm)},
                           {std::max(chip.maxNm.xNm, end.xNm), std::max(chip.maxNm.yNm, end.yNm)}};
    }
    for (const char* refdes : {"C1", "C2", "C3", "C4"}) {
        // R4's box of the part: round its two pins' ends (it stands along y).
        const PointNm top = EndOf(tidy, layout, P(refdes, "1"));
        const PointNm bottom = EndOf(tidy, layout, P(refdes, "2"));
        const auto gapX = std::max<std::int64_t>({0, chip.minNm.xNm - top.xNm, top.xNm - chip.maxNm.xNm});
        const auto gapY = std::max<std::int64_t>({0, top.yNm - chip.maxNm.yNm, chip.minNm.yNm - bottom.yNm});
        EXPECT_LE(gapX + gapY, k_groupRangeNm) << refdes;
    }
}

TEST(TidyLayoutTest, ARowsTwoSymbolsWithLongNamesDoNotOverlap)
{
    // A row is 10 steps high between its wires; two names across their symbols longer than that would meet
    // (found when recovery_usb first fitted a bigger page): the lower one then runs along its symbol.
    TidyCase tidy;
    tidy.Add("U1", "MCU:Chip8");
    tidy.Add("C1", "Device:C");
    tidy.Connect("+3V3_A_VERY_LONG_RAIL_NAME", {P("U1", "1"), P("C1", "1")});
    tidy.Connect("GND_OF_A_VERY_LONG_NAME", {P("U1", "8"), P("C1", "2")});
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << RefusalText(result);
    EXPECT_EQ(tidy.Check(result.layoutAfter), std::vector<DrawingProblem>{});
}

TEST(TidyLayoutTest, ARailRowIsNoWiderThanRFoursRangeAllows)
{
    // A9: eight capacitors on one rail at one small chip: a row holds only as many as keep each within R4's
    // range less 2 steps; the others start the next row on the next side. So every one is in range.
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
    const SchematicLayout& layout = result.layoutAfter;
    EXPECT_EQ(tidy.Check(layout), std::vector<DrawingProblem>{});
    ScoredBoxNm chip{EndOf(tidy, layout, P("U1", "1")), EndOf(tidy, layout, P("U1", "1"))};
    for (const char* pin : {"2", "3", "4", "5", "6", "7", "8"}) {
        const PointNm end = EndOf(tidy, layout, P("U1", pin));
        chip = ScoredBoxNm{{std::min(chip.minNm.xNm, end.xNm), std::min(chip.minNm.yNm, end.yNm)},
                           {std::max(chip.maxNm.xNm, end.xNm), std::max(chip.maxNm.yNm, end.yNm)}};
    }
    for (std::int32_t index = 1; index <= 8; ++index) {
        const std::string refdes = "C" + std::to_string(index);
        const PointNm top = EndOf(tidy, layout, P(refdes, "1"));
        const PointNm bottom = EndOf(tidy, layout, P(refdes, "2"));
        const auto gapX = std::max<std::int64_t>({0, chip.minNm.xNm - top.xNm, top.xNm - chip.maxNm.xNm});
        const auto gapY = std::max<std::int64_t>({0, top.yNm - chip.maxNm.yNm, chip.minNm.yNm - bottom.yNm});
        EXPECT_LE(gapX + gapY, k_groupRangeNm) << refdes;
    }
}

TEST(TidyLayoutTest, AChipWithPinsOnFourSidesHasItsFieldsInItsCorners)
{
    TidyCase tidy;
    tidy.Add("U1", "Test:Quad", "QUAD");
    for (const char* pin : {"1", "2", "3", "4", "5", "6", "7", "8"}) {
        tidy.Connect(std::string("NET_") + pin, {P("U1", pin)});
    }
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << RefusalText(result);
    const SchematicLayout& layout = result.layoutAfter;
    EXPECT_EQ(tidy.Check(layout), std::vector<DrawingProblem>{});
    const PointNm origin = Placed(layout, "U1").originNm;
    // The body box: the rectangle grown by its 0.127 stroke and the pin ends grown by 0.3811, rounded out:
    // x and y from -11.43 to 11.43 mm round the origin.
    const std::int64_t edgeNm = 11'430'000;
    for (const DrawnItem& field : Of(layout, DrawnKind::k_Field)) {
        EXPECT_LE(field.bNm.xNm, origin.xNm - edgeNm) << field.pin; // ends at the body's left edge
        if (field.pin == "Reference") {
            EXPECT_LT(field.bNm.yNm, origin.yNm - edgeNm); // over the top edge
        } else {
            EXPECT_GT(field.aNm.yNm, origin.yNm + edgeNm); // under the bottom edge
        }
    }
    EXPECT_EQ(Of(layout, DrawnKind::k_Field).size(), 2U);
}

TEST(TidyLayoutTest, FacingPinsOfLengthZeroLeaveAwayFromEachOther)
{
    // U602's case (A4): two supply pins of length 0 whose angles point each at the other.
    // A made-up regulator: pins 1 (VIN) and 2 (GND), 5.08 mm apart on x 0, each pointing at the other.
    const std::string facing = GeoSymbol("Test:Facing", {{"1", "power_in", "0 2.54 90", "0"},
                                                         {"2", "power_in", "0 -2.54 270", "0"},
                                                         {"3", "passive", "-5.08 0 0"},
                                                         {"4", "passive", "5.08 0 180"},
                                                         {"5", "passive", "7.62 0 180"}});
    Part part{"U2", "Test:Facing", "F", "", "", "", "s", {}, {}};
    const auto info = std::get<SymbolInfo>(ReadSymbolText(facing));
    part.pins = info.pins;
    const auto read = tidy_detail::ReadGeometry(part, facing);
    ASSERT_TRUE(std::holds_alternative<tidy_detail::SymbolGeometry>(read));
    const std::vector<tidy_detail::TurnedPin> pins =
        tidy_detail::PinsOfUnit(std::get<tidy_detail::SymbolGeometry>(read), 1, {});
    for (const tidy_detail::TurnedPin& pin : pins) {
        if (pin.end->number == "1") {
            EXPECT_EQ(pin.outward, Direction::k_Up); // its library angle points it down, at pin 2
        }
        if (pin.end->number == "2") {
            EXPECT_EQ(pin.outward, Direction::k_Down);
        }
    }
}

TEST(TidyLayoutTest, ASeriesPartOnAnInnerPinSitsPastItsNeighboursRooms)
{
    TidyCase tidy;
    tidy.Add("U1", "MCU:Chip8");
    tidy.Add("R1", "Device:R");
    tidy.Connect("A_VERY_LONG_NAME_1", {P("U1", "2")});
    tidy.Connect("SHORT", {P("U1", "3"), P("R1", "1")});
    tidy.Connect("A_VERY_LONG_NAME_2", {P("U1", "4")});
    tidy.Connect("OUT", {P("R1", "2")});
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << RefusalText(result);
    const SchematicLayout& layout = result.layoutAfter;
    EXPECT_EQ(tidy.Check(layout), std::vector<DrawingProblem>{});
    // A neighbour's room: 2 steps of stub, its label's steps (18 x 1.6933 + 0.540 = 31.02 mm: 25 steps) and
    // one more: 28 steps from its pin's end. R1 is there or past it, still in line (its own room is 11).
    const PointNm chipEnd = EndOf(tidy, layout, P("U1", "3"));
    const PointNm partEnd = EndOf(tidy, layout, P("R1", "1"));
    EXPECT_EQ(partEnd.yNm, chipEnd.yNm);
    EXPECT_GE(chipEnd.xNm - partEnd.xNm, 28 * k_gridNm);
    EXPECT_EQ(Of(layout, DrawnKind::k_Wire, "SHORT").size(), 1U);
}

TEST(TidyLayoutTest, ALocalLabelUnderAGlobalOneIsStaggered)
{
    // The lead's decision (A5): a global label with a local label on the next pin on the side the local
    // leans to (below it, text along x) overlap by 0.9055 mm; the local one is staggered past the global
    // one's box, and no other pair is.
    TidyCase tidy;
    tidy.Add("U1", "MCU:Chip8");
    tidy.Add("R9", "Device:R", "v", "t");
    tidy.Connect("GLOBAL", {P("U1", "2"), P("R9", "1")}); // pin 2, the upper; leaves the sheet
    tidy.Connect("LOCAL", {P("U1", "3")});                // pin 3, the one under it
    tidy.Connect("OTHER", {P("U1", "4")});                // pin 4, under pin 3: local beside local
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << RefusalText(result);
    const SchematicLayout& layout = result.layoutAfter;
    EXPECT_EQ(tidy.Check(layout), std::vector<DrawingProblem>{});
    const std::vector<DrawnItem> local = Of(layout, DrawnKind::k_LocalLabel, "LOCAL");
    const std::vector<DrawnItem> other = Of(layout, DrawnKind::k_LocalLabel, "OTHER");
    ASSERT_EQ(local.size(), 1U);
    ASSERT_EQ(other.size(), 1U);
    EXPECT_EQ(EndOf(tidy, layout, P("U1", "4")).xNm - other[0].aNm.xNm, k_stubSteps * k_gridNm);
    // The global label "GLOBAL" reaches 6 x 1.6933 + 3.716 - 0.0794 = 13.80 mm from its point, which may be
    // its stub's end (2.54 mm out; the room keeps both its places): 16.34 mm. The local one starts at the
    // first grid point past it, 13 steps out.
    EXPECT_EQ(EndOf(tidy, layout, P("U1", "3")).xNm - local[0].aNm.xNm, 13 * k_gridNm);
    std::int32_t staggered = 0;
    for (const SheetLayoutNote& note : result.sheetNotes) {
        staggered += note.staggeredPairs;
    }
    EXPECT_EQ(staggered, 1);
}

} // namespace
