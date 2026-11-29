// schematic CheckWiring (M8b2-T5): the checks CheckLayout gains (T2.8, "CheckLayout gains"). Each finding is
// planted once on a small page and must be found, and its clean form must give none. Points are G(column,
// row).

#include "perfboard/schematic/WiringChecks.hpp"

#include "RouterTestSupport.hpp"

#include <algorithm>
#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::G;
using test_support::W;

using Kinds = std::vector<std::string>;

Kinds KindsOf(const SheetWiring& sheet)
{
    Kinds kinds;
    for (const WiringFinding& finding : CheckWiring(sheet)) {
        kinds.push_back(finding.kind);
    }
    kinds.erase(std::unique(kinds.begin(), kinds.end()), kinds.end());
    return kinds;
}

// Pin 1 of `symbol` at `at`, on `net`.
SheetPin Pin(const std::string& symbol, const PointNm at, const std::string& net,
             const SheetPinKind kind = SheetPinKind::k_Part)
{
    return SheetPin{symbol, "1", net, at, kind, true};
}

// Net A: R1.1 at G(10, 10), R2.1 at G(20, 10), one straight wire. Clean.
SheetWiring Joined()
{
    SheetWiring sheet;
    sheet.pins = {Pin("R1", G(10, 10), "A"), Pin("R2", G(20, 10), "A")};
    sheet.wires = {{"A", W(G(10, 10), G(20, 10))}};
    return sheet;
}

// Net A as above with R3.1 at G(15, 14) and a tee at G(15, 10), the wire cut there, its junction. Clean.
SheetWiring Teed()
{
    SheetWiring sheet;
    sheet.pins = {Pin("R1", G(10, 10), "A"), Pin("R2", G(20, 10), "A"), Pin("R3", G(15, 14), "A")};
    sheet.wires = {
        {"A", W(G(10, 10), G(15, 10))}, {"A", W(G(15, 10), G(20, 10))}, {"A", W(G(15, 10), G(15, 14))}};
    sheet.junctions = {{"A", G(15, 10)}};
    return sheet;
}

TEST(WiringChecksTest, CleanPagesHaveNoFinding)
{
    EXPECT_EQ(KindsOf(Joined()), Kinds{});
    EXPECT_EQ(KindsOf(Teed()), Kinds{});
    // A straight crossing of two nets at inner points of both is allowed (and counted by R2, not here).
    SheetWiring crossing = Joined();
    crossing.pins.push_back(Pin("R4", G(15, 5), "B"));
    crossing.pins.push_back(Pin("R5", G(15, 15), "B"));
    crossing.wires.push_back({"B", W(G(15, 5), G(15, 15))});
    EXPECT_EQ(KindsOf(crossing), Kinds{});
}

TEST(WiringChecksTest, TheGridTheAreaAndTheWiresForm)
{
    SheetWiring offGrid = Joined();
    offGrid.labels.push_back({"A", {G(10, 10).xNm + 1, G(10, 10).yNm}});
    EXPECT_TRUE(std::ranges::count(KindsOf(offGrid), "off_grid") == 1);
    SheetWiring outside = Joined();
    outside.pins.push_back(Pin("R9", G(-1, 4), "C"));
    EXPECT_EQ(KindsOf(outside), Kinds{"outside_area"});
    SheetWiring diagonal = Joined();
    diagonal.wires[0] = {"A", W(G(10, 10), G(20, 11))};
    EXPECT_TRUE(std::ranges::count(KindsOf(diagonal), "not_straight") == 1);
    SheetWiring zero = Joined();
    zero.wires.push_back({"A", W(G(10, 10), G(10, 10))});
    EXPECT_TRUE(std::ranges::count(KindsOf(zero), "zero_length") == 1);
}

TEST(WiringChecksTest, AWireOverAnOpenPinsEndTouchesAnotherNet)
{
    SheetWiring sheet = Joined();
    sheet.pins.push_back(Pin("U1", G(15, 10), ""));
    // And KiCad counts 3 exits there (the wire passing, the pin): the junction its load repair would add
    // (K6).
    const std::vector<WiringFinding> findings = CheckWiring(sheet);
    ASSERT_EQ(findings.size(), 2U);
    EXPECT_EQ(findings[0].kind, "junction_missing");
    EXPECT_EQ(findings[1].kind, "touches_other_net");
    EXPECT_EQ(findings[1].nets, (std::vector<std::string>{"(open pin U1.1)", "A"}));
}

TEST(WiringChecksTest, ABendOfAnotherNetOnAWireTouchesIt)
{
    // Net B's wire comes down column 15 and turns right at G(15, 10), on A's wire's inner point.
    SheetWiring sheet = Joined();
    sheet.pins.push_back(Pin("R4", G(15, 5), "B"));
    sheet.pins.push_back(Pin("R5", G(18, 5), "B"));
    sheet.wires.push_back({"B", W(G(15, 5), G(15, 10))});
    sheet.wires.push_back({"B", W(G(15, 10), G(18, 10))});
    const Kinds kinds = KindsOf(sheet);
    EXPECT_TRUE(std::ranges::count(kinds, "touches_other_net") == 1);
    EXPECT_TRUE(std::ranges::count(kinds, "along_other_net") == 1); // B's second wire lies on A's
}

TEST(WiringChecksTest, TwoNetsOneStepAlongEachOther)
{
    // B's wire from G(20, 10) to G(21, 10) would end on A's pin end; so here B lies along A for one step
    // between inner points: A from G(10, 10) to G(20, 10), B from G(14, 10) to G(15, 10) is on it.
    SheetWiring sheet = Joined();
    sheet.pins.push_back(Pin("R4", G(14, 10), "B"));
    sheet.wires.push_back({"B", W(G(14, 10), G(15, 10))});
    EXPECT_TRUE(std::ranges::count(KindsOf(sheet), "along_other_net") == 1);
}

TEST(WiringChecksTest, ConnectionPointsOfTwoNetsAtOnePoint)
{
    SheetWiring sheet = Joined();
    sheet.labels.push_back({"B", G(10, 10)});
    EXPECT_TRUE(std::ranges::count(KindsOf(sheet), "joins_other_net") == 1);
}

TEST(WiringChecksTest, AJunctionWhereAnotherNetsWirePasses)
{
    SheetWiring sheet = Teed();
    sheet.pins.push_back(Pin("R4", G(15, 5), "B"));
    sheet.pins.push_back(Pin("R5", G(15, 8), "B"));
    sheet.wires.push_back({"B", W(G(15, 5), G(15, 8))});
    EXPECT_EQ(KindsOf(sheet), Kinds{});
    sheet.wires.back() = {"B", W(G(15, 5), G(15, 12))}; // now over A's junction and A's wire to R3
    sheet.pins.back().endNm = G(15, 12);
    const Kinds kinds = KindsOf(sheet);
    EXPECT_TRUE(std::ranges::count(kinds, "touches_other_net") == 1);
}

TEST(WiringChecksTest, AWireInAnotherNetsRoom)
{
    SheetWiring sheet = Joined();
    sheet.rooms.push_back({"B", "R4.1", {G(15, 10), G(15, 11), G(15, 12)}});
    EXPECT_EQ(KindsOf(sheet), Kinds{"in_other_room"});
    sheet.rooms[0].net = "A"; // its own room: fine
    EXPECT_EQ(KindsOf(sheet), Kinds{});
    sheet.rooms.push_back({"C", "R5.1", {G(15, 12)}});
    EXPECT_EQ(KindsOf(sheet), Kinds{"rooms_meet"});
}

TEST(WiringChecksTest, OneNetsWiresOverlapOrAreNotMerged)
{
    SheetWiring overlap = Joined();
    overlap.wires.push_back({"A", W(G(12, 10), G(14, 10))});
    EXPECT_TRUE(std::ranges::count(KindsOf(overlap), "own_overlap") == 1);
    // A wire cut where no junction is (2 exits): KiCad's clean-up would merge the two halves.
    SheetWiring cut = Joined();
    cut.wires = {{"A", W(G(10, 10), G(15, 10))}, {"A", W(G(15, 10), G(20, 10))}};
    EXPECT_EQ(KindsOf(cut), Kinds{"not_merged"});
    // Cut at a tee, with its junction: not a fault (Teed).
}

TEST(WiringChecksTest, OneNetsWiresCross)
{
    SheetWiring sheet = Joined();
    sheet.pins.push_back(Pin("R4", G(15, 5), "A"));
    sheet.pins.push_back(Pin("R5", G(15, 15), "A"));
    sheet.wires.push_back({"A", W(G(15, 5), G(15, 15))});
    EXPECT_TRUE(std::ranges::count(KindsOf(sheet), "own_crossing") == 1);
}

TEST(WiringChecksTest, AWireOverItsOwnPinEnd)
{
    SheetWiring sheet = Joined();
    sheet.pins.push_back(Pin("R4", G(15, 10), "A"));
    const Kinds kinds = KindsOf(sheet);
    EXPECT_TRUE(std::ranges::count(kinds, "over_own_pin") == 1);
    EXPECT_TRUE(std::ranges::count(kinds, "junction_missing") == 1);
}

TEST(WiringChecksTest, TwoWiresOnAPartsPinButNotOnAFlagsPin)
{
    // R1.1 at G(10, 10) with two wires (a bend at the pin): one too many. The A13 form of a PWR_FLAG: the
    // stub passes the flag's pin with a junction (two wire ends after the cut): fine.
    SheetWiring bent = Joined();
    bent.pins.push_back(Pin("R3", G(10, 15), "A"));
    bent.wires.push_back({"A", W(G(10, 10), G(10, 15))});
    const Kinds kinds = KindsOf(bent);
    EXPECT_TRUE(std::ranges::count(kinds, "pin_end_joined") == 1);

    SheetWiring flagged;
    flagged.pins = {Pin("U1", G(5, 1), "VCC"), Pin("#FLG1", G(5, 3), "VCC", SheetPinKind::k_PwrFlag),
                    Pin("#PWR1", G(5, 4), "VCC", SheetPinKind::k_PowerSymbol)};
    flagged.wires = {{"VCC", W(G(5, 1), G(5, 3))}, {"VCC", W(G(5, 3), G(5, 4))}};
    flagged.junctions = {{"VCC", G(5, 3)}};
    EXPECT_EQ(KindsOf(flagged), Kinds{});
    flagged.pins[1].kind = SheetPinKind::k_Part; // the same two wires on a part's pin
    EXPECT_EQ(KindsOf(flagged), Kinds{"pin_end_joined"});
}

TEST(WiringChecksTest, AWireEndThatJoinsNothing)
{
    SheetWiring sheet = Joined();
    sheet.wires.push_back({"A", W(G(20, 10), G(20, 14))});
    const Kinds kinds = KindsOf(sheet);
    EXPECT_TRUE(std::ranges::count(kinds, "dangling_end") == 1);
}

TEST(WiringChecksTest, ALabelOnlyWhereExactlyOneWireOfItsNetEnds)
{
    SheetWiring onEnd;
    onEnd.pins = {Pin("R1", G(10, 10), "A")};
    onEnd.wires = {{"A", W(G(10, 10), G(12, 10))}};
    onEnd.labels = {{"A", G(12, 10)}};
    EXPECT_EQ(KindsOf(onEnd), Kinds{});
    SheetWiring onMiddle = Joined();
    onMiddle.labels = {{"A", G(15, 10)}};
    EXPECT_EQ(KindsOf(onMiddle), Kinds{"label_not_on_one_end"});
    SheetWiring onBend;
    onBend.pins = {Pin("R1", G(10, 10), "A"), Pin("R2", G(14, 14), "A")};
    onBend.wires = {{"A", W(G(10, 10), G(14, 10))}, {"A", W(G(14, 10), G(14, 14))}};
    onBend.labels = {{"A", G(14, 10)}};
    EXPECT_EQ(KindsOf(onBend), Kinds{"label_not_on_one_end"});
}

TEST(WiringChecksTest, JunctionsExactlyAtThreeExits)
{
    SheetWiring missing = Teed();
    missing.junctions.clear();
    EXPECT_EQ(KindsOf(missing), Kinds{"junction_missing"});
    // A junction left at a plain bend: 2 exits.
    SheetWiring extra;
    extra.pins = {Pin("R1", G(10, 10), "A"), Pin("R2", G(14, 14), "A")};
    extra.wires = {{"A", W(G(10, 10), G(14, 10))}, {"A", W(G(14, 10), G(14, 14))}};
    extra.junctions = {{"A", G(14, 10)}};
    EXPECT_EQ(KindsOf(extra), Kinds{"junction_extra"});
    // Four ways at one point, with its junction: never drawn.
    SheetWiring four = Teed();
    four.pins.push_back(Pin("R4", G(15, 6), "A"));
    four.wires.push_back({"A", W(G(15, 6), G(15, 10))});
    EXPECT_EQ(KindsOf(four), Kinds{"four_exits"});
}

TEST(WiringChecksTest, BoxesOverlapByH1sTest)
{
    SheetWiring sheet = Joined();
    sheet.boxes.push_back({"label A", "A1", {G(1, 1), G(4, 3)}, std::nullopt, {}});
    sheet.boxes.push_back({"label B", "B1", {G(3, 2), G(6, 4)}, std::nullopt, {}});
    EXPECT_EQ(KindsOf(sheet), Kinds{"box_overlap"});
}

TEST(WiringChecksTest, FindingsNameTheirNetsAndConvertToCheckLayoutsForm)
{
    // A pin with a stub and nothing at the stub's end.
    SheetWiring sheet;
    sheet.pins = {Pin("R1", G(10, 10), "A")};
    sheet.wires = {{"A", W(G(10, 10), G(12, 10))}};
    const std::vector<WiringFinding> findings = CheckWiring(sheet);
    ASSERT_EQ(findings.size(), 1U);
    EXPECT_EQ(findings[0].nets, (std::vector<std::string>{"A"}));
    const std::vector<DrawingProblem> problems = ToDrawingProblems(findings);
    ASSERT_EQ(problems.size(), 1U);
    EXPECT_EQ(problems[0].kind, "dangling_end");
}

TEST(WiringChecksTest, AWireUnderAnotherNetsLabelBox)
{
    // A5: B's label box covers G(14..16, 9..11), on A's wire. On a lane point of A's own room it is A's.
    SheetWiring sheet = Joined();
    sheet.labelBoxes.push_back({"B", {G(14, 9), G(16, 11)}});
    EXPECT_EQ(KindsOf(sheet), Kinds{"in_other_label_box"});
    EXPECT_EQ(CheckWiring(sheet).size(), 1U); // one finding for the wire and the box, not one a grid point
    sheet.rooms.push_back({"A", "R1.1", {G(14, 10), G(15, 10), G(16, 10)}});
    EXPECT_EQ(KindsOf(sheet), Kinds{});
    sheet.labelBoxes.back().net = "A"; // its own label: fine either way
    sheet.rooms.clear();
    EXPECT_EQ(KindsOf(sheet), Kinds{});
}

TEST(WiringChecksTest, ATeeInItsOwnRoom)
{
    // Rule 8: the tee G(15, 10) of Teed() lying in R1's room (a tee on a stub, or a second wire meeting the
    // wire under R1's label), or in R3's room (its stub runs up to the tee).
    SheetWiring onR1 = Teed();
    onR1.rooms.push_back({"A", "R1.1", {G(10, 10), G(11, 10), G(12, 10), G(13, 10), G(14, 10), G(15, 10)}});
    EXPECT_EQ(KindsOf(onR1), Kinds{"tee_in_room"});
    SheetWiring onR3 = Teed();
    onR3.rooms.push_back({"A", "R3.1", {G(15, 14), G(15, 13), G(15, 12), G(15, 11), G(15, 10)}});
    EXPECT_EQ(KindsOf(onR3), Kinds{"tee_in_room"});
    SheetWiring short3 = Teed();
    short3.rooms.push_back({"A", "R3.1", {G(15, 14), G(15, 13), G(15, 12), G(15, 11)}});
    EXPECT_EQ(KindsOf(short3), Kinds{});
}

// T2.11 rule 5e (M8b2-T8f): net A's label left R1.1's end and stands on a stub teed off A's lane at G(13,
// 10), two rows up, with a junction; R1.1's room holds the whole lane. That one tee is allowed, as the rule
// says, and nothing more: not with a label still in the room, not a second tee, not one whose wire aside goes
// to a pin (a tap), not one whose label there is another pin's, not one with no junction.
SheetWiring TeedOffForItsLabel()
{
    SheetWiring sheet;
    sheet.pins = {Pin("R1", G(10, 10), "A"), Pin("R2", G(20, 10), "A")};
    sheet.wires = {
        {"A", W(G(10, 10), G(13, 10))}, {"A", W(G(13, 10), G(20, 10))}, {"A", W(G(13, 10), G(13, 8))}};
    sheet.junctions = {{"A", G(13, 10)}};
    sheet.labels = {{"A", G(13, 8), "R1.1"}};
    sheet.rooms.push_back({"A", "R1.1", {G(10, 10), G(11, 10), G(12, 10), G(13, 10), G(14, 10), G(15, 10)}});
    return sheet;
}

TEST(WiringChecksTest, ALabelTeedOffItsLaneIsTheOneTeeARoomMayHold)
{
    EXPECT_EQ(KindsOf(TeedOffForItsLabel()), Kinds{}) << "rule 5e's tee";
    SheetWiring labelInRoom = TeedOffForItsLabel();
    labelInRoom.labels.push_back({"A", G(10, 10), "R1.1"});
    EXPECT_EQ(KindsOf(labelInRoom), Kinds{"tee_in_room"}) << "the room still holds a label";
    SheetWiring twoTees = TeedOffForItsLabel();
    twoTees.wires = {{"A", W(G(10, 10), G(13, 10))},
                     {"A", W(G(13, 10), G(15, 10))},
                     {"A", W(G(15, 10), G(20, 10))},
                     {"A", W(G(13, 10), G(13, 8))},
                     {"A", W(G(15, 10), G(15, 12))}};
    twoTees.junctions.push_back({"A", G(15, 10)});
    twoTees.labels.push_back({"A", G(15, 12), "R2.1"});
    EXPECT_EQ(KindsOf(twoTees), Kinds{"tee_in_room"}) << "a second tee";
    SheetWiring tap = TeedOffForItsLabel();
    tap.labels.clear();
    tap.pins.push_back(Pin("R3", G(13, 8), "A"));
    EXPECT_EQ(KindsOf(tap), Kinds{"tee_in_room"}) << "its wire aside goes to a pin";
    SheetWiring otherPins = TeedOffForItsLabel();
    otherPins.labels.front().pin = "R2.1";
    EXPECT_EQ(KindsOf(otherPins), Kinds{"tee_in_room"}) << "the label at the stub's end is another pin's";
    SheetWiring noJunction = TeedOffForItsLabel();
    noJunction.junctions.clear();
    EXPECT_EQ(KindsOf(noJunction), (Kinds{"junction_missing", "tee_in_room"}));
}

// M8b2-T7 (T2.11 rule 5, T2.5 rule 9): a finding says which labels and rooms it is about, so the step-by-step
// drawing tells a name too long for its room from its own fault. A wire in a room or under a label box is
// about that room or label; a wire that touches or joins another net is about none.
TEST(WiringChecksTest, FindingsSayWhichLabelOrRoomTheyAreAbout)
{
    const auto labelsOf = [](const SheetWiring& sheet, const std::string& kind) {
        std::vector<FindingLabel> labels;
        for (const WiringFinding& finding : CheckWiring(sheet)) {
            if (finding.kind == kind) {
                labels.insert(labels.end(), finding.labels.begin(), finding.labels.end());
            }
        }
        return labels;
    };
    SheetWiring room = Joined();
    room.rooms.push_back({"B", "R4.1", {G(15, 10), G(15, 11), G(15, 12)}});
    EXPECT_EQ(labelsOf(room, "in_other_room"), (std::vector<FindingLabel>{{"B", "R4.1"}}));
    room.rooms.push_back({"C", "R5.1", {G(15, 12)}});
    EXPECT_EQ(labelsOf(room, "rooms_meet"), (std::vector<FindingLabel>{{"B", "R4.1"}, {"C", "R5.1"}}));
    SheetWiring tee = Teed(); // M8b2-T8e: a tee in a room is about that room
    tee.rooms.push_back({"A", "R3.1", {G(15, 14), G(15, 13), G(15, 12), G(15, 11), G(15, 10)}});
    EXPECT_EQ(labelsOf(tee, "tee_in_room"), (std::vector<FindingLabel>{{"A", "R3.1"}}));
    SheetWiring box = Joined();
    box.labelBoxes.push_back({"B", {G(14, 9), G(16, 11)}, "R7.2"});
    EXPECT_EQ(labelsOf(box, "in_other_label_box"), (std::vector<FindingLabel>{{"B", "R7.2"}}));
    SheetWiring boxes = Joined();
    boxes.boxes.push_back({"label A", "A1", {G(1, 1), G(4, 3)}, G(1, 1), {}, "A", "R1.1"});
    boxes.boxes.push_back({"symbol U1", "U1", {G(3, 2), G(6, 4)}, std::nullopt, {}});
    EXPECT_EQ(labelsOf(boxes, "box_overlap"), (std::vector<FindingLabel>{{"A", "R1.1"}}));
    SheetWiring touches = Joined();
    touches.pins.push_back(Pin("U1", G(15, 10), ""));
    for (const WiringFinding& finding : CheckWiring(touches)) {
        EXPECT_TRUE(finding.labels.empty()) << finding.kind;
    }
}

} // namespace
