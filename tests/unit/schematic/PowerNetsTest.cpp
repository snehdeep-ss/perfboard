// schematic PowerNets (M8b-T5): which nets are power nets, and the two PWR_FLAG cases of the lead's rules: a
// rail fed through a connector or a battery gets a flag; a rail with only a chip's power_in pins gets none.

#include "perfboard/schematic/PowerNets.hpp"

#include "SchematicTestSupport.hpp"

#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

using perfboard::schematic::Design;
using perfboard::schematic::FindPowerNets;
using perfboard::schematic::IsPowerNetName;
using perfboard::schematic::Part;
using perfboard::schematic::PinType;
using perfboard::schematic::PowerNet;
using perfboard::schematic::RefdesPrefixOf;
using perfboard::schematic::test_support::Chip;
using perfboard::schematic::test_support::P;
using perfboard::schematic::test_support::Resistor;

Part TwoPinPart(const std::string& refdes, const PinType type1, const PinType type2)
{
    Part part = Resistor(refdes);
    part.pins = {{"1", "", type1}, {"2", "", type2}};
    return part;
}

TEST(PowerNetsTest, TheNameList)
{
    for (const char* name : {"GND", "GNDA", "GNDD", "GNDPWR", "Earth", "VCC", "VDD", "VEE", "VSS", "VBUS",
                             "VBAT", "+3V3", "+5V", "-12V", "+1V8", "+12V0"}) {
        EXPECT_TRUE(IsPowerNetName(name)) << name;
    }
    for (const char* name : {"", "gnd", "GND2", "SDA", "3V3", "+V3", "+3V3A", "+3.3V", "+", "+5", "VCC_IO"}) {
        EXPECT_FALSE(IsPowerNetName(name)) << name;
    }
}

TEST(PowerNetsTest, RefdesPrefix)
{
    EXPECT_EQ(RefdesPrefixOf("BT1"), "BT");
    EXPECT_EQ(RefdesPrefixOf("R10"), "R");
    EXPECT_EQ(RefdesPrefixOf("PS2"), "PS");
    EXPECT_EQ(RefdesPrefixOf("1A"), "");
}

// +5V is fed by J1 (a connector, passive pins) into U1's power_in: J1's pin is named as the feed.
TEST(PowerNetsTest, ARailFedByAConnectorGetsAFlag)
{
    const Design design{{Chip(), Resistor("J1")}, {{"+5V", {P("U1", "1"), P("J1", "1")}}}, {}, {}};
    const std::vector<PowerNet> nets = FindPowerNets(design);
    ASSERT_EQ(nets.size(), 1U);
    EXPECT_EQ(nets[0].name, "+5V");
    EXPECT_EQ(nets[0].reason, "pin U1.1 is power_in");
    EXPECT_TRUE(nets[0].needsPwrFlag);
    EXPECT_EQ(nets[0].flagReason, "no power_out pin; fed through J1.1");
    EXPECT_EQ(nets[0].feedPins, (std::vector{P("J1", "1")}));
}

TEST(PowerNetsTest, ABatteryOrAPlugFeedsToo)
{
    const Design design{
        {Chip(), Resistor("BT1"), Resistor("P3")},
        {{"VBAT", {P("U1", "1"), P("BT1", "1")}}, {"GND", {P("U1", "4"), P("P3", "2"), P("BT1", "2")}}},
        {},
        {}};
    const std::vector<PowerNet> nets = FindPowerNets(design);
    ASSERT_EQ(nets.size(), 2U);
    EXPECT_EQ(nets[0].name, "GND");
    EXPECT_EQ(nets[0].feedPins, (std::vector{P("BT1", "2"), P("P3", "2")}));
    EXPECT_EQ(nets[1].name, "VBAT");
    EXPECT_TRUE(nets[1].needsPwrFlag);
}

// VCC joins only U1.1 and a second chip's power_in: nothing feeds it, so no flag (ERC's "not driven" stays).
TEST(PowerNetsTest, ARailWithOnlyPowerInPinsGetsNone)
{
    Part chip2 = Chip();
    chip2.refdes = "U2";
    const Design design{
        {Chip(), chip2, Resistor("R1")}, {{"VCC", {P("U1", "1"), P("U2", "1"), P("R1", "1")}}}, {}, {}};
    const std::vector<PowerNet> nets = FindPowerNets(design);
    ASSERT_EQ(nets.size(), 1U);
    EXPECT_FALSE(nets[0].needsPwrFlag);
    EXPECT_EQ(nets[0].flagReason, "");
}

// A regulator's power_out drives the rail, so a connector on it needs no flag.
TEST(PowerNetsTest, APowerOutPinFeedsTheRail)
{
    const Design design{{TwoPinPart("U5", PinType::k_PowerIn, PinType::k_PowerOut), Resistor("J1")},
                        {{"+3V3", {P("U5", "2"), P("J1", "1")}}},
                        {},
                        {}};
    const std::vector<PowerNet> nets = FindPowerNets(design);
    ASSERT_EQ(nets.size(), 1U);
    EXPECT_EQ(nets[0].reason, "pin U5.2 is power_out");
    EXPECT_FALSE(nets[0].needsPwrFlag);
}

TEST(PowerNetsTest, ByNameOnlyAndNotAPowerNet)
{
    const Design design{{Resistor("R1"), Resistor("R2"), Resistor("PS1")},
                        {{"GND", {P("R1", "1"), P("PS1", "1")}}, {"SDA", {P("R1", "2"), P("R2", "1")}}},
                        {},
                        {}};
    const std::vector<PowerNet> nets = FindPowerNets(design);
    ASSERT_EQ(nets.size(), 1U);
    EXPECT_EQ(nets[0].name, "GND");
    EXPECT_EQ(nets[0].reason, "its name is on the power list");
    EXPECT_FALSE(nets[0].needsPwrFlag); // PS1 is neither J, P nor BT
}

} // namespace
