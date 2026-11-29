// schematic Design, PinType and Netlist (M8b-T2): KiCad's pin type words, the pin order, the canonical sort,
// and the canonical netlist with every pin of every part in exactly one net.

#include "perfboard/schematic/Design.hpp"

#include "SchematicTestSupport.hpp"
#include "perfboard/schematic/Netlist.hpp"
#include "perfboard/schematic/PinType.hpp"

#include <algorithm>
#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

using perfboard::core::ErrorCode;
using perfboard::schematic::Design;
using perfboard::schematic::MakeNetlist;
using perfboard::schematic::Net;
using perfboard::schematic::Netlist;
using perfboard::schematic::ParsePinType;
using perfboard::schematic::PinRef;
using perfboard::schematic::PinType;
using perfboard::schematic::SortDesign;
using perfboard::schematic::ToCanonicalText;
using perfboard::schematic::test_support::P;
using perfboard::schematic::test_support::Resistor;
using perfboard::schematic::test_support::ThreeResistorsAndAChip;

// KiCad's own words, in the order of its ELECTRICAL_PINTYPE (common/pin_type.h,
// GetCanonicalElectricalTypeName).
TEST(PinTypeTest, WordsAreKicadsCanonicalNames)
{
    const std::vector<std::string> kicadWords = {
        "input",       "output",   "bidirectional", "tri_state",      "passive",      "free",
        "unspecified", "power_in", "power_out",     "open_collector", "open_emitter", "no_connect"};
    for (std::size_t i = 0; i < kicadWords.size(); ++i) {
        const auto type = static_cast<PinType>(i);
        EXPECT_EQ(ToString(type), kicadWords[i]);
        const auto parsed = ParsePinType(kicadWords[i]);
        ASSERT_TRUE(parsed.IsOk()) << kicadWords[i];
        EXPECT_EQ(parsed.GetValueConst(), type);
    }
}

TEST(PinTypeTest, OtherWordsAreRefused)
{
    for (const char* word : {"", "Input", "power input", "tristate", "passive+no_connect"}) {
        const auto parsed = ParsePinType(word);
        ASSERT_FALSE(parsed.IsOk()) << word;
        EXPECT_EQ(parsed.GetError(), ErrorCode::k_InvalidArgument);
    }
}

TEST(PinRefTest, OrderedByRefdesThenPinInPlainBytes)
{
    std::vector<PinRef> pins = {P("R2", "1"), P("R10", "2"), P("R1", "2"), P("R1", "10")};
    std::ranges::sort(pins);
    EXPECT_EQ(pins, (std::vector<PinRef>{P("R1", "10"), P("R1", "2"), P("R10", "2"), P("R2", "1")}));
    EXPECT_EQ(P("R1", "2").ToText(), "R1.2");
}

TEST(DesignTest, SortDesignPutsEveryListInItsOrder)
{
    Design design = ThreeResistorsAndAChip();
    design.parts[3].fields = {{"MPN", "X"}, {"Datasheet", "d"}};
    std::ranges::reverse(design.parts);
    std::ranges::reverse(design.nets);
    std::ranges::reverse(design.parts[0].pins);
    design.sheets = {{"power", ""}, {"io", ""}};
    design.noConnectPins = {P("U1", "3"), P("R1", "1")};
    SortDesign(design);
    EXPECT_EQ(design.parts.front().refdes, "R1");
    EXPECT_EQ(design.parts.back().fields.front().name, "Datasheet");
    EXPECT_EQ(design.parts.back().pins.front().number, "1");
    EXPECT_EQ(design.nets.front().name, "GND");
    EXPECT_EQ(design.sheets.front().name, "io");
    EXPECT_EQ(design.noConnectPins.front(), P("R1", "1"));
}

TEST(NetlistTest, EveryPinIsInOneNetSortedByFirstPin)
{
    Design design = ThreeResistorsAndAChip();
    design.nets.pop_back(); // GND gone: R3.2 and U1.4 are alone
    EXPECT_EQ(ToCanonicalText(MakeNetlist(design)), "VCC: R1.1 U1.1\n"
                                                    "OUT: R1.2 R2.1 U1.2\n"
                                                    "IN: R2.2 R3.1 U1.3\n"
                                                    "(no name): R3.2\n"
                                                    "(no name): U1.4\n");
}

TEST(NetlistTest, PinsSortedAndUniqueAndEmptyNetsLeftOut)
{
    Design design;
    design.parts = {Resistor("R1"), Resistor("R2")};
    design.nets = {{"B", {P("R2", "1"), P("R1", "1"), P("R2", "1")}}, {"EMPTY", {}}};
    const Netlist netlist = MakeNetlist(design);
    EXPECT_EQ(ToCanonicalText(netlist), "B: R1.1 R2.1\n(no name): R1.2\n(no name): R2.2\n");
}

TEST(NetlistTest, NetsThatShareAPinAreJoinedAndAMissingPartsPinIsKept)
{
    // R1.1 is on B and on A, U9.1 on B and on the unnamed net: the three are one net, named A (first in byte
    // order, empty names left out), also B. C shares no pin, so it stays apart.
    Design design;
    design.parts = {Resistor("R1"), Resistor("R2")};
    design.nets = {{"B", {P("R1", "1"), P("U9", "1")}},
                   {"C", {P("R2", "1"), P("R2", "2")}},
                   {"A", {P("R1", "1"), P("R1", "2")}},
                   {"", {P("U9", "1"), P("U9", "2")}}};
    design.noConnectPins = {P("R2", "2"), P("R2", "2")};
    const Netlist netlist = MakeNetlist(design);
    EXPECT_EQ(ToCanonicalText(netlist), "A (also B): R1.1 R1.2 U9.1 U9.2\n"
                                        "C: R2.1 R2.2\n"
                                        "no-connect: R2.2\n");
    EXPECT_EQ(netlist.nets.front().otherNames, std::vector<std::string>{"B"});
}

TEST(NetlistTest, JoinedNetsGiveTheSameNetlistWhateverTheOrder)
{
    Design design;
    design.parts = {Resistor("R1"), Resistor("R2")};
    design.nets = {{"VCC", {P("R1", "1")}}, {"GND", {P("R2", "1")}}, {"X", {P("R1", "1"), P("R2", "1")}}};
    Design reversed = design;
    std::ranges::reverse(reversed.nets);
    EXPECT_EQ(MakeNetlist(design), MakeNetlist(reversed));
    EXPECT_EQ(ToCanonicalText(MakeNetlist(design)), "GND (also VCC, X): R1.1 R2.1\n"
                                                    "(no name): R1.2\n"
                                                    "(no name): R2.2\n");
}

TEST(NetlistTest, SameNetlistWhateverTheInputOrder)
{
    Design reversed = ThreeResistorsAndAChip();
    std::ranges::reverse(reversed.parts);
    std::ranges::reverse(reversed.nets);
    for (Net& net : reversed.nets) {
        std::ranges::reverse(net.pins);
    }
    EXPECT_EQ(MakeNetlist(reversed), MakeNetlist(ThreeResistorsAndAChip()));
}

} // namespace
