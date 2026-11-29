// A sheet's short view (M8b-T8, B52): parts and nets of one sheet from the design, the lists capped.

#include "perfboard/schematic/SheetView.hpp"

#include <gtest/gtest.h>
#include <string>

namespace perfboard::schematic {
namespace {

Pin P(const char* number)
{
    return Pin{number, "", PinType::k_Passive};
}

// R2, R10 and C1 on the root, U1 on /power/; GND joins all three, VIN only U1, and C1.2 is marked no-connect.
Design TwoSheets()
{
    Design design;
    design.parts = {Part{"C1", "Device:C", "100n", "", "", "", "/", {}, {P("1"), P("2")}},
                    Part{"R10", "Device:R", "1k", "R_0402", "", "", "/", {}, {P("1"), P("2")}},
                    Part{"R2", "Device:R", "10k", "R_0402", "", "", "/", {}, {P("1"), P("2")}},
                    Part{"U1", "Reg:LDO", "LDO", "SOT23", "", "", "/power/", {}, {P("1"), P("2"), P("3")}}};
    design.nets = {Net{"GND", {{"C1", "1"}, {"R2", "2"}, {"U1", "2"}}}, Net{"VIN", {{"U1", "1"}}},
                   Net{"A", {{"R10", "1"}, {"R2", "1"}}}};
    design.noConnectPins = {{"C1", "2"}};
    return design;
}

TEST(SheetViewTest, TakesThePartsOfTheSheetAndTheNetsOfTheirPins)
{
    const SheetView view = MakeSheetView(TwoSheets(), "/", {"/power/", "/"},
                                         {SheetLabel{"power", "GND", 5, 6}, SheetLabel{"global", "A", 1, 2}});
    EXPECT_EQ(view.sheets, (std::vector<std::string>{"/", "/power/"}));
    ASSERT_EQ(view.parts.size(), 3U);
    EXPECT_EQ(view.parts[0].ref, "C1");
    EXPECT_EQ(view.parts[1].ref, "R2"); // natural order: R2 before R10
    EXPECT_EQ(view.parts[2].ref, "R10");
    ASSERT_EQ(view.nets.size(), 2U);
    EXPECT_EQ(view.nets[0], (SheetNet{"A", {"R10.1", "R2.1"}, 0, false}));
    EXPECT_EQ(view.nets[1], (SheetNet{"GND", {"C1.1", "R2.2"}, 1, false}));
    EXPECT_EQ(view.noConnectPins, (std::vector<std::string>{"C1.2"}));
    EXPECT_EQ(view.labels.front().kind, "global");
    EXPECT_EQ(SheetSummary(view, 200), "sheet /: 3 parts, 2 nets, 2 labels, 1 no-connect pin (of 2 sheets)");

    const SheetView power = MakeSheetView(TwoSheets(), "/power/", {"/", "/power/"}, {});
    EXPECT_EQ(power.parts.size(), 1U);
    EXPECT_EQ(power.nets.size(), 2U);
    EXPECT_EQ(power.nets[0], (SheetNet{"GND", {"U1.2"}, 2, false}));
}

TEST(SheetViewTest, WritesOneJsonLineWithCappedLists)
{
    const SheetView view =
        MakeSheetView(TwoSheets(), "/", {"/", "/power/"}, {SheetLabel{"global", "A", 1, 2}});
    EXPECT_EQ(
        ToSheetJson(view, 1),
        R"({"sheet":"/","sheets":["/"],"more_sheets":1,)"
        R"("parts":[{"ref":"C1","value":"100n","lib_id":"Device:C","footprint":"","pins":2}],"more_parts":2,)"
        R"("nets":[{"name":"A","pins":["R10.1","R2.1"],"pins_elsewhere":0}],"more_nets":1,)"
        R"("labels":[{"kind":"global","text":"A","x_nm":1,"y_nm":2}],"no_connect":["C1.2"]})");
    EXPECT_EQ(SheetSummary(view, 1),
              "sheet /: 3 parts, 2 nets, 1 label, 1 no-connect pin (of 2 sheets); lists capped at 1");
}

// A net with no name (Q99) is marked: KiCad's own name for it ("Net-(") or, after the sheet path, an
// engine name ("N$3"); a name that only holds "N$" further in is not.
TEST(SheetViewTest, MarksANetWithNoName)
{
    Design design = TwoSheets();
    design.nets = {Net{"Net-(R2-Pad1)", {{"R2", "1"}, {"R10", "1"}}},
                   Net{"/x/N$3", {{"C1", "1"}, {"R2", "2"}}}, Net{"AN$3", {{"R10", "2"}}}};
    const SheetView view = MakeSheetView(design, "/", {"/"}, {});
    ASSERT_EQ(view.nets.size(), 3U);
    EXPECT_TRUE(view.nets[0].isUnnamed);  // "/x/N$3"
    EXPECT_FALSE(view.nets[1].isUnnamed); // "AN$3"
    EXPECT_TRUE(view.nets[2].isUnnamed);  // "Net-(R2-Pad1)"
    EXPECT_EQ(
        ToSheetJson(view, 1),
        R"({"sheet":"/","sheets":["/"],)"
        R"("parts":[{"ref":"C1","value":"100n","lib_id":"Device:C","footprint":"","pins":2}],"more_parts":2,)"
        R"("nets":[{"name":"/x/N$3","pins":["C1.1","R2.2"],"pins_elsewhere":0,"unnamed":true}],)"
        R"("more_nets":2,"labels":[],"no_connect":["C1.2"]})");
}

} // namespace
} // namespace perfboard::schematic
