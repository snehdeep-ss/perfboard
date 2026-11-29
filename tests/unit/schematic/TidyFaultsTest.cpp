// schematic CheckLayout, the placement's canvas and DiffLayouts (M8b2-T6a-1, T2.9's "Tests"): the faults a
// test must catch, each planted in a good drawing or seen through the rule it would break.

#include "TidyTestSupport.hpp"
#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/TidyCanvas.hpp"

#include <algorithm>
#include <cstdint>
#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::EndOf;
using test_support::Of;
using test_support::P;
using test_support::Placed;
using test_support::TidyCase;

std::string RefusalText(const DrawResult& result)
{
    return test_support::TidyRefusalText(result);
}

// ---- Faults a test must catch ----

std::string Named(const std::vector<DrawingProblem>& problems)
{
    std::string text;
    for (const DrawingProblem& problem : problems) {
        text += problem.kind + ": " + problem.text + "\n";
    }
    return text;
}

DrawResult GoodLayout(TidyCase& tidy)
{
    tidy.Add("U1", "MCU:Chip8");
    tidy.Add("R1", "Device:R");
    tidy.Add("R2", "Device:R");
    tidy.Connect("SIG", {P("U1", "2"), P("R1", "1"), P("R2", "1")});
    tidy.Connect("+3V3", {P("R1", "2"), P("U1", "1")});
    tidy.Connect("OUT", {P("R2", "2")});
    tidy.Connect("GND", {P("U1", "8")});
    tidy.Connect("NEXT", {P("U1", "3")});
    return tidy.Layout();
}

TEST(TidyFaultsTest, AFieldMovedOntoAnotherPinsLabelIsABoxOverlap)
{
    TidyCase tidy;
    const DrawResult good = GoodLayout(tidy);
    ASSERT_FALSE(good.refusal) << RefusalText(good);
    // U1's Reference field moved onto U1.3's room, the lane of NEXT: the check finds it over U1.3's label.
    // (It has no check of a field or a body on another pin's room points as such: B587.)
    SchematicLayout onRoom = good.layoutAfter;
    const PointNm lane = Step(EndOf(tidy, onRoom, P("U1", "3")), Direction::k_Left, 4 * k_gridNm);
    for (DrawnItem& item : onRoom.items) {
        if (item.kind == DrawnKind::k_Field && item.owner == "U1" && item.pin == "Reference") {
            const PointNm size{item.bNm.xNm - item.aNm.xNm, item.bNm.yNm - item.aNm.yNm};
            item.aNm = PointNm{lane.xNm - (size.xNm / 2), lane.yNm - (size.yNm / 2)};
            item.bNm = PointNm{item.aNm.xNm + size.xNm, item.aNm.yNm + size.yNm};
        }
    }
    EXPECT_EQ(Named(tidy.Check(onRoom)),
              "box_overlap: page \"s\": local_label U1.3 at (44450000, 41910000) and field "
              "U1.Reference at (40105500, 40888350) overlap\n");
    // The canvas the placement uses: a body over another part's room point, or over its field, is not free.
    tidy_detail::Canvas canvas;
    tidy_detail::Footprint placed;
    placed.points.push_back({PointNm{0, 0}, "A", tidy_detail::PointKind::k_Room, "U1"});
    placed.boxes.push_back(
        {{{5 * k_gridNm, 0}, {8 * k_gridNm, 2 * k_gridNm}}, tidy_detail::BoxKind::k_Text, {}, "U1"});
    canvas.Add(placed, {});
    tidy_detail::Footprint part;
    part.boxes.push_back(
        {{{-k_gridNm, -k_gridNm}, {k_gridNm, k_gridNm}}, tidy_detail::BoxKind::k_Body, {}, "R1"});
    EXPECT_FALSE(canvas.IsFree(part, {}));
    EXPECT_FALSE(canvas.IsFree(part, {6 * k_gridNm, k_gridNm}));
    EXPECT_TRUE(canvas.IsFree(part, {3 * k_gridNm, 0}));
}

TEST(TidyFaultsTest, ATapsStubEndOnAnotherNetsLaneIsNotFree)
{
    tidy_detail::Canvas canvas;
    tidy_detail::Footprint lane;
    for (std::int64_t step = 0; step < 10; ++step) {
        lane.points.push_back({PointNm{step * k_gridNm, 0}, "A", tidy_detail::PointKind::k_Room, "U1"});
    }
    canvas.Add(lane, {});
    tidy_detail::Footprint stub;
    stub.points.push_back({PointNm{0, k_gridNm}, "B", tidy_detail::PointKind::k_Wire, "R1"});
    stub.points.push_back({PointNm{0, 0}, "B", tidy_detail::PointKind::k_Wire, "R1"});
    EXPECT_FALSE(canvas.IsFree(stub, {3 * k_gridNm, 0}));
    EXPECT_TRUE(canvas.IsFree(stub, {3 * k_gridNm, -2 * k_gridNm}));
    // A lane point belongs to its own pin: even its own net's wire may not end on it.
    stub.points[1].net = "A";
    stub.points[0].net = "A";
    EXPECT_FALSE(canvas.IsFree(stub, {3 * k_gridNm, 0}));
}

TEST(TidyFaultsTest, ALabelBoxIsAWallButToLanePointsAndAFieldToEveryPoint)
{
    // A5: another net's wire may not pass under a label's box; another pin's lane point may. A field is a
    // wall to every point, its own part's too.
    tidy_detail::Canvas canvas;
    tidy_detail::Footprint label;
    label.boxes.push_back({{{0, -k_gridNm}, {6 * k_gridNm, 0}}, tidy_detail::BoxKind::k_Label, "A", "U1"});
    label.boxes.push_back(
        {{{0, 4 * k_gridNm}, {6 * k_gridNm, 5 * k_gridNm}}, tidy_detail::BoxKind::k_Text, {}, "U1"});
    canvas.Add(label, {});
    const auto one = [](const PointNm at, const tidy_detail::PointKind kind, const std::string& net,
                        const std::string& part) {
        tidy_detail::Footprint footprint;
        footprint.points.push_back({at, net, kind, part});
        return footprint;
    };
    EXPECT_FALSE(canvas.IsFree(one({2 * k_gridNm, 0}, tidy_detail::PointKind::k_Wire, "B", "R1"), {}));
    EXPECT_TRUE(canvas.IsFree(one({2 * k_gridNm, 0}, tidy_detail::PointKind::k_Room, "B", "U1"), {}));
    EXPECT_TRUE(canvas.IsFree(one({2 * k_gridNm, 0}, tidy_detail::PointKind::k_Wire, "A", "U1"), {}));
    EXPECT_FALSE(
        canvas.IsFree(one({2 * k_gridNm, 4 * k_gridNm}, tidy_detail::PointKind::k_Room, "A", "U1"), {}));
}

TEST(TidyFaultsTest, ALabelOnATeeOrABendIsFound)
{
    TidyCase tidy;
    const DrawResult good = GoodLayout(tidy);
    ASSERT_FALSE(good.refusal) << RefusalText(good);
    EXPECT_EQ(tidy.Check(good.layoutAfter), std::vector<DrawingProblem>{});
    SchematicLayout moved = good.layoutAfter;
    const std::vector<DrawnItem> junctions = Of(moved, DrawnKind::k_Junction, "SIG");
    ASSERT_EQ(junctions.size(), 1U);
    for (DrawnItem& item : moved.items) {
        if (item.kind == DrawnKind::k_LocalLabel && item.text == "SIG") {
            item.aNm = junctions[0].aNm;
        }
    }
    EXPECT_EQ(
        Named(tidy.Check(moved)),
        "box_overlap: page \"s\": symbol R1 unit 1 and local_label U1.2 at (33020000, 39370000) overlap\n"
        "box_overlap: page \"s\": symbol R2 unit 1 and local_label U1.2 at (33020000, 39370000) overlap\n"
        "label_not_on_one_end: page \"s\": the label of SIG at (33020000, 39370000) nm is where 3 of its "
        "wires "
        "end and 0 pass\n"
        "tee_in_room: page \"s\": 3 exits meet at (33020000, 39370000) nm in the room of R1.1\n"
        "tee_in_room: page \"s\": 3 exits meet at (33020000, 39370000) nm in the room of R2.1\n"
        "tee_in_room: page \"s\": 3 exits meet at (33020000, 39370000) nm in the room of U1.2\n");
    // A label on a bend of two wires: OUT's stub goes on one step past its label, at right angles.
    SchematicLayout bent = good.layoutAfter;
    const DrawnItem outLabel = Of(bent, DrawnKind::k_LocalLabel, "OUT").front();
    DrawnItem turn = Of(bent, DrawnKind::k_Wire, "OUT").front();
    turn.aNm = outLabel.aNm;
    turn.bNm = Step(outLabel.aNm, Direction::k_Up, k_gridNm);
    bent.items.push_back(turn);
    std::ranges::sort(bent.items);
    EXPECT_EQ(
        Named(tidy.Check(bent)),
        "dangling_end: page \"s\": a wire of OUT ends at (20320000, 38100000) nm and joins nothing there\n"
        "label_not_on_one_end: page \"s\": the label of OUT at (20320000, 39370000) nm is where 2 of its "
        "wires "
        "end and 0 pass\n");
}

TEST(TidyFaultsTest, AnAnchorIsNeverMovedNorTurnedAndTheSameDesignGivesTheSameBytes)
{
    TidyCase first;
    TidyCase second;
    const DrawResult one = GoodLayout(first);
    const DrawResult two = GoodLayout(second);
    ASSERT_FALSE(one.refusal) << RefusalText(one);
    EXPECT_EQ(ToLayoutText(one.layoutAfter), ToLayoutText(two.layoutAfter));
    EXPECT_EQ(Placed(one.layoutAfter, "U1").turn, SymbolTurn{});
    // Laid out again on its own result: every part where it was; only the power symbols' and flags'
    // references change, counting up (T2.11, T8 rule 2). A part turned one place off is found by the checks
    // (its pins no longer meet their wires).
    const DrawResult again =
        LayoutSheets(one.layoutAfter, first.GetDesignConst(), first.GetTextsConst(), {"", "s", "t"});
    ASSERT_FALSE(again.refusal) << RefusalText(again);
    EXPECT_EQ(again.layoutAfter.parts, one.layoutAfter.parts);
    for (const DrawEdit& edit : again.edits) {
        EXPECT_TRUE(edit.item.kind == DrawnKind::k_PowerSymbol || edit.item.kind == DrawnKind::k_PwrFlag)
            << ToString(edit.item.kind);
    }
    SchematicLayout turned = one.layoutAfter;
    for (DrawnItem& item : turned.items) {
        if (item.kind == DrawnKind::k_Symbol && item.owner == "U1") {
            item.turn.quarterTurns = 1;
        }
    }
    EXPECT_EQ(
        Named(first.Check(turned)),
        "dangling_end: page \"s\": a wire of +3V3 ends at (46990000, 36830000) nm and joins nothing there\n"
        "dangling_end: page \"s\": a wire of GND ends at (67310000, 36830000) nm and joins nothing there\n"
        "dangling_end: page \"s\": a wire of NEXT ends at (46990000, 41910000) nm and joins nothing there\n"
        "pin_not_reached: page \"s\": pin U1.1 of net +3V3 at (53340000, 50800000) meets no item of its net\n"
        "pin_not_reached: page \"s\": pin U1.2 of net SIG at (55880000, 50800000) meets no item of its net\n"
        "pin_not_reached: page \"s\": pin U1.3 of net NEXT at (58420000, 50800000) meets no item of its net\n"
        "pin_not_reached: page \"s\": pin U1.8 of net GND at (53340000, 30480000) meets no item of its "
        "net\n");
    // An anchor moved one step: its pins no longer meet their wires and labels.
    SchematicLayout moved = one.layoutAfter;
    for (DrawnItem& item : moved.items) {
        if (item.kind == DrawnKind::k_Symbol && item.owner == "U1") {
            item.aNm.yNm += k_gridNm;
        }
    }
    EXPECT_EQ(
        Named(first.Check(moved)),
        "box_overlap: page \"s\": symbol U1 unit 1 and local_label U1.2 at (46990000, 39370000) overlap\n"
        "dangling_end: page \"s\": a wire of +3V3 ends at (46990000, 36830000) nm and joins nothing there\n"
        "dangling_end: page \"s\": a wire of GND ends at (67310000, 36830000) nm and joins nothing there\n"
        "dangling_end: page \"s\": a wire of NEXT ends at (46990000, 41910000) nm and joins nothing there\n"
        "pin_not_reached: page \"s\": pin U1.1 of net +3V3 at (46990000, 38100000) meets no item of its net\n"
        "pin_not_reached: page \"s\": pin U1.2 of net SIG at (46990000, 40640000) meets no item of its net\n"
        "pin_not_reached: page \"s\": pin U1.3 of net NEXT at (46990000, 43180000) meets no item of its net\n"
        "pin_not_reached: page \"s\": pin U1.8 of net GND at (67310000, 38100000) meets no item of its "
        "net\n");
}

TEST(TidyFaultsTest, APinWhoseStubIsGoneIsNotReached)
{
    // A6: R2.2's stub (the wire from its pin's end to OUT's label) taken out: the pin meets no item of OUT.
    TidyCase tidy;
    const DrawResult good = GoodLayout(tidy);
    ASSERT_FALSE(good.refusal) << RefusalText(good);
    SchematicLayout cut = good.layoutAfter;
    std::erase_if(cut.items,
                  [](const DrawnItem& item) { return item.kind == DrawnKind::k_Wire && item.text == "OUT"; });
    EXPECT_EQ(Named(tidy.Check(cut)), "label_not_on_one_end: page \"s\": the label of OUT at (20320000, "
                                      "39370000) nm is where 0 of its wires end "
                                      "and 0 pass\n"
                                      "pin_not_reached: page \"s\": pin R2.2 of net OUT at (22860000, "
                                      "39370000) meets no item of its net\n");
}

TEST(TidyFaultsTest, AStackedPinGroupThatNothingMeetsIsNotReached)
{
    // X1's pins 9 and 10 end at one point and are on SIG with U1.2; X1 lies in line on U1.2's lane. With the
    // lane's wire taken out, nothing of SIG meets that point but the two stacked pins themselves: pins of one
    // symbol never reach each other, so the group is not reached (B592 item 1).
    TidyCase tidy;
    tidy.AddSymbol("Odd:Stack910", test_support::GeoSymbol("Odd:Stack910", {{"9", "passive", "-5.08 0 0"},
                                                                            {"10", "passive", "-5.08 0 0"},
                                                                            {"1", "passive", "5.08 0 180"}}));
    tidy.Add("U1", "MCU:Chip8");
    tidy.Add("X1", "Odd:Stack910");
    tidy.Connect("SIG", {P("U1", "2"), P("X1", "9"), P("X1", "10")});
    tidy.Connect("OUT", {P("X1", "1")});
    const DrawResult good = tidy.Layout();
    ASSERT_FALSE(good.refusal) << RefusalText(good);
    ASSERT_EQ(tidy.Check(good.layoutAfter), std::vector<DrawingProblem>{});
    SchematicLayout cut = good.layoutAfter;
    std::erase_if(cut.items,
                  [](const DrawnItem& item) { return item.kind == DrawnKind::k_Wire && item.text == "SIG"; });
    EXPECT_EQ(Named(tidy.Check(cut)), "label_not_on_one_end: page \"s\": the label of SIG at (45720000, "
                                      "24130000) nm is where 0 of its wires end and 0 pass\n"
                                      "pin_not_reached: page \"s\": pin X1.10 of net SIG at (33020000, "
                                      "24130000) meets no item of its net\n");
}

TEST(TidyFaultsTest, AnUnnamedNetOfOnlyAStackedGroupNeedsNothingDrawn)
{
    // X1's stacked pins 9 and 10 are the only pins of an unnamed net: one piece with an engine name, so no
    // label is drawn (Q99), and nothing else of the net is on the page. The layout is legal, not our bug.
    TidyCase tidy;
    tidy.AddSymbol("Odd:Stack910", test_support::GeoSymbol("Odd:Stack910", {{"9", "passive", "-5.08 0 0"},
                                                                            {"10", "passive", "-5.08 0 0"},
                                                                            {"1", "passive", "5.08 0 180"}}));
    tidy.Add("U1", "MCU:Chip8");
    tidy.Add("X1", "Odd:Stack910");
    tidy.Connect("N$1", {P("X1", "9"), P("X1", "10")}); // an engine name: a net with no name (Q99)
    tidy.Connect("OUT", {P("X1", "1"), P("U1", "2")});
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << RefusalText(result);
    EXPECT_EQ(tidy.Check(result.layoutAfter), std::vector<DrawingProblem>{});
}

TEST(TidyFaultsTest, TwoUnitsOfOnePartOnOnePointReachEachOther)
{
    // A part of two units with a shared pin 5 (unit 0, so drawn in both units). Both units drawn by hand at
    // one origin: the two drawings of pin 5 meet on one point, and so do pins 1 and 3. Each unit is a symbol
    // item of its own, so they reach each other even with the same pin number, and nothing is found (the two
    // bodies are of one part, so they do not count as an overlap) (B592 item 1).
    TidyCase tidy;
    tidy.AddSymbol("Tube:Twin",
                   test_support::GeoSymbol("Tube:Twin", {{"1", "input", "-5.08 0 0", "2.54", 1},
                                                         {"3", "input", "-5.08 0 0", "2.54", 2},
                                                         {"5", "power_in", "0 5.08 270", "2.54", 0}}));
    tidy.Add("V1", "Tube:Twin");
    tidy.Connect("G", {P("V1", "1"), P("V1", "3")});
    tidy.Connect("H", {P("V1", "5")});
    SchematicLayout layout;
    for (const std::int32_t unit : {1, 2}) {
        DrawnItem symbol;
        symbol.kind = DrawnKind::k_Symbol;
        symbol.sheet = "s";
        symbol.owner = "V1";
        symbol.unit = unit;
        symbol.aNm = PointNm{40 * k_gridNm, 40 * k_gridNm};
        layout.items.push_back(symbol);
    }
    EXPECT_EQ(Named(tidy.Check(layout)), "");
}

TEST(TidyFaultsTest, DiffLayoutsIsAFunctionOfTheTwoLayouts)
{
    TidyCase tidy;
    const DrawResult drawn = GoodLayout(tidy);
    ASSERT_FALSE(drawn.refusal) << RefusalText(drawn);
    const SchematicLayout& drawnLayout = drawn.layoutAfter;
    // From nothing: every item added, a part's symbol with its text, a power symbol with the engine's.
    const std::vector<DrawEdit> fromNothing =
        DiffLayouts({}, drawnLayout, tidy.GetDesignConst(), tidy.GetTextsConst());
    ASSERT_EQ(fromNothing.size(), drawnLayout.items.size());
    EXPECT_EQ(fromNothing, drawn.edits);
    for (const DrawEdit& edit : fromNothing) {
        EXPECT_EQ(edit.action, DrawEdit::Action::k_Add);
        if (edit.item.kind == DrawnKind::k_Symbol) {
            EXPECT_FALSE(edit.symbolText.empty());
        }
        if (edit.item.kind == DrawnKind::k_PowerSymbol) {
            EXPECT_EQ(edit.symbolText, MakePowerSymbolText(edit.item.text));
        }
    }
    // A label's text alone: one "set text" edit. A wire moved: a remove and an add.
    SchematicLayout renamed = drawnLayout;
    SchematicLayout moved = drawnLayout;
    for (DrawnItem& item : renamed.items) {
        if (item.kind == DrawnKind::k_LocalLabel && item.text == "OUT") {
            item.text = "OUT2";
        }
    }
    for (DrawnItem& item : moved.items) {
        if (item.kind == DrawnKind::k_Wire && item.text == "OUT") {
            item.bNm.xNm -= k_gridNm;
        }
    }
    const std::vector<DrawEdit> textOnly =
        DiffLayouts(drawnLayout, renamed, tidy.GetDesignConst(), tidy.GetTextsConst());
    ASSERT_EQ(textOnly.size(), 1U);
    EXPECT_EQ(textOnly[0].action, DrawEdit::Action::k_SetText);
    EXPECT_EQ(textOnly[0].oldText, "OUT");
    const std::vector<DrawEdit> wireMoved =
        DiffLayouts(drawnLayout, moved, tidy.GetDesignConst(), tidy.GetTextsConst());
    ASSERT_EQ(wireMoved.size(), 2U);
    EXPECT_EQ(wireMoved[0].action, DrawEdit::Action::k_Remove);
    EXPECT_EQ(wireMoved[1].action, DrawEdit::Action::k_Add);
    EXPECT_TRUE(DiffLayouts(drawnLayout, drawnLayout, tidy.GetDesignConst(), tidy.GetTextsConst()).empty());
}

TEST(TidyFaultsTest, AnUnknownSheetIsRefused)
{
    TidyCase tidy;
    tidy.Add("U1", "MCU:Chip8");
    const DrawResult result = LayoutSheets({}, tidy.GetDesignConst(), tidy.GetTextsConst(), {"nope"});
    ASSERT_TRUE(result.refusal);
    EXPECT_EQ(result.refusal.value_or(SchErrorInfo{}).code, draw_error_code::k_unknownSheet);
}

} // namespace
