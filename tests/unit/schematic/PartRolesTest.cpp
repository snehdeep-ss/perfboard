// schematic groups and roles (M8b2-T4, T2.7's tests): known answers for each rule and each role, every answer
// worked out by hand in the comment beside it, each rule at its edge on both sides, and the faults T2.7
// names.
//
// The `rp2040` test uses facts of KiCad's demo tiny_tapeout (its sheet `rp2040`: references, pin numbers and
// nets as KiCad's netlist of the demo gives them), by the Tiny Tapeout project, Apache-2.0 (the demo's
// LICENSE.txt). Only facts are used; nothing of the demo's drawing.

#include "perfboard/schematic/PartRoles.hpp"

#include "SchematicTestSupport.hpp"

#include <algorithm>
#include <gtest/gtest.h>
#include <initializer_list>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::P;

// A part with pins "1" to "count", all passive, on the root sheet.
Part MakePart(const std::string& refdes, const int count)
{
    Part part;
    part.refdes = refdes;
    part.libId = "Test:" + refdes;
    for (int pin = 1; pin <= count; ++pin) {
        part.pins.push_back({std::to_string(pin), "", PinType::k_Passive});
    }
    return part;
}

// A part with exactly these pin numbers, all passive.
Part MakePart(const std::string& refdes, const std::initializer_list<const char*> pins)
{
    Part part;
    part.refdes = refdes;
    part.libId = "Test:" + refdes;
    for (const char* pin : pins) {
        part.pins.push_back({pin, "", PinType::k_Passive});
    }
    return part;
}

void SetType(Design& design, const PinRef& pin, const PinType type)
{
    for (Part& part : design.parts) {
        for (Pin& each : part.pins) {
            if (part.refdes == pin.refdes && each.number == pin.pin) {
                each.type = type;
            }
        }
    }
}

const SmallPart& SmallOf(const SheetRoles& roles, const std::string& refdes)
{
    const auto found = std::ranges::find(roles.small, refdes, &SmallPart::refdes);
    if (found == roles.small.end()) {
        ADD_FAILURE() << "no small part " << refdes;
        static const SmallPart none;
        return none;
    }
    return *found;
}

using Refs = std::vector<std::string>;

// ---- natural order, anchors, nets ----

TEST(PartRolesTest, NaturalOrderPutsR2BeforeR10)
{
    EXPECT_TRUE(NaturalRefLess("R2", "R10"));
    EXPECT_FALSE(NaturalRefLess("R10", "R2"));
    EXPECT_TRUE(NaturalRefLess("C9", "R1"));                                 // the letters first, by bytes
    EXPECT_TRUE(NaturalRefLess("R1", "R01") != NaturalRefLess("R01", "R1")); // equal by value: by bytes
    EXPECT_FALSE(NaturalRefLess("R2", "R2"));
}

// 5 pins make an anchor and 4 a small part; a connector (J or P and digits) of any size is an anchor; "JP1"
// is not a connector.
TEST(PartRolesTest, AnchorsAtFivePinsAndConnectorsOfAnySize)
{
    const Design design{
        {MakePart("U1", 5), MakePart("U2", 4), MakePart("J1", 2), MakePart("P3", 1), MakePart("JP1", 2)},
        {},
        {},
        {}};
    const SheetRoles roles = FindSheetRoles(design, "");
    EXPECT_EQ(roles.anchors, (Refs{"J1", "P3", "U1"}));
    ASSERT_EQ(roles.small.size(), 2U);
    EXPECT_EQ(roles.small[0].refdes, "JP1");
    EXPECT_EQ(roles.small[1].refdes, "U2");
    EXPECT_TRUE(IsConnectorRef("J12"));
    EXPECT_FALSE(IsConnectorRef("J"));
    EXPECT_FALSE(IsConnectorRef("J1A"));
    EXPECT_FALSE(IsConnectorRef("JP1"));
}

// Ground: the name in capitals holds GND or is VSS, EARTH, 0V (after its sheet path); negative: starts with
// '-' or is VEE; any other power net is a positive rail (VSSA too, the known limit). Power by name (part 1's
// list) or by a power_in pin. Signal: 2 or more pins; one pin: a one-pin net.
TEST(PartRolesTest, NetKinds)
{
    Design design{{MakePart("U1", 12)}, {}, {}, {}};
    const std::vector<std::pair<std::string, NetKind>> want{
        {"/a/GND", NetKind::k_Ground},     {"AGND_1", NetKind::k_Ground},
        {"VSS", NetKind::k_Ground},        {"-12V", NetKind::k_NegativeRail},
        {"VEE", NetKind::k_NegativeRail},  {"+3V3", NetKind::k_PositiveRail},
        {"VSSA", NetKind::k_PositiveRail}, {"SDA", NetKind::k_Signal},
        {"LONE", NetKind::k_OnePin},       {"EARTHX", NetKind::k_PositiveRail},
        {"0V", NetKind::k_Ground}};
    int pin = 1;
    for (const auto& [name, kind] : want) {
        std::vector<PinRef> pins{P("U1", std::to_string(pin))};
        if (name != "LONE") {
            pins.push_back(P("X9", std::to_string(pin))); // a second pin, on a part off this sheet
        }
        design.nets.push_back({name, pins});
        ++pin;
    }
    Part elsewhere = MakePart("X9", 12);
    elsewhere.sheet = "other";
    design.parts.push_back(elsewhere);
    // VSSA, EARTHX and 0V are power only by a power_in pin (their names are not on part 1's list).
    SetType(design, P("U1", "7"), PinType::k_PowerIn);
    SetType(design, P("U1", "10"), PinType::k_PowerIn);
    SetType(design, P("U1", "11"), PinType::k_PowerIn);
    SetType(design, P("U1", "2"), PinType::k_PowerIn); // AGND_1
    const SheetRoles roles = FindSheetRoles(design, "");
    for (const auto& [name, kind] : want) {
        const auto found = std::ranges::find(roles.nets, name, &RoleNet::name);
        ASSERT_NE(found, roles.nets.end()) << name;
        EXPECT_EQ(found->kind, kind) << name;
    }
    EXPECT_TRUE(std::ranges::is_sorted(roles.nets, {}, &RoleNet::name));
}

// ---- the group rule, rule by rule ----

// Rule 1: the anchors tied on the most shared signal nets, as a set (no tie-break); one anchor ahead is
// alone. R1 shares A with U1 and U2 (1 each): {U1, U2}. R2 shares A and B with U2 (2) and A with U1 (1):
// {U2}.
TEST(PartRolesTest, RuleOneKeepsATieAsASet)
{
    const Design design{{MakePart("U1", 6), MakePart("U2", 8), MakePart("R1", 2), MakePart("R2", 2)},
                        {{"A", {P("U1", "1"), P("U2", "1"), P("R1", "1"), P("R2", "1")}},
                         {"B", {P("U2", "2"), P("R2", "2")}}},
                        {},
                        {}};
    const SheetRoles roles = FindSheetRoles(design, "");
    EXPECT_EQ(SmallOf(roles, "R1").group, (Refs{"U1", "U2"}));
    EXPECT_EQ(SmallOf(roles, "R1").rule, GroupRule::k_SignalNets);
    EXPECT_EQ(SmallOf(roles, "R2").group, (Refs{"U2"}));
}

// Rule 2 is tried before rule 3: R1 (+3V3 to LEDA) shares LEDA only with the small D1, and sits on a rail, so
// its group is the rail's set {U1, U2} by rule 2, not D1's ({U2} by rule 1, through CTRL). A ground net gives
// no set: C1 (GND, GND2) has no rail, so no group. U2's +3V3 pin is passive: a pin of any type puts an anchor
// in the set (types only say what is a power net).
TEST(PartRolesTest, RuleTwoBeforeRuleThreeAndGroundGivesNoSet)
{
    Design design{
        {MakePart("U1", 6), MakePart("U2", 6), MakePart("R1", 2), MakePart("D1", 2), MakePart("C1", 2)},
        {{"+3V3", {P("U1", "1"), P("U2", "1"), P("R1", "1")}},
         {"LEDA", {P("R1", "2"), P("D1", "1")}},
         {"CTRL", {P("U2", "3"), P("D1", "2")}},
         {"GND", {P("U1", "2"), P("U2", "2"), P("C1", "1")}},
         {"GND2", {P("U1", "3"), P("C1", "2")}}},
        {},
        {}};
    SetType(design, P("U1", "1"), PinType::k_PowerIn);
    SetType(design, P("U1", "3"), PinType::k_PowerIn); // GND2 is power by its pin, ground by its name
    const SheetRoles roles = FindSheetRoles(design, "");
    EXPECT_EQ(SmallOf(roles, "D1").rule, GroupRule::k_SignalNets);
    EXPECT_EQ(SmallOf(roles, "D1").group, (Refs{"U2"}));
    EXPECT_EQ(SmallOf(roles, "R1").rule, GroupRule::k_Rail);
    EXPECT_EQ(SmallOf(roles, "R1").group, (Refs{"U1", "U2"}));
    EXPECT_EQ(SmallOf(roles, "C1").rule, GroupRule::k_None);
    EXPECT_TRUE(SmallOf(roles, "C1").group.empty());
    EXPECT_EQ(SmallOf(roles, "C1").role, PartRole::k_Loose);
    EXPECT_TRUE(SmallOf(roles, "C1").home.empty());
    EXPECT_FALSE(SmallOf(roles, "C1").attachPin.has_value());
}

// Rule 2 with an empty set is no group: R1 sits on +5V, which no anchor has. Rule 3 is one level: R2 shares
// a net only with R1, which has no group, so R2 has none. R3 shares S with R4 (rule 1, {U1}, through T) and
// R10 (rule 1, {U2}, through V): its first mate in natural order is R4, so {U1} (by bytes R10 would come
// first: {U2}). R5 shares X only with R3, whose group is by rule 3: one level, so R5 has none.
TEST(PartRolesTest, RuleThreeTakesTheFirstMateInNaturalOrderOneLevel)
{
    const Design design{{MakePart("U1", 6), MakePart("U2", 6), MakePart("R1", 2), MakePart("R2", 2),
                         MakePart("R3", 2), MakePart("R4", 2), MakePart("R5", 2), MakePart("R10", 2)},
                        {{"+5V", {P("R1", "1"), P("R5", "2")}},
                         {"Q", {P("R1", "2"), P("R2", "1")}},
                         {"S", {P("R3", "1"), P("R4", "1"), P("R10", "1")}},
                         {"T", {P("R4", "2"), P("U1", "1")}},
                         {"V", {P("R10", "2"), P("U2", "1")}},
                         {"X", {P("R3", "2"), P("R5", "1")}}},
                        {},
                        {}};
    const SheetRoles roles = FindSheetRoles(design, "");
    EXPECT_EQ(SmallOf(roles, "R1").rule, GroupRule::k_None);
    EXPECT_EQ(SmallOf(roles, "R2").rule, GroupRule::k_None);
    EXPECT_EQ(SmallOf(roles, "R10").group, (Refs{"U2"}));
    EXPECT_EQ(SmallOf(roles, "R3").rule, GroupRule::k_BehindSmall);
    EXPECT_EQ(SmallOf(roles, "R3").mate, "R4");
    EXPECT_EQ(SmallOf(roles, "R3").group, (Refs{"U1"}));
    EXPECT_EQ(SmallOf(roles, "R3").home, "U1");
    EXPECT_EQ(SmallOf(roles, "R5").rule, GroupRule::k_None); // +5V has no anchor; its mate R3 is rule 3
}

// ---- the home rule ----

// H-a: the set's chip with the fewest pins, before any connector; ties to the lower reference. A set of
// connectors only: the connector with the fewest pins.
TEST(PartRolesTest, SignalHomeIsTheSmallestChipThenAConnector)
{
    const Design design{{MakePart("U1", 20), MakePart("U2", 8), MakePart("U3", 8), MakePart("J1", 2),
                         MakePart("J2", 4), MakePart("J3", 2), MakePart("R1", 2), MakePart("R2", 2),
                         MakePart("R3", 2)},
                        {{"A",
                          {P("U1", "1"), P("U2", "1"), P("J1", "1"),
                           P("R1", "1")}}, // {J1, U1, U2}: U2 (8 < 20; J1 is a connector)
                         {"B", {P("U2", "2"), P("U3", "2"), P("R2", "1")}},  // {U2, U3}: 8 = 8, the lower U2
                         {"C", {P("J2", "1"), P("J3", "1"), P("R3", "1")}}}, // {J2, J3}: J3 (2 < 4)
                        {},
                        {}};
    const SheetRoles roles = FindSheetRoles(design, "");
    EXPECT_EQ(SmallOf(roles, "R1").home, "U2");
    EXPECT_EQ(SmallOf(roles, "R2").home, "U2");
    EXPECT_EQ(SmallOf(roles, "R3").home, "J3");
}

// H-b: dealt per pin on the rail, in natural order. U1 has 1 pin on +3V3 (and 9 on +5V), U2 3 pins on +3V3
// (and 1 on +5V). C1: both 0 parts, 0/1 = 0/3, so the one with more pins on +3V3: U2. C2: U1 0/1 against U2
// 1/3: U1. C10: U1 1/1 against U2 1/3 (1 x 3 = 3 against 1 x 1 = 1): U2. Counting U1's +5V pins (9) instead
// would give C1 to U1; dealing C10 before C2 (bytes) would give C10 U1's.
TEST(PartRolesTest, RailPartsAreDealtPerPinOnTheirOwnRailInNaturalOrder)
{
    std::vector<PinRef> rail5{P("U2", "4")};
    for (int pin = 2; pin <= 10; ++pin) {
        rail5.push_back(P("U1", std::to_string(pin)));
    }
    const Design design{
        {MakePart("U1", 12), MakePart("U2", 6), MakePart("C1", 2), MakePart("C2", 2), MakePart("C10", 2)},
        {{"+3V3",
          {P("U1", "1"), P("U2", "1"), P("U2", "2"), P("U2", "3"), P("C1", "1"), P("C2", "1"),
           P("C10", "1")}},
         {"+5V", rail5},
         {"GND", {P("U1", "12"), P("U2", "6"), P("C1", "2"), P("C2", "2"), P("C10", "2")}}},
        {},
        {}};
    const SheetRoles roles = FindSheetRoles(design, "");
    EXPECT_EQ(SmallOf(roles, "C1").home, "U2");
    EXPECT_EQ(SmallOf(roles, "C2").home, "U1");
    EXPECT_EQ(SmallOf(roles, "C10").home, "U2");
    EXPECT_EQ(SmallOf(roles, "C1").group, (Refs{"U1", "U2"}));
}

// An exact tie per pin goes to more pins on the rail: U1 has 3 pins on +3V3 and 1 part, U2 6 pins and 2 parts
// (1/3 = 2/6: 1 x 6 = 2 x 3). The next part C9 goes to U2 (6 > 3 pins). Before it: C1 to U2 (0/3 = 0/6,
// more pins), C2 to U1 (0/3 against 1/6), C3 to U2 (1/3 against 1/6). The rail parts are C1, C2, C3, C9.
TEST(PartRolesTest, AnExactTiePerPinGoesToMorePinsOnTheRail)
{
    std::vector<PinRef> rail{P("U1", "1"), P("U1", "2"), P("U1", "3")};
    for (int pin = 1; pin <= 6; ++pin) {
        rail.push_back(P("U2", std::to_string(pin)));
    }
    std::vector<PinRef> ground{P("U1", "8"), P("U2", "8")};
    for (const char* cap : {"C1", "C2", "C3", "C9"}) {
        rail.push_back(P(cap, "1"));
        ground.push_back(P(cap, "2"));
    }
    const Design design{{MakePart("U1", 8), MakePart("U2", 8), MakePart("C1", 2), MakePart("C2", 2),
                         MakePart("C3", 2), MakePart("C9", 2)},
                        {{"+3V3", rail}, {"GND", ground}},
                        {},
                        {}};
    const SheetRoles roles = FindSheetRoles(design, "");
    EXPECT_EQ(SmallOf(roles, "C1").home, "U2");
    EXPECT_EQ(SmallOf(roles, "C2").home, "U1");
    EXPECT_EQ(SmallOf(roles, "C3").home, "U2");
    EXPECT_EQ(SmallOf(roles, "C9").home, "U2");
}

// A connector never takes a rail part while a chip of the set has a pin on the rail: J1 has 4 pins on +5V,
// U1 one; both caps go to U1. With J2 alone on +12V, its cap goes to J2.
TEST(PartRolesTest, AConnectorTakesARailPartOnlyWithNoChip)
{
    const Design design{
        {MakePart("U1", 6), MakePart("J1", 6), MakePart("J2", 2), MakePart("C1", 2), MakePart("C2", 2),
         MakePart("C3", 2)},
        {{"+5V",
          {P("U1", "1"), P("J1", "1"), P("J1", "2"), P("J1", "3"), P("J1", "4"), P("C1", "1"), P("C2", "1")}},
         {"+12V", {P("J2", "1"), P("C3", "1")}},
         {"GND", {P("U1", "2"), P("J1", "5"), P("J2", "2"), P("C1", "2"), P("C2", "2"), P("C3", "2")}}},
        {},
        {}};
    const SheetRoles roles = FindSheetRoles(design, "");
    EXPECT_EQ(SmallOf(roles, "C1").group, (Refs{"J1", "U1"}));
    EXPECT_EQ(SmallOf(roles, "C1").home, "U1");
    EXPECT_EQ(SmallOf(roles, "C2").home, "U1");
    EXPECT_EQ(SmallOf(roles, "C3").home, "J2");
}

// A part on two rails is dealt once, with its first rail by name, and counts on both. C1 (+3V3, +5V) is
// dealt on "+3V3" (before "+5V" in bytes): its candidates are the anchors with a +3V3 pin, U1 alone. Then C2
// (+5V, GND) on +5V: U1 has C1 there already (1/1), U2 none (0/1): U2. Dealt twice, C1 would go again on +5V
// (to U2, 0/1 against 1/1); not counted on +5V, C2 would tie and go to U1.
TEST(PartRolesTest, APartOnTwoRailsIsDealtOnceAndCountsOnBoth)
{
    const Design design{{MakePart("U1", 6), MakePart("U2", 6), MakePart("C1", 2), MakePart("C2", 2)},
                        {{"+3V3", {P("U1", "1"), P("C1", "1")}},
                         {"+5V", {P("U1", "2"), P("U2", "2"), P("C1", "2"), P("C2", "1")}},
                         {"GND", {P("U1", "6"), P("U2", "6"), P("C2", "2")}}},
                        {},
                        {}};
    const SheetRoles roles = FindSheetRoles(design, "");
    EXPECT_EQ(SmallOf(roles, "C1").group, (Refs{"U1", "U2"}));
    EXPECT_EQ(SmallOf(roles, "C1").home, "U1");
    EXPECT_EQ(SmallOf(roles, "C1").role, PartRole::k_RailOther); // two rails, no ground
    EXPECT_EQ(SmallOf(roles, "C2").home, "U2");
}

// H-c: a part behind a small part goes where its mate went, never chosen again. R1 (+3V3 to LEDA): dealt to
// U1 (9 pins on +3V3 against U2's 1, both at 0). D1 (LEDA, GND) is behind R1: home U1, although choosing it
// again from the set by H-a would give U2 (8 pins against 20).
TEST(PartRolesTest, APartBehindASmallPartGoesWhereItsMateWent)
{
    std::vector<PinRef> rail{P("U2", "1"), P("R1", "1")};
    for (int pin = 1; pin <= 9; ++pin) {
        rail.push_back(P("U1", std::to_string(pin)));
    }
    const Design design{{MakePart("U1", 20), MakePart("U2", 8), MakePart("R1", 2), MakePart("D1", 2)},
                        {{"+3V3", rail},
                         {"LEDA", {P("R1", "2"), P("D1", "1")}},
                         {"GND", {P("U1", "20"), P("U2", "8"), P("D1", "2")}}},
                        {},
                        {}};
    const SheetRoles roles = FindSheetRoles(design, "");
    EXPECT_EQ(SmallOf(roles, "R1").home, "U1");
    EXPECT_EQ(SmallOf(roles, "D1").home, "U1");
    EXPECT_EQ(SmallOf(roles, "D1").role, PartRole::k_Tap);
    EXPECT_EQ(SmallOf(roles, "D1").attachPin, P("R1", "2")); // the mate's pin on LEDA
    EXPECT_EQ(SmallOf(roles, "D1").upPin, P("D1", "1"));     // the signal pin above ground
}

// ---- roles and pins ----

// Each role. On U1 (6 pins): R1 SIG to +3V3 (a tap, the rail pin up); R2 SIG to GND (a tap, the signal pin
// up); R3 SIG to SIG2 (series); R4 SIG to OUT, a net of one pin (series: a line that leaves the sheet); R5
// SIG to no net (series); R6 both pins on SIG (cluster); Q1 3 pins (cluster); TP1 one pin on SIG (a tap with
// no up pin); C1 +3V3 to GND (decoupling, +3V3 up); C2 GND to -5V (decoupling too: a negative rail is a rail;
// GND up, above the negative rail); C3 +3V3 to +5V (rail other: two rails, no ground; "+3V3" before "+5V" in
// bytes: up).
TEST(PartRolesTest, EveryRoleAndWhichPinIsUp)
{
    const Design design{{MakePart("U1", 6), MakePart("R1", 2), MakePart("R2", 2), MakePart("R3", 2),
                         MakePart("R4", 2), MakePart("R5", 2), MakePart("R6", 2), MakePart("Q1", 3),
                         MakePart("TP1", 1), MakePart("C1", 2), MakePart("C2", 2), MakePart("C3", 2)},
                        {{"SIG",
                          {P("U1", "1"), P("R1", "1"), P("R2", "1"), P("R3", "1"), P("R4", "1"), P("R5", "1"),
                           P("R6", "1"), P("R6", "2"), P("Q1", "1"), P("TP1", "1")}},
                         {"SIG2", {P("U1", "2"), P("R3", "2"), P("Q1", "2")}},
                         {"OUT", {P("R4", "2")}},
                         {"+3V3", {P("U1", "3"), P("R1", "2"), P("C1", "1"), P("C3", "1")}},
                         {"+5V", {P("U1", "4"), P("C3", "2")}},
                         {"-5V", {P("U1", "5"), P("C2", "2")}},
                         {"GND", {P("U1", "6"), P("R2", "2"), P("Q1", "3"), P("C1", "2"), P("C2", "1")}}},
                        {},
                        {}};
    const SheetRoles roles = FindSheetRoles(design, "");
    const std::vector<std::tuple<std::string, PartRole, std::optional<PinRef>>> want{
        {"R1", PartRole::k_Tap, P("R1", "2")},        {"R2", PartRole::k_Tap, P("R2", "1")},
        {"R3", PartRole::k_Series, std::nullopt},     {"R4", PartRole::k_Series, std::nullopt},
        {"R5", PartRole::k_Series, std::nullopt},     {"R6", PartRole::k_Cluster, std::nullopt},
        {"Q1", PartRole::k_Cluster, std::nullopt},    {"TP1", PartRole::k_Tap, std::nullopt},
        {"C1", PartRole::k_Decoupling, P("C1", "1")}, {"C2", PartRole::k_Decoupling, P("C2", "1")},
        {"C3", PartRole::k_RailOther, P("C3", "1")}};
    for (const auto& [refdes, role, up] : want) {
        EXPECT_EQ(SmallOf(roles, refdes).role, role) << refdes;
        EXPECT_EQ(SmallOf(roles, refdes).upPin, up) << refdes;
        EXPECT_EQ(SmallOf(roles, refdes).home, "U1") << refdes;
    }
    EXPECT_EQ(roles.small.size(), want.size());
}

// The attach pin: the home's first pin, in PinRef order (the number's bytes: "10" before "2"), on the nets
// the part shares with it. R1 shares SA (U1.2) and SB (U1.10): U1.10. A rail part: the home's first pin on
// the rail it was dealt on (the lead, 2026-11-22): C1 on +3V3 (U1.3 and U1.20): U1.20 ("20" before "3"). C2
// sits between +3V3 and +5V and is dealt on "+3V3" (before "+5V" in bytes), so it attaches at U1.20 too, not
// at U1.1, U1's +5V pin, although "1" comes before "20".
TEST(PartRolesTest, TheAttachPinIsTheHomesFirstSharedPinByBytes)
{
    const Design design{{MakePart("U1", 20), MakePart("R1", 2), MakePart("C1", 2), MakePart("C2", 2)},
                        {{"SA", {P("U1", "2"), P("R1", "1")}},
                         {"SB", {P("U1", "10"), P("R1", "2")}},
                         {"+3V3", {P("U1", "3"), P("U1", "20"), P("C1", "1"), P("C2", "1")}},
                         {"+5V", {P("U1", "1"), P("C2", "2")}},
                         {"GND", {P("U1", "4"), P("C1", "2")}}},
                        {},
                        {}};
    const SheetRoles roles = FindSheetRoles(design, "");
    EXPECT_EQ(SmallOf(roles, "R1").attachPin, P("U1", "10"));
    EXPECT_EQ(SmallOf(roles, "R1").role, PartRole::k_Series);
    EXPECT_EQ(SmallOf(roles, "C1").attachPin, P("U1", "20"));
    EXPECT_EQ(SmallOf(roles, "C2").attachPin, P("U1", "20"));
}

// Only the parts on the sheet asked for; a net's other pins elsewhere still make it a signal net.
TEST(PartRolesTest, OnlyThePartsOnTheSheet)
{
    Design design{{MakePart("U1", 6), MakePart("R1", 2), MakePart("U9", 6)},
                  {{"A", {P("U1", "1"), P("R1", "1"), P("U9", "1")}}},
                  {{"radio", ""}},
                  {}};
    design.parts[0].sheet = "radio";
    design.parts[1].sheet = "radio";
    const SheetRoles roles = FindSheetRoles(design, "radio");
    EXPECT_EQ(roles.anchors, (Refs{"U1"}));
    EXPECT_EQ(SmallOf(roles, "R1").group, (Refs{"U1"}));
    const ScoredGroups groups = ToScoredGroups(roles);
    EXPECT_EQ(groups.anchors, (Refs{"U1"}));
    ASSERT_EQ(groups.small.size(), 1U);
    EXPECT_EQ(groups.small[0].set, (Refs{"U1"}));
}

// ---- the rp2040 sheet, worked by hand in the plan (T2.7) ----

// The demo's rp2040 sheet: anchors U6 (RP2040), U5 (the flash, 8 pins), J10 (2 pins), J11 (6 pins); 21 small
// parts. U6's pins not on these nets are left out (it keeps 22 pins: still the bigger chip; no answer
// changes).
Design Rp2040()
{
    Part u6 = MakePart("U6", {"1",  "10", "19", "20", "21", "22", "23", "26", "33", "42", "43",
                              "44", "45", "48", "49", "50", "51", "52", "53", "54", "55", "57"});
    Design design{{u6, MakePart("U5", 8), MakePart("J10", 2), MakePart("J11", 6)}, {}, {}, {}};
    for (const char* cap : {"C29", "C30", "C31", "C32", "C33", "C34", "C35", "C36", "C37", "C38",
                            "C39", "C40", "C41", "R34", "R35", "R36", "R37", "R38", "R39", "R40"}) {
        design.parts.push_back(MakePart(cap, 2));
    }
    design.parts.push_back(MakePart("Y1", 4));
    std::vector<PinRef> rail3v3{P("U6", "1"),  P("U6", "10"), P("U6", "22"), P("U6", "33"),
                                P("U6", "42"), P("U6", "43"), P("U6", "44"), P("U6", "48"),
                                P("U6", "49"), P("U5", "8"),  P("J11", "1"), P("C31", "2")};
    for (const char* cap : {"C33", "C34", "C35", "C36", "C37", "C38", "C39"}) {
        rail3v3.push_back(P(cap, "1"));
    }
    for (const char* pull : {"R34", "R35", "R36", "R38", "R39", "R40"}) {
        rail3v3.push_back(P(pull, "1"));
    }
    std::vector<PinRef> ground{P("U6", "19"), P("U6", "57"), P("U5", "4"),  P("J10", "1"),
                               P("J11", "6"), P("C29", "2"), P("C30", "2"), P("C31", "1"),
                               P("C32", "1"), P("Y1", "2"),  P("Y1", "4")};
    for (const char* cap : {"C33", "C34", "C35", "C36", "C37", "C38", "C39", "C40", "C41"}) {
        ground.push_back(P(cap, "2"));
    }
    design.nets = {
        {"+3V3", rail3v3},
        {"GND", ground},
        {"DVDD", {P("U6", "23"), P("U6", "45"), P("U6", "50"), P("C32", "2"), P("C40", "1"), P("C41", "1")}},
        {"XIN", {P("U6", "20"), P("C29", "1"), P("Y1", "1")}},
        {"C30_PAD1", {P("C30", "1"), P("R37", "1"), P("Y1", "3")}},
        {"XOUT", {P("U6", "21"), P("R37", "2")}},
        {"QSPI_CLK", {P("U6", "52"), P("U5", "6"), P("J11", "3"), P("R34", "2")}},
        {"QSPI_SD0", {P("U6", "53"), P("U5", "5"), P("J11", "4"), P("R39", "2")}},
        {"QSPI_SD1", {P("U6", "55"), P("U5", "2"), P("J11", "5"), P("R40", "2")}},
        {"QSPI_SD2", {P("U6", "54"), P("U5", "3"), P("R35", "2")}},
        {"QSPI_SD3", {P("U6", "51"), P("U5", "7"), P("R38", "2")}},
        {"RUN", {P("U6", "26"), P("J10", "2"), P("R36", "2")}},
    };
    // DVDD is power only by its pins (not on part 1's list of names): U6.23 is power_in, U6.45 power_out.
    SetType(design, P("U6", "23"), PinType::k_PowerIn);
    SetType(design, P("U6", "45"), PinType::k_PowerOut);
    return design;
}

// The plan's hand table (T2.7, "The home rule worked by hand on rp2040"): U6 gets 7 of the eight +3V3
// capacitors (C31, C34 to C39) and U5 one (C33); C32, C40, C41 (DVDD) go to U6; C29, Y1, R37 to U6 by rule 1;
// C30 behind R37 to U6; the five QSPI pull-ups to U5 (a chip, 8 pins against U6's many); R36 (RUN, {J10, U6})
// to U6, the only chip.
TEST(PartRolesTest, TheHomeRuleOnRp2040AsWorkedByHand)
{
    const SheetRoles roles = FindSheetRoles(Rp2040(), "");
    EXPECT_EQ(roles.anchors, (Refs{"J10", "J11", "U5", "U6"}));
    ASSERT_EQ(roles.small.size(), 21U);
    const std::vector<std::tuple<std::string, Refs, GroupRule, std::string>> want{
        {"C29", {"U6"}, GroupRule::k_SignalNets, "U6"},
        {"C30", {"U6"}, GroupRule::k_BehindSmall, "U6"},
        {"C31", {"J11", "U5", "U6"}, GroupRule::k_Rail, "U6"},
        {"C32", {"U6"}, GroupRule::k_Rail, "U6"},
        {"C33", {"J11", "U5", "U6"}, GroupRule::k_Rail, "U5"},
        {"C34", {"J11", "U5", "U6"}, GroupRule::k_Rail, "U6"},
        {"C35", {"J11", "U5", "U6"}, GroupRule::k_Rail, "U6"},
        {"C36", {"J11", "U5", "U6"}, GroupRule::k_Rail, "U6"},
        {"C37", {"J11", "U5", "U6"}, GroupRule::k_Rail, "U6"},
        {"C38", {"J11", "U5", "U6"}, GroupRule::k_Rail, "U6"},
        {"C39", {"J11", "U5", "U6"}, GroupRule::k_Rail, "U6"},
        {"C40", {"U6"}, GroupRule::k_Rail, "U6"},
        {"C41", {"U6"}, GroupRule::k_Rail, "U6"},
        {"R34", {"J11", "U5", "U6"}, GroupRule::k_SignalNets, "U5"},
        {"R35", {"U5", "U6"}, GroupRule::k_SignalNets, "U5"},
        {"R36", {"J10", "U6"}, GroupRule::k_SignalNets, "U6"},
        {"R37", {"U6"}, GroupRule::k_SignalNets, "U6"},
        {"R38", {"U5", "U6"}, GroupRule::k_SignalNets, "U5"},
        {"R39", {"J11", "U5", "U6"}, GroupRule::k_SignalNets, "U5"},
        {"R40", {"J11", "U5", "U6"}, GroupRule::k_SignalNets, "U5"},
        {"Y1", {"U6"}, GroupRule::k_SignalNets, "U6"}};
    for (const auto& [refdes, group, rule, home] : want) {
        const SmallPart& small = SmallOf(roles, refdes);
        EXPECT_EQ(small.group, group) << refdes;
        EXPECT_EQ(small.rule, rule) << refdes;
        EXPECT_EQ(small.home, home) << refdes;
    }
    // Roles: every capacitor on a rail and ground decouples; C29 and C30 tap XIN and C30_PAD1 to ground; R37
    // is in series; Y1 (4 pins) a cluster; the pull-ups tap to +3V3, their +3V3 pin up.
    EXPECT_EQ(SmallOf(roles, "C31").role, PartRole::k_Decoupling);
    EXPECT_EQ(SmallOf(roles, "C31").upPin, P("C31", "2"));    // +3V3 above GND
    EXPECT_EQ(SmallOf(roles, "C31").attachPin, P("U6", "1")); // U6's first +3V3 pin by bytes
    EXPECT_EQ(SmallOf(roles, "C33").attachPin, P("U5", "8"));
    EXPECT_EQ(SmallOf(roles, "C32").attachPin, P("U6", "23")); // U6's DVDD pins 23, 45, 50
    EXPECT_EQ(SmallOf(roles, "C29").role, PartRole::k_Tap);
    EXPECT_EQ(SmallOf(roles, "C30").role, PartRole::k_Tap);
    EXPECT_EQ(SmallOf(roles, "C30").attachPin, P("R37", "1"));
    EXPECT_EQ(SmallOf(roles, "R37").role, PartRole::k_Series);
    EXPECT_EQ(SmallOf(roles, "R37").attachPin, P("U6", "21"));
    EXPECT_EQ(SmallOf(roles, "Y1").role, PartRole::k_Cluster);
    EXPECT_EQ(SmallOf(roles, "R34").role, PartRole::k_Tap);
    EXPECT_EQ(SmallOf(roles, "R34").attachPin, P("U5", "6"));
    EXPECT_EQ(SmallOf(roles, "R34").upPin, P("R34", "1"));
    EXPECT_EQ(SmallOf(roles, "R36").attachPin, P("U6", "26"));
}

} // namespace
