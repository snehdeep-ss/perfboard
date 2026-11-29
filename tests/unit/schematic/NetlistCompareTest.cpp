// schematic NetlistCompare (M8b-T2): each kind of finding on the three resistors and a chip, several at once,
// the order of findings whatever the order of the input, the layout spike's two real mistakes, and agreement
// with the atopile spike's cmpnet.py.

#include "perfboard/schematic/NetlistCompare.hpp"

#include "SchematicTestSupport.hpp"

#include <algorithm>
#include <cstddef>
#include <gtest/gtest.h>
#include <iterator>
#include <set>
#include <string>
#include <vector>

namespace {

using perfboard::schematic::CompareNetlists;
using perfboard::schematic::Design;
using perfboard::schematic::MakeNetlist;
using perfboard::schematic::Net;
using perfboard::schematic::Netlist;
using perfboard::schematic::NetlistDiff;
using perfboard::schematic::NetlistFindingKind;
using perfboard::schematic::NetlistNet;
using perfboard::schematic::NetPart;
using perfboard::schematic::Part;
using perfboard::schematic::PinRef;
using perfboard::schematic::PinType;
using perfboard::schematic::test_support::P;
using perfboard::schematic::test_support::Resistor;
using perfboard::schematic::test_support::ThreeResistorsAndAChip;
using perfboard::schematic::test_support::WithNets;

const Netlist& Intended()
{
    static const Netlist intended = MakeNetlist(ThreeResistorsAndAChip());
    return intended;
}

std::vector<NetlistFindingKind> KindsOf(const NetlistDiff& diff)
{
    std::vector<NetlistFindingKind> kinds;
    kinds.reserve(diff.findings.size());
    for (const auto& finding : diff.findings) {
        kinds.push_back(finding.kind);
    }
    return kinds;
}

TEST(NetlistCompareTest, EqualNetlistsHaveNoFinding)
{
    const NetlistDiff diff = CompareNetlists(Intended(), Intended());
    EXPECT_TRUE(diff.IsEqual()) << diff.ToText();
}

TEST(NetlistCompareTest, MissingPin)
{
    // The drawing has no U1 at all: its pins are on no net and in no part.
    Design drawnDesign = ThreeResistorsAndAChip();
    drawnDesign.parts.pop_back();
    drawnDesign.nets = {{"VCC", {P("R1", "1")}},
                        {"OUT", {P("R1", "2"), P("R2", "1")}},
                        {"IN", {P("R2", "2"), P("R3", "1")}},
                        {"GND", {P("R3", "2")}}};
    const NetlistDiff diff = CompareNetlists(Intended(), MakeNetlist(drawnDesign));
    ASSERT_EQ(diff.findings.size(), 4U) << diff.ToText();
    EXPECT_EQ(diff.findings[0].kind, NetlistFindingKind::k_MissingPin);
    EXPECT_EQ(diff.findings[0].ToText(), "net VCC: pin U1.1 is missing from the drawing");
    EXPECT_EQ(diff.findings[3].ToText(), "net GND: pin U1.4 is missing from the drawing");
}

TEST(NetlistCompareTest, ExtraPin)
{
    Design drawnDesign = ThreeResistorsAndAChip();
    drawnDesign.parts.push_back(Resistor("R9"));
    drawnDesign.nets[3].pins.push_back(P("R9", "1"));
    const NetlistDiff diff = CompareNetlists(Intended(), MakeNetlist(drawnDesign));
    ASSERT_EQ(diff.findings.size(), 2U) << diff.ToText();
    EXPECT_EQ(diff.findings[0].ToText(),
              "drawn net GND: pin R9.1 is in the drawing but in no net of the design");
    EXPECT_EQ(diff.findings[1].ToText(),
              "drawn net unnamed: pin R9.2 is in the drawing but in no net of the design");
}

TEST(NetlistCompareTest, SplitNet)
{
    const Netlist drawn =
        WithNets(ThreeResistorsAndAChip(), {{"VCC", {P("R1", "1"), P("U1", "1")}},
                                            {"OUT", {P("R1", "2"), P("U1", "2")}},
                                            {"Net-(R2-Pad1)", {P("R2", "1")}},
                                            {"IN", {P("R2", "2"), P("R3", "1"), P("U1", "3")}},
                                            {"GND", {P("R3", "2"), P("U1", "4")}}});
    const NetlistDiff diff = CompareNetlists(Intended(), drawn);
    ASSERT_EQ(KindsOf(diff), std::vector{NetlistFindingKind::k_SplitNet}) << diff.ToText();
    EXPECT_EQ(diff.findings[0].ToText(),
              "net OUT is split in two in the drawing: OUT (R1.2, U1.2), Net-(R2-Pad1) (R2.1)");
    EXPECT_EQ(diff.findings[0].intended,
              (std::vector<NetPart>{{"OUT", {P("R1", "2"), P("R2", "1"), P("U1", "2")}}}));
}

TEST(NetlistCompareTest, ShortCountsALonePinAsItsOwnNet)
{
    // R3.2 is meant to be alone (its net removed from the design); the drawing puts it on GND.
    Design intendedDesign = ThreeResistorsAndAChip();
    intendedDesign.nets[3].pins = {P("U1", "4")};
    const Netlist drawn = MakeNetlist(ThreeResistorsAndAChip());
    const NetlistDiff diff = CompareNetlists(MakeNetlist(intendedDesign), drawn);
    ASSERT_EQ(KindsOf(diff), std::vector{NetlistFindingKind::k_Short}) << diff.ToText();
    EXPECT_EQ(diff.findings[0].ToText(),
              "drawn net GND shorts two nets of the design together: unnamed (R3.2), GND (U1.4)");
}

// A pin on two drawn nets joins them: the drawing shorts GND to VCC at U1.4.
TEST(NetlistCompareTest, APinOnTwoDrawnNetsIsAShort)
{
    Part chip = perfboard::schematic::test_support::Chip();
    chip.pins = {{"4", "GND", PinType::k_PowerIn}, {"8", "VCC", PinType::k_PowerIn}};
    const Design intendedDesign{
        {Resistor("C1"), Resistor("C2"), chip},
        {{"GND", {P("C1", "2"), P("U1", "4")}}, {"VCC", {P("C2", "1"), P("U1", "8")}}},
        {},
        {}};
    Design drawnDesign = intendedDesign;
    drawnDesign.nets[1].pins = {P("C2", "1"), P("U1", "4"), P("U1", "8")};
    const NetlistDiff diff = CompareNetlists(MakeNetlist(intendedDesign), MakeNetlist(drawnDesign));
    ASSERT_EQ(KindsOf(diff), std::vector{NetlistFindingKind::k_Short}) << diff.ToText();
    EXPECT_EQ(diff.findings[0].ToText(), "drawn net GND (also VCC) shorts two nets of the design together: "
                                         "GND (C1.2, U1.4), VCC (C2.1, U1.8)");
}

TEST(NetlistCompareTest, NoConnectMarkedOnOneSideOnly)
{
    Design intendedDesign = ThreeResistorsAndAChip();
    intendedDesign.nets.pop_back(); // R3.2 and U1.4 alone
    intendedDesign.noConnectPins = {P("U1", "4")};
    Design drawnDesign = intendedDesign;
    drawnDesign.noConnectPins = {P("R3", "2")};
    const NetlistDiff diff = CompareNetlists(MakeNetlist(intendedDesign), MakeNetlist(drawnDesign));
    ASSERT_EQ(KindsOf(diff),
              (std::vector{NetlistFindingKind::k_NoConnectDiffers, NetlistFindingKind::k_NoConnectDiffers}))
        << diff.ToText();
    EXPECT_EQ(diff.ToText(), "pin R3.2 is marked no-connect in the drawing but not in the design\n"
                             "pin U1.4 is marked no-connect in the design but not in the drawing\n");
    EXPECT_TRUE(CompareNetlists(MakeNetlist(intendedDesign), MakeNetlist(intendedDesign)).IsEqual());
}

TEST(NetlistCompareTest, NetNameDiffers)
{
    Design drawnDesign = ThreeResistorsAndAChip();
    drawnDesign.nets[0].name = "/VCC";
    const NetlistDiff diff = CompareNetlists(Intended(), MakeNetlist(drawnDesign));
    ASSERT_EQ(KindsOf(diff), std::vector{NetlistFindingKind::k_NetNameDiffers}) << diff.ToText();
    EXPECT_EQ(diff.findings[0].ToText(), "net VCC is drawn with the name /VCC (R1.1, U1.1)");
}

// T2.10 rule 3 (Q97 a): the name KiCad gives a net drawn with local labels is accepted for that net only, and
// only in its exact text.
TEST(NetlistCompareTest, ALocalLabelNameIsAcceptedForItsOwnNetOnly)
{
    Design intendedDesign = ThreeResistorsAndAChip();
    intendedDesign.nets[0].name = "A";
    intendedDesign.nets[1].name = "B";
    const Netlist intended = MakeNetlist(intendedDesign);
    const perfboard::schematic::LocalNetNames localNames = {{"A", "/s/A"}};
    const auto drawnWith = [&intendedDesign](std::size_t net, const std::string& name) {
        Design drawnDesign = intendedDesign;
        drawnDesign.nets[net].name = name;
        return MakeNetlist(drawnDesign);
    };

    const NetlistDiff own = CompareNetlists(intended, drawnWith(0, "/s/A"), localNames);
    EXPECT_TRUE(own.IsEqual()) << own.ToText();

    const NetlistDiff other = CompareNetlists(intended, drawnWith(1, "/s/B"), localNames);
    ASSERT_EQ(KindsOf(other), std::vector{NetlistFindingKind::k_NetNameDiffers}) << other.ToText();
    EXPECT_EQ(other.findings[0].ToText(), "net B is drawn with the name /s/B (R1.2, R2.1, U1.2)");

    const NetlistDiff otherSheet = CompareNetlists(intended, drawnWith(0, "/t/A"), localNames);
    ASSERT_EQ(KindsOf(otherSheet), std::vector{NetlistFindingKind::k_NetNameDiffers}) << otherSheet.ToText();
    EXPECT_EQ(otherSheet.findings[0].ToText(), "net A is drawn with the name /t/A (R1.1, U1.1)");
}

TEST(NetlistCompareTest, AnUnnamedIntendedNetMatchesAnyName)
{
    Design intendedDesign = ThreeResistorsAndAChip();
    intendedDesign.nets[2].name.clear();
    Design drawnDesign = ThreeResistorsAndAChip();
    drawnDesign.nets[2].name = "Net-(R2-Pad2)";
    EXPECT_TRUE(CompareNetlists(MakeNetlist(intendedDesign), MakeNetlist(drawnDesign)).IsEqual());
}

TEST(NetlistCompareTest, SeveralKindsAtOnceSortedByKindThenFirstPin)
{
    // Four kinds: U1.1 missing (the drawn chip lacks it), R9 extra, OUT split (R2.1 apart), GND shorted to
    // IN.
    Design drawnDesign = ThreeResistorsAndAChip();
    drawnDesign.parts[3].pins.erase(drawnDesign.parts[3].pins.begin());
    drawnDesign.parts.push_back(Resistor("R9"));
    drawnDesign.nets = {{"+5V", {P("R1", "1")}},
                        {"OUT", {P("R1", "2"), P("U1", "2")}},
                        {"Net-(R2-Pad1)", {P("R2", "1"), P("R9", "1")}},
                        {"IN", {P("R2", "2"), P("R3", "1"), P("U1", "3"), P("R3", "2"), P("U1", "4")}}};
    const NetlistDiff diff = CompareNetlists(Intended(), MakeNetlist(drawnDesign));
    const std::vector<NetlistFindingKind> expected = {
        NetlistFindingKind::k_MissingPin, NetlistFindingKind::k_ExtraPin, NetlistFindingKind::k_ExtraPin,
        NetlistFindingKind::k_SplitNet,   NetlistFindingKind::k_Short,
    };
    ASSERT_EQ(KindsOf(diff), expected) << diff.ToText();
    EXPECT_EQ(diff.ToText(),
              "net VCC: pin U1.1 is missing from the drawing\n"
              "drawn net Net-(R2-Pad1): pin R9.1 is in the drawing but in no net of the design\n"
              "drawn net unnamed: pin R9.2 is in the drawing but in no net of the design\n"
              "net OUT is split in two in the drawing: OUT (R1.2, U1.2), Net-(R2-Pad1) (R2.1)\n"
              "drawn net IN shorts two nets of the design together: IN (R2.2, R3.1, U1.3), "
              "GND (R3.2, U1.4)\n");
}

TEST(NetlistCompareTest, OrderOfPartsAndNetsDoesNotChangeTheFindings)
{
    Design drawnDesign = ThreeResistorsAndAChip();
    drawnDesign.nets[1].pins.pop_back();              // U1.2 leaves OUT
    drawnDesign.nets[3].pins.push_back(P("U1", "2")); // and joins GND
    Design reversedIntended = ThreeResistorsAndAChip();
    std::ranges::reverse(reversedIntended.parts);
    std::ranges::reverse(reversedIntended.nets);
    for (Net& net : reversedIntended.nets) {
        std::ranges::reverse(net.pins);
    }
    Design reversedDrawn = drawnDesign;
    std::ranges::reverse(reversedDrawn.parts);
    std::ranges::reverse(reversedDrawn.nets);
    const NetlistDiff diff = CompareNetlists(Intended(), MakeNetlist(drawnDesign));
    const NetlistDiff reversed = CompareNetlists(MakeNetlist(reversedIntended), MakeNetlist(reversedDrawn));
    EXPECT_FALSE(diff.IsEqual());
    EXPECT_EQ(diff.findings, reversed.findings);
    EXPECT_EQ(diff.ToText(), reversed.ToText());
}

// The layout spike's first mistake (docs/research/schematic-layout-spike.md): a small part wired straight to
// a chip pin, with no label, so the net does not go on to its other parts.
TEST(NetlistCompareTest, LayoutSpikeANetThatGoesOnWithNoLabelIsSplit)
{
    const Netlist drawn =
        WithNets(ThreeResistorsAndAChip(), {{"VCC", {P("R1", "1"), P("U1", "1")}},
                                            {"Net-(R1-Pad2)", {P("R1", "2"), P("U1", "2")}},
                                            {"/OUT", {P("R2", "1")}},
                                            {"IN", {P("R2", "2"), P("R3", "1"), P("U1", "3")}},
                                            {"GND", {P("R3", "2"), P("U1", "4")}}});
    const NetlistDiff diff = CompareNetlists(Intended(), drawn);
    ASSERT_EQ(KindsOf(diff), std::vector{NetlistFindingKind::k_SplitNet}) << diff.ToText();
    EXPECT_EQ(diff.findings[0].ToText(),
              "net OUT is split in two in the drawing: Net-(R1-Pad2) (R1.2, U1.2), /OUT (R2.1)");
}

// The layout spike's second mistake: a ground symbol landed on another net's wire and shorted U56.24 to
// ground.
TEST(NetlistCompareTest, LayoutSpikeAGroundSymbolOnAnotherNetsWireIsAShort)
{
    const Netlist drawn =
        WithNets(ThreeResistorsAndAChip(),
                 {{"VCC", {P("R1", "1"), P("U1", "1")}},
                  {"OUT", {P("R1", "2"), P("R2", "1"), P("U1", "2")}},
                  {"GND", {P("R2", "2"), P("R3", "1"), P("U1", "3"), P("R3", "2"), P("U1", "4")}}});
    const NetlistDiff diff = CompareNetlists(Intended(), drawn);
    ASSERT_EQ(KindsOf(diff), std::vector{NetlistFindingKind::k_Short}) << diff.ToText();
    EXPECT_EQ(diff.findings[0].ToText(), "drawn net GND shorts two nets of the design together: "
                                         "IN (R2.2, R3.1, U1.3), GND (R3.2, U1.4)");
}

// cmpnet.py (docs/research/atopile-spike/): each net as the set of REF.pad with 2 or more members, names
// ignored.
std::set<std::set<PinRef>> CmpnetGroups(const Netlist& netlist)
{
    std::set<std::set<PinRef>> groups;
    for (const NetlistNet& net : netlist.nets) {
        if (net.pins.size() > 1) {
            groups.emplace(net.pins.begin(), net.pins.end());
        }
    }
    return groups;
}

std::vector<std::set<PinRef>> OnlyIn(const std::set<std::set<PinRef>>& a, const std::set<std::set<PinRef>>& b)
{
    std::vector<std::set<PinRef>> only;
    std::ranges::set_difference(a, b, std::back_inserter(only));
    return only;
}

TEST(NetlistCompareTest, AgreesWithTheAtopileSpikesCmpnet)
{
    // A split (OUT loses R2.1) and a short (VCC joins GND): cmpnet sees OUT, VCC and GND "only in reference",
    // and {R1.2, U1.2} and the joined rail "only in generated".
    const Netlist drawn = WithNets(ThreeResistorsAndAChip(),
                                   {{"OUT", {P("R1", "2"), P("U1", "2")}},
                                    {"IN", {P("R2", "2"), P("R3", "1"), P("U1", "3")}},
                                    {"GND", {P("R1", "1"), P("U1", "1"), P("R3", "2"), P("U1", "4")}}});
    const auto onlyInReference = OnlyIn(CmpnetGroups(Intended()), CmpnetGroups(drawn));
    const auto onlyInGenerated = OnlyIn(CmpnetGroups(drawn), CmpnetGroups(Intended()));
    ASSERT_EQ(onlyInReference.size(), 3U);
    ASSERT_EQ(onlyInGenerated.size(), 2U);

    const NetlistDiff diff = CompareNetlists(Intended(), drawn);
    ASSERT_EQ(KindsOf(diff), (std::vector{NetlistFindingKind::k_SplitNet, NetlistFindingKind::k_Short}))
        << diff.ToText();
    // Every set cmpnet reports is touched by a finding, and every finding by a set cmpnet reports.
    const auto touches = [&](const std::set<PinRef>& group) {
        return std::ranges::any_of(diff.findings, [&](const auto& finding) {
            return std::ranges::any_of(finding.pins, [&](const PinRef& pin) { return group.contains(pin); });
        });
    };
    EXPECT_TRUE(std::ranges::all_of(onlyInReference, touches));
    EXPECT_TRUE(std::ranges::all_of(onlyInGenerated, touches));
    // And equal netlists: cmpnet finds nothing only on one side, and the compare is equal.
    EXPECT_TRUE(OnlyIn(CmpnetGroups(Intended()), CmpnetGroups(Intended())).empty());
    EXPECT_TRUE(CompareNetlists(Intended(), Intended()).IsEqual());
}

TEST(NetlistCompareTest, KindNamesAreStable)
{
    EXPECT_EQ(ToString(NetlistFindingKind::k_MissingPin), "missing_pin");
    EXPECT_EQ(ToString(NetlistFindingKind::k_ExtraPin), "extra_pin");
    EXPECT_EQ(ToString(NetlistFindingKind::k_SplitNet), "split_net");
    EXPECT_EQ(ToString(NetlistFindingKind::k_Short), "short");
    EXPECT_EQ(ToString(NetlistFindingKind::k_NetNameDiffers), "net_name_differs");
    EXPECT_EQ(ToString(NetlistFindingKind::k_NoConnectDiffers), "no_connect_differs");
}

} // namespace
