// The readable drawing's wiring on whole layouts (M8b2-T6a-2; the lead's rules: T2.9b of
// docs/plan/milestones/M8b2-readable-drawing.md): known answers worked out from the rules and the made-up
// symbols' geometry, and the faults the plan names that need a whole layout (a part moved; the same bytes;
// B868's join on an A2 page outside A3's area). W5's label rules on hand-made nets are
// TidyWiringLabelsTest's.

#include "TidyTestSupport.hpp"
#include "perfboard/schematic/PartRoles.hpp"
#include "perfboard/schematic/Readability.hpp"
#include "perfboard/schematic/SchematicPage.hpp"
#include "perfboard/schematic/ScoredSheetFromLayout.hpp"
#include "perfboard/schematic/WireTree.hpp"

#include <algorithm>
#include <cstdint>
#include <gtest/gtest.h>
#include <iterator>
#include <string>
#include <tuple>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::EndOf;
using test_support::Of;
using test_support::P;
using test_support::TidyCase;
using test_support::TidyRefusalText;

bool IsNetItem(const DrawnKind kind)
{
    return kind == DrawnKind::k_Wire || kind == DrawnKind::k_Junction || kind == DrawnKind::k_LocalLabel ||
           kind == DrawnKind::k_GlobalLabel;
}

// Every item of the layout but the nets' own (wires, junctions, labels): what the wiring may never touch.
std::vector<DrawnItem> PlacedItems(const SchematicLayout& layout)
{
    std::vector<DrawnItem> items;
    std::ranges::copy_if(layout.items, std::back_inserter(items),
                         [](const DrawnItem& item) { return !IsNetItem(item.kind); });
    return items;
}

// A wire of the readable drawing on sheet "s", its ends in YxLess order.
DrawnItem WireItemOf(const std::string& net, const PointNm a, const PointNm b)
{
    const WireNm wire = Normalized({a, b});
    DrawnItem item;
    item.kind = DrawnKind::k_Wire;
    item.sheet = "s";
    item.text = net;
    item.aNm = wire.aNm;
    item.bNm = wire.bNm;
    return item;
}

ReadabilityCounts CountsOf(const TidyCase& tidy, const SchematicLayout& layout, const std::string& sheet)
{
    const ScoredSheet scored = MakeScoredSheet(layout, tidy.GetDesignConst(), tidy.GetTextsConst(), sheet);
    return CountReadability(scored, tidy.GetDesignConst(), SignalNetRule{}, nullptr).counts;
}

SheetWiringNote WiringOf(const DrawResult& result, const std::string& sheet)
{
    const auto note = std::ranges::find(result.sheetNotes, sheet, &SheetLayoutNote::sheet);
    return note == result.sheetNotes.end() ? SheetWiringNote{} : note->wiring;
}

// Two chips side by side, each pin 5 to 7 of U1 on a net with pin 4 to 2 of U2: MCU:Chip8's right pins face
// its left pins at the same heights (2.54 mm apart), and the two blocks are alike, so A11.3 puts their tops
// on one line and the three pairs of pin ends on three rows.
TidyCase FacingChips()
{
    TidyCase tidy;
    tidy.Add("U1", "MCU:Chip8");
    tidy.Add("U2", "MCU:Chip8");
    tidy.Connect("A", {P("U1", "7"), P("U2", "2")});
    tidy.Connect("B", {P("U1", "6"), P("U2", "3")});
    tidy.Connect("C", {P("U1", "5"), P("U2", "4")});
    return tidy;
}

TEST(TidyWiringTest, TwoChipsFacingEachOtherWithThreeNets)
{
    // A11's order puts U1 left (the lower reference) and U2 right. Each net is a lone pin of each chip: U1's
    // pin is its label pin (W5 point 1: same pins, the lower reference), its piece goes first, and U2's piece
    // searches from the end of its room straight along its lane into U1's terminal: one straight wire a net,
    // pin end to pin end, no crossing, and the one label on the lane at U1's pin.
    TidyCase tidy = FacingChips();
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << TidyRefusalText(result);
    const SchematicLayout& layout = result.layoutAfter;
    for (const auto& [net, from, to] : {std::tuple{"A", "7", "2"}, {"B", "6", "3"}, {"C", "5", "4"}}) {
        const PointNm u1 = EndOf(tidy, layout, P("U1", from));
        const PointNm u2 = EndOf(tidy, layout, P("U2", to));
        EXPECT_EQ(Of(layout, DrawnKind::k_Wire, net), (std::vector<DrawnItem>{WireItemOf(net, u1, u2)}))
            << net;
        const std::vector<DrawnItem> labels = Of(layout, DrawnKind::k_LocalLabel, net);
        ASSERT_EQ(labels.size(), 1U) << net;
        EXPECT_EQ(labels[0].aNm, u1) << net;
        EXPECT_EQ(labels[0].direction, Direction::k_Right) << net;
    }
    const ReadabilityCounts counts = CountsOf(tidy, layout, "s");
    EXPECT_EQ(counts.crossings, 0);
    EXPECT_EQ(counts.labels, 3);
    EXPECT_EQ(counts.pieceWire, counts.halfPerimeter); // R3 1.0: three straight wires
    EXPECT_EQ(counts.wiredSignalPins, 6);
    const SheetWiringNote wiring = WiringOf(result, "s");
    EXPECT_EQ(wiring.netsRouted, 3);
    EXPECT_EQ(wiring.netsWired, 3);
    EXPECT_EQ(wiring.joins, 3);
    EXPECT_EQ(wiring.labelsBefore, 6);
    EXPECT_EQ(wiring.labelsAfter, 3);
    EXPECT_TRUE(wiring.netsPutBack.empty());
    EXPECT_EQ(tidy.Check(layout), std::vector<DrawingProblem>{});
}

TEST(TidyWiringTest, AChipASeriesResistorAndAConnectorInLineGiveTwoStraightWires)
{
    // T2.9b's known answer "a chip, a series resistor and a connector: two straight wires, one label, R3 1.0,
    // R5 all pins", on a fixture where it can hold (B881 item 5, the lead's decision): the connector's pin on
    // OUT is in line with R1's far pin, and its fields are clear of that lane. Conn2Far has pin 1 at the top
    // and pin 2 eight steps below it; A10 puts J1 at the left edge, mirrored, and pin 2 then lands on the row
    // of U1's pin 2 (both blocks' tops on the area's top). U1's pin 2 drives R1, in line on its lane (A14:
    // one lane wire; N$1 has no name and is one piece, so no label); R1.2 and J1.2 face each other on that
    // row, so the router's join is one straight wire, and OUT keeps one label, on the lane at J1.2 (its
    // anchor pin, W5).
    TidyCase tidy;
    tidy.AddSymbol("Connector:Conn2Far",
                   test_support::GeoSymbol("Connector:Conn2Far", {{"1", "passive", "-5.08 0 0"},
                                                                  {"2", "passive", "-5.08 -10.16 0"}}));
    tidy.Add("U1", "MCU:Chip8");
    tidy.Add("R1", "Device:R");
    tidy.Add("J1", "Connector:Conn2Far");
    tidy.Connect("N$1", {P("U1", "2"), P("R1", "1")});
    tidy.Connect("OUT", {P("R1", "2"), P("J1", "2")});
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << TidyRefusalText(result);
    const SchematicLayout& layout = result.layoutAfter;
    const PointNm j1 = EndOf(tidy, layout, P("J1", "2"));
    const PointNm r1 = EndOf(tidy, layout, P("R1", "2"));
    EXPECT_EQ(Of(layout, DrawnKind::k_Wire, "N$1"),
              (std::vector<DrawnItem>{
                  WireItemOf("N$1", EndOf(tidy, layout, P("U1", "2")), EndOf(tidy, layout, P("R1", "1")))}));
    EXPECT_EQ(Of(layout, DrawnKind::k_Wire, "OUT"), (std::vector<DrawnItem>{WireItemOf("OUT", j1, r1)}));
    EXPECT_TRUE(Of(layout, DrawnKind::k_LocalLabel, "N$1").empty());
    const std::vector<DrawnItem> labels = Of(layout, DrawnKind::k_LocalLabel, "OUT");
    ASSERT_EQ(labels.size(), 1U);
    EXPECT_EQ(labels[0].owner, "J1");
    EXPECT_EQ(labels[0].aNm, j1);
    const ReadabilityCounts counts = CountsOf(tidy, layout, "s");
    EXPECT_EQ(counts.labels, 1);
    EXPECT_EQ(counts.signalPins, 4);
    EXPECT_EQ(counts.wiredSignalPins, 4); // R5: all pins
    EXPECT_EQ(counts.crossings, 0);
    EXPECT_EQ(counts.pieceWire, counts.halfPerimeter); // R3 1.0: two straight wires
    EXPECT_EQ(tidy.Check(layout), std::vector<DrawingProblem>{});
}

// B876's case (B881 item 5: the plan's known answer moved to the test above): with Connector:Conn2, J1's
// pin stands above U1's pin row and its fields stand in front of its room's end, so OUT's wire goes round
// them.
TEST(TidyWiringTest, AChipASeriesResistorAndAConnector)
{
    // U1's pin 6 drives R1, in line on its lane (A8, A14: one lane wire; N$1 has no name and is one piece, so
    // no label, Q99). R1's far pin goes to the connector J1, at the left edge, mirrored to face the page
    // (A10). OUT is two lone pins, R1.2 and J1.1: J1.1 is its label pin (the anchor, W5 point 1), so J1's
    // piece goes first and R1's searches from its stub's end, leaving right. One join, one label: on the lane
    // at J1.1. Every one of the 4 signal pins is wired (R5 4 of 4), with one label on 2 nets.
    //
    // The plan's words for this case say "two straight wires, R3 1.0". With these made-up symbols that can't
    // be: J1's pin stands 9 steps above U1's pin row (A11.3 puts both blocks' tops on the area's top, and
    // U1's block carries its title and fields above the chip), and J1's two fields, moved out by A6 (T6a-1's
    // reading 5), stand right in front of the end of J1.1's room, 2 steps above and below its lane. So the
    // wire leaves J1's room end up, round its Reference field (a text box is a wall rounded out to the grid,
    // T2.8 rule 2), down past its Value field and along under the blocks' fields to R1's lane, which it meets
    // from the front: 93 steps for a half-perimeter of 69. The lane wire is straight (10 steps), so R3 is 103
    // / 79.
    TidyCase tidy;
    tidy.Add("U1", "MCU:Chip8");
    tidy.Add("R1", "Device:R");
    tidy.Add("J1", "Connector:Conn2");
    tidy.Connect("N$1", {P("U1", "6"), P("R1", "1")});
    tidy.Connect("OUT", {P("R1", "2"), P("J1", "1")});
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << TidyRefusalText(result);
    const SchematicLayout& layout = result.layoutAfter;
    EXPECT_TRUE(Of(layout, DrawnKind::k_LocalLabel, "N$1").empty());
    const PointNm j1 = EndOf(tidy, layout, P("J1", "1"));
    const PointNm r1 = EndOf(tidy, layout, P("R1", "2"));
    const std::vector<DrawnItem> labels = Of(layout, DrawnKind::k_LocalLabel, "OUT");
    ASSERT_EQ(labels.size(), 1U);
    EXPECT_EQ(labels[0].owner, "J1");
    EXPECT_EQ(labels[0].aNm, j1);
    EXPECT_EQ(Of(layout, DrawnKind::k_Wire, "N$1"),
              (std::vector<DrawnItem>{
                  WireItemOf("N$1", EndOf(tidy, layout, P("U1", "6")), EndOf(tidy, layout, P("R1", "1")))}));
    const auto at = [](const PointNm from, const std::int64_t x, const std::int64_t y) {
        return PointNm{from.xNm + (x * k_gridNm), from.yNm + (y * k_gridNm)};
    };
    std::vector<DrawnItem> route{WireItemOf("OUT", j1, at(j1, 8, 0)),
                                 WireItemOf("OUT", at(j1, 8, -2), at(j1, 8, 0)),
                                 WireItemOf("OUT", at(j1, 8, -2), at(j1, 13, -2)),
                                 WireItemOf("OUT", at(j1, 13, -2), at(j1, 13, 16)),
                                 WireItemOf("OUT", at(j1, 13, 16), at(r1, 3, 7)),
                                 WireItemOf("OUT", r1, at(r1, 3, 0)),
                                 WireItemOf("OUT", at(r1, 3, 0), at(r1, 3, 7))};
    std::ranges::sort(route);
    EXPECT_EQ(r1, at(j1, 60, 9));
    EXPECT_EQ(Of(layout, DrawnKind::k_Wire, "OUT"), route);
    const ReadabilityCounts counts = CountsOf(tidy, layout, "s");
    EXPECT_EQ(counts.labels, 1);
    EXPECT_EQ(counts.signalNets, 2);
    EXPECT_EQ(counts.signalPins, 4);
    EXPECT_EQ(counts.wiredSignalPins, 4);
    EXPECT_EQ(counts.crossings, 0);
    EXPECT_EQ(counts.pieceWire, std::int64_t{103} * 12'700); // in KiCad's unit of 100 nm
    EXPECT_EQ(counts.halfPerimeter, std::int64_t{79} * 12'700);
    EXPECT_EQ(tidy.Check(layout), std::vector<DrawingProblem>{});
}

TEST(TidyWiringTest, TheWiringMovesNoPartAndTouchesOnlyTheNetsItems)
{
    // T2.9b: "Nothing is placed or moved." Every placement and every item that is not a net's wire, junction
    // or label is the labelled form's, to the byte.
    TidyCase tidy = FacingChips();
    tidy.Add("R1", "Device:R");
    tidy.Add("J1", "Connector:Conn2");
    tidy.Connect("OUT", {P("U1", "4"), P("R1", "1"), P("J1", "2")});
    const DrawResult wired = tidy.Layout(); // sorts the design, so the second layout below draws the same one
    const DrawResult labelled = LayoutSheets({}, tidy.GetDesignConst(), tidy.GetTextsConst(), tidy.Pages(),
                                             LayoutOptions{.isWired = false});
    ASSERT_FALSE(wired.refusal) << TidyRefusalText(wired);
    ASSERT_FALSE(labelled.refusal) << TidyRefusalText(labelled);
    EXPECT_GT(WiringOf(wired, "s").joins, 0);
    EXPECT_EQ(wired.layoutAfter.parts, labelled.layoutAfter.parts);
    EXPECT_EQ(PlacedItems(wired.layoutAfter), PlacedItems(labelled.layoutAfter));
    EXPECT_NE(wired.layoutAfter.items, labelled.layoutAfter.items);
}

TEST(TidyWiringTest, TheSameDesignGivesTheSameBytes)
{
    // T2.5 rule 3: the same design laid out and wired twice gives the same layout, edits and notes; the nets
    // given in the other order too (the design is sorted before it is drawn).
    TidyCase first = FacingChips();
    TidyCase second;
    second.Add("U2", "MCU:Chip8");
    second.Add("U1", "MCU:Chip8");
    second.Connect("C", {P("U2", "4"), P("U1", "5")});
    second.Connect("B", {P("U2", "3"), P("U1", "6")});
    second.Connect("A", {P("U2", "2"), P("U1", "7")});
    const DrawResult once = first.Layout();
    const DrawResult again = first.Layout();
    const DrawResult reordered = second.Layout();
    EXPECT_EQ(ToLayoutText(once.layoutAfter), ToLayoutText(again.layoutAfter));
    EXPECT_EQ(ToLayoutText(once.layoutAfter), ToLayoutText(reordered.layoutAfter));
    EXPECT_EQ(once.sheetNotes, reordered.sheetNotes);
}

TEST(TidyWiringTest, ANetIsWiredOnASheetOnATwoOutsideAThreesArea)
{
    // B868: 50 made-up chips need A2 (TidyPageSizeTest). They are wired in pairs: the right pin 6 of each odd
    // chip and the left pin 3 of the next (P1 to P25), so every block has one signal net and A11's order is
    // U1 to U50 (each even chip next to its mate by its weight, the others by the lower reference). A2's
    // first row holds 10 blocks, so U9 and U10 stand at its right end, past A3's area across. P5 is wired
    // there on A2's grid: one straight wire from pin end to pin end, both ends outside A3's area and inside
    // A2's.
    TidyCase tidy;
    for (std::int32_t index = 1; index <= 50; ++index) {
        tidy.Add("U" + std::to_string(index), "MCU:Chip8");
    }
    for (std::int32_t pair = 1; pair <= 25; ++pair) {
        tidy.Connect("P" + std::to_string(pair),
                     {P("U" + std::to_string((2 * pair) - 1), "6"), P("U" + std::to_string(2 * pair), "3")});
    }
    const DrawResult result = tidy.Layout();
    ASSERT_FALSE(result.refusal) << TidyRefusalText(result);
    ASSERT_EQ(PageOfSheet(result.layoutAfter, "s"), PageSize::k_A2);
    const SchematicLayout& layout = result.layoutAfter;
    const PointNm u9 = EndOf(tidy, layout, P("U9", "6"));
    const PointNm u10 = EndOf(tidy, layout, P("U10", "3"));
    EXPECT_EQ(Of(layout, DrawnKind::k_Wire, "P5"), (std::vector<DrawnItem>{WireItemOf("P5", u9, u10)}));
    for (const PointNm end : {u9, u10}) {
        EXPECT_FALSE(AreaOf(PageSize::k_A3).Holds(end));
        EXPECT_TRUE(AreaOf(PageSize::k_A2).Holds(end));
    }
    EXPECT_EQ(Of(layout, DrawnKind::k_LocalLabel, "P5").size(), 1U);
    EXPECT_EQ(tidy.Check(layout), std::vector<DrawingProblem>{});
}

} // namespace
