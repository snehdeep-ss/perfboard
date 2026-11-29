// schematic op rules (M8b-T5): each op's rules from the lead's table, every op refusal code at least once,
// and what an accepted op does to the design (which then passes Validate).

#include "PlannerTestSupport.hpp"
#include "SchematicTestSupport.hpp"
#include "perfboard/schematic/SchematicPlanner.hpp"

#include <algorithm>
#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::AddFromLibrary;
using test_support::Chip;
using test_support::ErrorOf;
using test_support::Op;
using test_support::P;
using test_support::PlanAccepted;
using test_support::RefusalOf;
using test_support::SymbolText;
using test_support::ThreeResistorsAndAChip;
using test_support::Transaction;

// R1, R2, R3, U1 on nets VCC, OUT, IN, GND (SchematicTestSupport.hpp); U2, a second chip on no net; a sheet
// "power" under the root.
Design Base()
{
    Design design = ThreeResistorsAndAChip();
    Part chip2 = Chip();
    chip2.refdes = "U2";
    design.parts.push_back(chip2);
    design.sheets = {{"power", ""}};
    return design;
}

Part PartOf(const Design& design, const std::string& refdes)
{
    for (const Part& part : design.parts) {
        if (part.refdes == refdes) {
            return part;
        }
    }
    ADD_FAILURE() << "no part " << refdes;
    return {};
}

bool HasNet(const Design& design, const std::string& name)
{
    return std::ranges::find(design.nets, name, &Net::name) != design.nets.end();
}

// The pins of the net with this name; none when there is no such net.
std::vector<PinRef> PinsOf(const Design& design, const std::string& name)
{
    const auto net = std::ranges::find(design.nets, name, &Net::name);
    return net == design.nets.end() ? std::vector<PinRef>{} : net->pins;
}

// ---- AddSheet ----

TEST(SchematicOpRulesTest, AddSheet)
{
    const SchematicPlan plan = PlanAccepted(Transaction({Op("s", AddSheet{"usb", ""})}), Base());
    EXPECT_EQ(plan.designAfter.sheets, (std::vector<Sheet>{{"power", ""}, {"usb", ""}}));
    EXPECT_EQ(RefusalOf(Op("s", AddSheet{"", ""}), Base()), "BAD_NAME");
    EXPECT_EQ(RefusalOf(Op("s", AddSheet{"a/b", ""}), Base()), "BAD_NAME");
    EXPECT_EQ(RefusalOf(Op("s", AddSheet{"a\tb", ""}), Base()), "BAD_NAME");
    EXPECT_EQ(RefusalOf(Op("s", AddSheet{std::string(257, 'a'), ""}), Base()), "BAD_NAME");
    EXPECT_EQ(RefusalOf(Op("s", AddSheet{"power", ""}), Base()), "NAME_TAKEN");
    EXPECT_EQ(RefusalOf(Op("s", AddSheet{"usb", "nowhere"}), Base()), "UNKNOWN_SHEET");
    EXPECT_EQ(RefusalOf(Op("s", AddSheet{"usb", "power"}), Base()), "SHEET_TOO_DEEP");
}

// ---- AddSymbol ----

TEST(SchematicOpRulesTest, AddSymbolFromTheLibraryAndFromText)
{
    const std::string text = SymbolText("Sensor:T1", {{"1", "power_in"}, {"2", "output"}, {"3", "power_in"}});
    const SchematicPlan plan = PlanAccepted(
        Transaction({AddFromLibrary("r", "R", "Device:R", {{"Value", "4k7"}, {"MPN", "RC0402"}}, "power"),
                     Op("t", AddSymbol{"U", "", text, "", {{"Footprint", "Package_TO_SOT_SMD:SOT-23"}}})}),
        Base());
    EXPECT_EQ(plan.results[0].reference, "R4");
    EXPECT_EQ(plan.results[1].reference, "U3");
    const Part resistor = PartOf(plan.designAfter, "R4");
    EXPECT_EQ(resistor.libId, "Device:R");
    EXPECT_EQ(resistor.value, "4k7");
    EXPECT_EQ(resistor.sheet, "power");
    EXPECT_EQ(resistor.fields, (std::vector<Field>{{"MPN", "RC0402"}}));
    const Part sensor = PartOf(plan.designAfter, "U3");
    EXPECT_EQ(sensor.libId, "Sensor:T1");
    EXPECT_EQ(sensor.value, "T1"); // the symbol's own Value
    EXPECT_EQ(sensor.footprint, "Package_TO_SOT_SMD:SOT-23");
    EXPECT_EQ(sensor.pins.size(), 3U);
    // The change carries the symbol's text, as given or as the library gave it, for the drawing.
    ASSERT_EQ(plan.changes.size(), 2U);
    const std::optional<std::string> libraryText = test_support::MadeUpLibrary("Device:R");
    ASSERT_TRUE(libraryText.has_value());
    EXPECT_EQ(std::get<AddSymbol>(plan.changes[0].op).symbolText, libraryText.value_or(""));
    EXPECT_EQ(std::get<AddSymbol>(plan.changes[1].op).symbolText, text);
    EXPECT_EQ(plan.changes[1].reference, "U3");
}

TEST(SchematicOpRulesTest, AddSymbolRefusals)
{
    const Design base = Base();
    const std::string resistor = SymbolText("Device:R", {{"1", "passive"}, {"2", "passive"}});
    EXPECT_EQ(RefusalOf(Op("a", AddSymbol{"", "Device:R", "", "", {}}), base), "BAD_REFDES_PREFIX");
    EXPECT_EQ(RefusalOf(Op("a", AddSymbol{"r", "Device:R", "", "", {}}), base), "BAD_REFDES_PREFIX");
    EXPECT_EQ(RefusalOf(Op("a", AddSymbol{"ABCDEFGHI", "Device:R", "", "", {}}), base), "BAD_REFDES_PREFIX");
    EXPECT_EQ(RefusalOf(Op("a", AddSymbol{"R", "Device:R", "", "nowhere", {}}), base), "UNKNOWN_SHEET");
    EXPECT_EQ(RefusalOf(Op("a", AddSymbol{"R", "Device:R", resistor, "", {}}), base), "BAD_SYMBOL"); // both
    EXPECT_EQ(RefusalOf(Op("a", AddSymbol{"R", "", "", "", {}}), base), "BAD_SYMBOL"); // neither
    EXPECT_EQ(RefusalOf(Op("a", AddSymbol{"R", "", "(symbol \"R\"", "", {}}), base),
              "BAD_SYMBOL"); // unreadable
    EXPECT_EQ(RefusalOf(Op("a", AddSymbol{"R", "", "(symbol \"Device:R\")", "", {}}), base), "BAD_SYMBOL");
    EXPECT_EQ(RefusalOf(Op("a", AddSymbol{"R", "Device", "", "", {}}), base), "BAD_SYMBOL"); // not lib:name
    EXPECT_EQ(RefusalOf(Op("a", AddSymbol{"R", "Device:Nope", "", "", {}}), base), "UNKNOWN_SYMBOL");
    // A text's symbol must be named lib:name, each part 1 to 256 bytes.
    EXPECT_EQ(RefusalOf(Op("a", AddSymbol{"R", "", SymbolText("R", {{"1", "passive"}}), "", {}}), base),
              "BAD_SYMBOL");
    EXPECT_EQ(
        RefusalOf(
            Op("a", AddSymbol{"R", "", SymbolText(std::string(257, 'L') + ":R", {{"1", "passive"}}), "", {}}),
            base),
        "BAD_SYMBOL");
    EXPECT_EQ(
        RefusalOf(
            Op("a", AddSymbol{"R", "", SymbolText(std::string(256, 'L') + ":R", {{"1", "passive"}}), "", {}}),
            base),
        "");
    // A text over 1 MB is refused before it is read.
    std::string big = SymbolText("Device:R", {{"1", "passive"}});
    big.insert(big.size() - 2, std::string(1'048'576, ' '));
    EXPECT_EQ(RefusalOf(Op("a", AddSymbol{"R", "", big, "", {}}), base), "BAD_SYMBOL");
    EXPECT_EQ(
        RefusalOf(
            Op("a", AddSymbol{"PWR", "", SymbolText("power:GND", {{"1", "power_in"}}, "(power)"), "", {}}),
            base),
        "POWER_SYMBOL_NOT_A_PART");
    // M8b-T6's re-review: the library "power" is the engine's own.
    EXPECT_EQ(
        RefusalOf(Op("a", AddSymbol{"U", "", SymbolText("power:Chip", {{"1", "passive"}}), "", {}}), base),
        "BAD_SYMBOL");
    // M8b-T6's review: a hidden power_in pin (KiCad joins it by its name, out of sight), in both of KiCad's
    // forms.
    EXPECT_EQ(
        RefusalOf(
            Op("a", AddSymbol{"U", "", SymbolText("L:U", {{"1", "power_in"}}, "", "(hide yes)"), "", {}}),
            base),
        "HIDDEN_POWER_PIN");
    EXPECT_EQ(
        RefusalOf(Op("a", AddSymbol{"U", "", SymbolText("L:U", {{"1", "power_in"}}, "", "hide"), "", {}}),
                  base),
        "HIDDEN_POWER_PIN");
    EXPECT_EQ(
        RefusalOf(
            Op("a", AddSymbol{"U", "", SymbolText("L:U", {{"1", "passive"}}, "", "(hide yes)"), "", {}}),
            base),
        "");
    EXPECT_EQ(
        RefusalOf(
            Op("a", AddSymbol{"U", "", SymbolText("L:U", {{"1", "power_in"}}, "", "(hide no)"), "", {}}),
            base),
        "");
    EXPECT_EQ(RefusalOf(Op("a", AddSymbol{"R", "Device:R", "", "", {{"Reference", "R9"}}}), base),
              "REFERENCE_IS_ENGINES");
    EXPECT_EQ(RefusalOf(Op("a", AddSymbol{"R", "Device:R", "", "", {{"Footprint", "R_0402"}}}), base),
              "BAD_FOOTPRINT_ID");
}

// A symbol with two pins of one number (stacked pins, B521) and one with more than 2,000 pins.
TEST(SchematicOpRulesTest, AddSymbolRefusesRepeatedPinNumbersAndTooManyPins)
{
    const std::string twice = SymbolText("Device:R", {{"1", "passive"}, {"1", "passive"}});
    const SchematicPlan plan = test_support::Plan(Transaction({Op("a", AddSymbol{"R", "", twice, "", {}})}));
    ASSERT_TRUE(plan.results[0].error.has_value());
    EXPECT_EQ(ErrorOf(plan.results[0]).code, "BAD_SYMBOL");
    EXPECT_EQ(ErrorOf(plan.results[0]).message, "Device:R has more than one pin numbered 1");

    std::vector<std::pair<std::string, std::string>> pins;
    for (int number = 1; number <= 2'001; ++number) {
        pins.emplace_back(std::to_string(number), "passive");
    }
    EXPECT_EQ(RefusalOf(Op("a", AddSymbol{"U", "", SymbolText("Big:FPGA", pins), "", {}})), "BAD_SYMBOL");
    pins.pop_back();
    EXPECT_EQ(RefusalOf(Op("a", AddSymbol{"U", "", SymbolText("Big:FPGA", pins), "", {}})), "");
}

TEST(SchematicOpRulesTest, AddSymbolRefusesThePartAfterFiveThousand)
{
    Design design;
    for (int number = 1; number <= 5'000; ++number) {
        design.parts.push_back(test_support::Resistor("R" + std::to_string(number)));
    }
    EXPECT_EQ(RefusalOf(AddFromLibrary("a", "C", "Device:C"), design), "TOO_MANY_PARTS");
    design.parts.pop_back();
    EXPECT_EQ(RefusalOf(AddFromLibrary("a", "C", "Device:C"), design), "");
}

// ---- SetFields ----

TEST(SchematicOpRulesTest, SetFields)
{
    const Design design = Base();
    const SchematicPlan plan = PlanAccepted(
        Transaction({Op(
            "f", SetFields{"U1", {{"Value", "ATtiny"}, {"Footprint", ""}, {"MPN", ""}, {"DNP", "yes"}}})}),
        design);
    const Part chip = PartOf(plan.designAfter, "U1");
    EXPECT_EQ(chip.value, "ATtiny");
    EXPECT_EQ(chip.footprint, "");                                // KiCad's own field: set to empty
    EXPECT_EQ(chip.fields, (std::vector<Field>{{"DNP", "yes"}})); // MPN removed, DNP added
    EXPECT_EQ(RefusalOf(Op("f", SetFields{"U9", {{"Value", "x"}}}), design), "UNKNOWN_REF");
    EXPECT_EQ(RefusalOf(Op("f", SetFields{"U1", {{"Reference", "U7"}}}), design), "REFERENCE_IS_ENGINES");
    EXPECT_EQ(RefusalOf(Op("f", SetFields{"U1", {{"", "x"}}}), design), "BAD_FIELD");
    EXPECT_EQ(RefusalOf(Op("f", SetFields{"U1", {{"M\nPN", "x"}}}), design), "BAD_FIELD");
    EXPECT_EQ(RefusalOf(Op("f", SetFields{"U1", {{std::string(257, 'F'), "x"}}}), design), "BAD_FIELD");
    EXPECT_EQ(RefusalOf(Op("f", SetFields{"U1", {{"MPN", std::string(4'001, 'x')}}}), design), "BAD_FIELD");
    EXPECT_EQ(RefusalOf(Op("f", SetFields{"U1", {{"MPN", std::string(4'000, 'x')}}}), design), "");
    EXPECT_EQ(RefusalOf(Op("f", SetFields{"U1", {{"ki_keywords", "x"}}}), design), "BAD_FIELD");
    // KiCad's own field names, matched ignoring case.
    EXPECT_EQ(RefusalOf(Op("f", SetFields{"U1", {{"reference", "U7"}}}), design), "REFERENCE_IS_ENGINES");
    for (const char* name : {"value", "FOOTPRINT", "datasheet", "DescriptioN"}) {
        EXPECT_EQ(RefusalOf(Op("f", SetFields{"U1", {{name, "x"}}}), design), "BAD_FIELD") << name;
    }
    const SchematicPlan wrongCase =
        test_support::Plan(Transaction({Op("f", SetFields{"U1", {{"value", "x"}}})}), design);
    ASSERT_TRUE(wrongCase.results[0].error.has_value());
    EXPECT_EQ(ErrorOf(wrongCase.results[0]).hint, "spell it \"Value\", as KiCad does");
    EXPECT_EQ(RefusalOf(Op("f", SetFields{"U1", {{"Footprint", "a:b:c"}}}), design), "BAD_FOOTPRINT_ID");
    EXPECT_EQ(RefusalOf(Op("f", SetFields{"U1", {{"Footprint", ":b"}}}), design), "BAD_FOOTPRINT_ID");
}

// ---- Connect ----

TEST(SchematicOpRulesTest, ConnectMakesANetOrAddsToOne)
{
    const SchematicPlan plan =
        PlanAccepted(Transaction({Op("c1", Connect{{P("U2", "3")}, "SDA"}),
                                  Op("c2", Connect{{P("U2", "1"), P("U1", "1")}, "VCC"})}),
                     Base());
    EXPECT_TRUE(HasNet(plan.designAfter, "SDA"));
    EXPECT_EQ(PinsOf(plan.designAfter, "SDA"), (std::vector{P("U2", "3")}));
    EXPECT_EQ(PinsOf(plan.designAfter, "VCC"), (std::vector{P("R1", "1"), P("U1", "1"), P("U2", "1")}));
    EXPECT_EQ(plan.results[1].notes,
              (std::vector<std::string>{"pin U1.1 is on VCC already: nothing changed for it"}));
}

TEST(SchematicOpRulesTest, ConnectRefusals)
{
    Design design = Base();
    design.noConnectPins = {P("U2", "3")};
    // An empty name makes a net with no name (Q99): one pin alone needs a name (SchematicUnnamedNetTest).
    EXPECT_EQ(RefusalOf(Op("c", Connect{{P("U2", "2")}, ""}), design), "NAME_NEEDED");
    EXPECT_EQ(RefusalOf(Op("c", Connect{{P("U2", "1")}, "A\x01"}), design), "BAD_NAME");
    EXPECT_EQ(RefusalOf(Op("c", Connect{{P("U2", "1")}, std::string(257, 'N')}), design), "BAD_NAME");
    EXPECT_EQ(RefusalOf(Op("c", Connect{{P("U2", "1")}, "D[0..7]"}), design), "BUS_NOT_SUPPORTED");
    EXPECT_EQ(RefusalOf(Op("c", Connect{{P("U2", "1")}, "{SPI}"}), design), "BUS_NOT_SUPPORTED");
    EXPECT_EQ(RefusalOf(Op("c", Connect{{P("U2", "1")}, "Net-(R1-Pad1)"}), design), "RESERVED_NET_NAME");
    EXPECT_EQ(RefusalOf(Op("c", Connect{{P("U2", "1")}, "unconnected-(U2-Pad1)"}), design),
              "RESERVED_NET_NAME");
    EXPECT_EQ(RefusalOf(Op("c", Connect{{P("U2", "1")}, "/SDA"}), design), "RESERVED_NET_NAME");
    // B532: KiCad writes a '/' inside a net name as "{slash}", so the proof would fail; refused anywhere.
    EXPECT_EQ(RefusalOf(Op("c", Connect{{P("U2", "1")}, "I2C/SDA"}), design), "BAD_NAME");
    EXPECT_EQ(RefusalOf(Op("c", Connect{{P("U2", "1")}, "SDA/"}), design), "BAD_NAME");
    // M8b-T6's review: "${" would be a KiCad text variable; "N$" is the engine's own form for unnamed nets.
    EXPECT_EQ(RefusalOf(Op("c", Connect{{P("U2", "1")}, "A${B}"}), design), "BAD_NAME");
    EXPECT_EQ(RefusalOf(Op("c", Connect{{P("U2", "1")}, "N$3"}), design), "RESERVED_NET_NAME");
    EXPECT_EQ(RefusalOf(Op("c", Connect{{P("U2", "1")}, "AN$3"}), design), "");
    EXPECT_EQ(RefusalOf(Op("c", Connect{{P("U2", "1")}, "A$B"}), design), "");
    EXPECT_EQ(RefusalOf(Op("c", Connect{{}, "SDA"}), design), "NO_PINS");
    EXPECT_EQ(RefusalOf(Op("c", Connect{{P("U9", "1")}, "SDA"}), design), "UNKNOWN_REF");
    EXPECT_EQ(RefusalOf(Op("c", Connect{{P("U2", "1"), P("U2", "7")}, "SDA"}), design), "UNKNOWN_PIN");
    EXPECT_EQ(RefusalOf(Op("c", Connect{{P("U2", "3")}, "SDA"}), design), "PIN_IS_NO_CONNECT");
}

// A pin on another net is refused, so no op joins two nets by accident.
TEST(SchematicOpRulesTest, ConnectRefusesAPinOnAnotherNet)
{
    const SchematicPlan plan =
        test_support::Plan(Transaction({Op("c", Connect{{P("R1", "1")}, "GND"})}), Base());
    ASSERT_TRUE(plan.results[0].error.has_value());
    EXPECT_EQ(ErrorOf(plan.results[0]).code, "PIN_ON_OTHER_NET");
    EXPECT_EQ(ErrorOf(plan.results[0]).message, "pin R1.1 is on net VCC, not GND");
}

// ---- Disconnect ----

TEST(SchematicOpRulesTest, Disconnect)
{
    const SchematicPlan plan =
        PlanAccepted(Transaction({Op("d", Disconnect{{P("R1", "1"), P("U1", "1"), P("U2", "3")}})}), Base());
    EXPECT_FALSE(HasNet(plan.designAfter, "VCC")); // left with no pin: gone
    EXPECT_EQ(plan.results[0].notes,
              (std::vector<std::string>{"net VCC has no pin left and is gone",
                                        "pin U2.3 is on no net: nothing changed for it"}));
    EXPECT_EQ(RefusalOf(Op("d", Disconnect{{P("R1", "9")}}), Base()), "UNKNOWN_PIN");
    EXPECT_EQ(RefusalOf(Op("d", Disconnect{{P("R9", "1")}}), Base()), "UNKNOWN_REF");
}

// Disconnect on a pin marked no-connect removes the mark (the lead's rule, 2026-11-19), so it can be
// connected; a pin on no net with no mark is still "nothing changed".
TEST(SchematicOpRulesTest, DisconnectSkipsAPinNamedTwice)
{
    const SchematicPlan plan = PlanAccepted(
        Transaction({Op("d", Disconnect{{P("U2", "3"), P("U2", "3"), P("R1", "1"), P("R1", "1")}})}), Base());
    EXPECT_EQ(plan.results[0].notes,
              (std::vector<std::string>{"pin U2.3 is on no net: nothing changed for it"}));
    EXPECT_EQ(PinsOf(plan.designAfter, "VCC"), (std::vector{P("U1", "1")}));
}

TEST(SchematicOpRulesTest, DisconnectRemovesANoConnectMark)
{
    Design design = Base();
    design.noConnectPins = {P("U2", "3")};
    const SchematicPlan plan = PlanAccepted(Transaction({Op("d", Disconnect{{P("U2", "3"), P("U2", "2")}}),
                                                         Op("c", Connect{{P("U2", "3")}, "SDA"})}),
                                            design);
    EXPECT_EQ(plan.results[0].notes,
              (std::vector<std::string>{"pin U2.3: no-connect mark removed",
                                        "pin U2.2 is on no net: nothing changed for it"}));
    EXPECT_TRUE(plan.designAfter.noConnectPins.empty());
    EXPECT_EQ(PinsOf(plan.designAfter, "SDA"), (std::vector{P("U2", "3")}));
    const SchematicPlan kept = PlanAccepted(Transaction({Op("d", Disconnect{{P("U2", "2")}})}), design);
    EXPECT_EQ(kept.designAfter.noConnectPins, (std::vector{P("U2", "3")}));
}

// ---- NameNet ----

TEST(SchematicOpRulesTest, NameNetRenamesAndNeverJoins)
{
    const SchematicPlan plan = PlanAccepted(
        Transaction({Op("n", NameNet{"OUT", "PULLUP"}), Op("c", Connect{{P("U2", "3")}, "PULLUP"})}), Base());
    EXPECT_FALSE(HasNet(plan.designAfter, "OUT"));
    EXPECT_EQ(PinsOf(plan.designAfter, "PULLUP").size(), 4U);
    // Renaming to a name another net has would join them: refused.
    const SchematicPlan taken = test_support::Plan(Transaction({Op("n", NameNet{"OUT", "IN"})}), Base());
    ASSERT_TRUE(taken.results[0].error.has_value());
    EXPECT_EQ(ErrorOf(taken.results[0]).code, "NAME_TAKEN");
    EXPECT_EQ(taken.designAfter.nets.size(), 4U);
    EXPECT_EQ(RefusalOf(Op("n", NameNet{"NOPE", "X"}), Base()), "UNKNOWN_NET");
    EXPECT_EQ(RefusalOf(Op("n", NameNet{"OUT", "A/B"}), Base()), "BAD_NAME"); // B532
    const SchematicPlan same = PlanAccepted(Transaction({Op("n", NameNet{"OUT", "OUT"})}), Base());
    EXPECT_EQ(same.results[0].notes,
              (std::vector<std::string>{"net OUT has that name already: nothing changed"}));
    EXPECT_EQ(RefusalOf(Op("n", NameNet{"OUT", "A[1]"}), Base()), "BUS_NOT_SUPPORTED");
    EXPECT_EQ(RefusalOf(Op("n", NameNet{"OUT", "Net-(X)"}), Base()), "RESERVED_NET_NAME");
    EXPECT_EQ(RefusalOf(Op("n", NameNet{"OUT", ""}), Base()), "BAD_NAME");
    // A net KiCad named itself can be renamed (then joined pin by pin).
    Design design = Base();
    design.nets[1].name = "Net-(R1-Pad2)";
    PlanAccepted(Transaction({Op("n", NameNet{"Net-(R1-Pad2)", "OUT"})}), design);
}

// ---- MarkNoConnect ----

TEST(SchematicOpRulesTest, MarkNoConnect)
{
    Design design = Base();
    design.noConnectPins = {P("U2", "2")};
    const SchematicPlan plan = PlanAccepted(
        Transaction({Op("m1", MarkNoConnect{P("U2", "3")}), Op("m2", MarkNoConnect{P("U2", "2")})}), design);
    EXPECT_EQ(plan.designAfter.noConnectPins, (std::vector{P("U2", "2"), P("U2", "3")}));
    EXPECT_EQ(plan.results[1].notes,
              (std::vector<std::string>{"pin U2.2 is marked no-connect already: nothing changed"}));
    EXPECT_EQ(RefusalOf(Op("m", MarkNoConnect{P("U2", "8")}), design), "UNKNOWN_PIN");
    EXPECT_EQ(RefusalOf(Op("m", MarkNoConnect{P("R1", "2")}), design), "PIN_ON_NET");
    // U2.1 is a power_in pin on no net: a chip's supply pin is never left open by a mark.
    EXPECT_EQ(RefusalOf(Op("m", MarkNoConnect{P("U2", "1")}), design), "NO_CONNECT_ON_POWER_PIN");
    // Even when that power_in pin is marked already (a design read from KiCad may have one).
    design.noConnectPins.push_back(P("U2", "4"));
    EXPECT_EQ(RefusalOf(Op("m", MarkNoConnect{P("U2", "4")}), design), "NO_CONNECT_ON_POWER_PIN");
}

// ---- RemoveSymbol ----

TEST(SchematicOpRulesTest, RemoveSymbolNamesTheNetsItLeftShort)
{
    Design design = Base();
    design.noConnectPins = {P("U2", "3")};
    const SchematicPlan plan =
        PlanAccepted(Transaction({Op("r1", RemoveSymbol{"U1"}), Op("r2", RemoveSymbol{"U2"})}), design);
    // U1 leaves VCC with R1.1 and GND with R3.2 (1 pin each); OUT and IN keep 2.
    EXPECT_EQ(plan.results[0].netsLeftShort, (std::vector<std::string>{"GND", "VCC"}));
    EXPECT_EQ(plan.results[0].notes,
              (std::vector<std::string>{"net GND has 1 pin left", "net VCC has 1 pin left"}));
    EXPECT_TRUE(plan.results[1].netsLeftShort.empty());
    EXPECT_TRUE(plan.designAfter.noConnectPins.empty()); // its marks went with it
    EXPECT_EQ(plan.designAfter.parts.size(), 3U);

    const SchematicPlan gone =
        PlanAccepted(Transaction({Op("r1", RemoveSymbol{"R3"}), Op("r2", RemoveSymbol{"U1"})}), Base());
    // R3 left GND with U1.4 alone; U1 then empties GND and leaves IN and VCC with 1 pin each.
    EXPECT_EQ(gone.results[0].netsLeftShort, (std::vector<std::string>{"GND"}));
    EXPECT_EQ(gone.results[1].netsLeftShort, (std::vector<std::string>{"GND", "IN", "VCC"}));
    EXPECT_EQ(gone.results[1].notes,
              (std::vector<std::string>{"net GND has no pin left and is gone", "net IN has 1 pin left",
                                        "net VCC has 1 pin left"}));
    EXPECT_EQ(RefusalOf(Op("r", RemoveSymbol{"Q1"}), Base()), "UNKNOWN_REF");
}

// ---- AddBlock, AddSchTestPoint ----

TEST(SchematicOpRulesTest, BlocksAndTestPointsAreNotAvailableYet)
{
    const SchematicPlan plan = test_support::Plan(Transaction(
        {Op("b", AddBlock{"buck", "", "tps@1", "", {}, {}}), Op("t", AddSchTestPoint{"GND", "TP"})}));
    ASSERT_TRUE(plan.results[0].error && plan.results[1].error);
    EXPECT_EQ(ErrorOf(plan.results[0]).code, "UNSUPPORTED_OP");
    EXPECT_NE(ErrorOf(plan.results[0]).hint.find("B502"), std::string::npos);
    EXPECT_EQ(ErrorOf(plan.results[1]).code, "UNSUPPORTED_OP");
    EXPECT_NE(ErrorOf(plan.results[1]).hint.find("B506"), std::string::npos);
}

} // namespace
