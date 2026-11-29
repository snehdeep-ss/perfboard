// The wiring's labels and its put-back on hand-made nets (M8b2-T6a-2; the lead's rules: T2.9b W5, W6 and W7
// of docs/plan/milestones/M8b2-readable-drawing.md): a page of pins with their rooms, made by hand, the net's
// pieces planned by PlanNets, and the router's answer written out by hand, so each case says exactly which
// joins were drawn and where their wires run. Every answer is worked out from the rules before the code ran.
// Points are G(column, row) of the page's area; every room is 8 steps, every small part's stub 2.

#include "RouterTestSupport.hpp"
#include "perfboard/schematic/TidyWiring.hpp"

#include <algorithm>
#include <cstdint>
#include <gtest/gtest.h>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using namespace perfboard::schematic::tidy_detail; // NOLINT(google-build-using-namespace): the same
using test_support::G;
using test_support::W;

using Wires = std::vector<WireNm>;

struct PinSpec
{
    std::string refdes;
    std::string pin;
    PointNm atNm;
    Direction outward = Direction::k_Right;
    // A5's stagger: the pin's label sits this many steps out on its stub's end (k_stubSteps: not staggered).
    std::int32_t labelSteps = k_stubSteps;
};

// One net's pins on a made-up page, each a lone piece in the given order. A part whose reference starts with
// U is an anchor of 8 pins; every other part is a small part of 2 pins.
class HandNet
{
public:
    // `blockOf`: each part's block by its place (PageDrawing::blockOf, W3); none: every part in no block.
    HandNet(const std::string& net, const std::vector<PinSpec>& pins,
            const std::map<std::string, std::int32_t>& blockOf = {})
    {
        m_page.blockOf = blockOf;
        for (const PinSpec& spec : pins) {
            AddPart(spec.refdes);
            if (spec.refdes.starts_with('U')) {
                m_roles.anchors.push_back(spec.refdes);
            }
            PinPlace pin;
            pin.pin = PinRef{spec.refdes, spec.pin};
            pin.atNm = spec.atNm;
            pin.outward = spec.outward;
            pin.net = net;
            pin.kind = PinKind::k_Room;
            pin.roomSteps = k_labelRoomSteps;
            pin.labelSteps = spec.labelSteps;
            pin.isStaggered = spec.labelSteps != k_stubSteps;
            m_facts.netOf.emplace(pin.pin, net);
            PartDrawing& part = m_page.parts.emplace_back();
            part.refdes = spec.refdes;
            part.pins.push_back(pin);
        }
        for (const PartDrawing& part : m_page.parts) {
            m_pieces[net].push_back(DrawnPiece{{&part.pins.front()}, nullptr});
        }
        m_inputs.sheet = "s";
        m_inputs.design = &m_design;
        m_inputs.facts = &m_facts;
        m_inputs.roles = &m_roles;
        for (const Part& part : m_design.parts) {
            m_inputs.parts.emplace(part.refdes, &part);
        }
        m_nets = PlanNets(m_inputs, m_page, m_pieces, {});
    }
    HandNet(const HandNet&) = delete;
    HandNet& operator=(const HandNet&) = delete;
    HandNet(HandNet&&) = delete;
    HandNet& operator=(HandNet&&) = delete;
    ~HandNet() = default;

    [[nodiscard]] const NetToRoute& Net() const { return m_nets.toRoute.at(0); }

    // T2.11 T7 rule 5 (B895): `pin`'s label was tried as a piece's carrier and did not fit.
    void MarkTried(const PinRef& pin) { m_nets.pieces.at(Net().name).notCarriers.insert(pin); }

    // The router's answer: `joins[i]` is the attempt of piece i + 1: the piece it reached and its wires, or
    // none when the join failed (too long).
    [[nodiscard]] NetDrawing
    Draw(const std::vector<std::optional<std::pair<std::int32_t, Wires>>>& joins) const
    {
        RoutedNet routed;
        routed.name = Net().name;
        for (std::size_t index = 0; index < joins.size(); ++index) {
            JoinAttempt attempt;
            attempt.piece = static_cast<std::int32_t>(index + 1);
            if (const auto& join = joins[index]; join.has_value()) {
                attempt.joinedTo = join->first;
                attempt.wires = join->second;
            } else {
                attempt.failure = RouteFailure::k_TooLong;
            }
            routed.attempts.push_back(attempt);
        }
        return DrawRoutedNet(m_inputs, m_page, Net(), routed, m_nets.pieces.at(Net().name));
    }

private:
    void AddPart(const std::string& refdes)
    {
        Part part;
        part.refdes = refdes;
        const int pins = refdes.starts_with('U') ? 8 : 2;
        for (int number = 1; number <= pins; ++number) {
            part.pins.push_back(Pin{std::to_string(number), "", PinType::k_Passive});
        }
        m_design.parts.push_back(std::move(part));
    }

    Design m_design;
    NetFacts m_facts;
    SheetRoles m_roles;
    SheetInputs m_inputs;
    PageDrawing m_page;
    PagePieces m_pieces;
    SheetNets m_nets;
};

std::vector<DrawnItem> OfKind(const NetDrawing& drawing, const DrawnKind kind)
{
    std::vector<DrawnItem> items;
    for (const DrawnItem& item : drawing.items) {
        if (item.kind == kind) {
            items.push_back(item);
        }
    }
    return items;
}

// Each label as (its pin, its point).
std::vector<std::pair<std::string, PointNm>> Labels(const NetDrawing& drawing)
{
    std::vector<std::pair<std::string, PointNm>> labels;
    for (const DrawnItem& item : drawing.items) {
        if (item.kind == DrawnKind::k_LocalLabel || item.kind == DrawnKind::k_GlobalLabel) {
            labels.emplace_back(item.owner + "." + item.pin, item.aNm);
        }
    }
    return labels;
}

Wires WiresOf(const NetDrawing& drawing)
{
    const std::vector<DrawnItem> items = OfKind(drawing, DrawnKind::k_Wire);
    Wires wires;
    wires.reserve(items.size());
    for (const DrawnItem& item : items) {
        wires.push_back({item.aNm, item.bNm});
    }
    return wires;
}

// U1.2, an anchor pin, facing R1.1 across 20 steps: R1 searches from its stub's end G(68, 20) to U1's room
// end G(58, 20), straight.
PinSpec U1Pin()
{
    return {"U1", "2", G(50, 20), Direction::k_Right};
}
PinSpec R1Facing()
{
    return {"R1", "1", G(70, 20), Direction::k_Left};
}
std::pair<std::int32_t, Wires> R1ToU1()
{
    return {0, {W(G(68, 20), G(58, 20))}};
}

TEST(TidyWiringLabelsTest, AJoinedPieceHasOneLabelOnTheLaneAtItsLabelPin)
{
    // W5 point 1: U1.2 is the label pin (the net's one anchor pin). Its piece and R1's are one: one label,
    // on the lane at U1.2's end (A15 point 2), the text running out along the lane; one wire, pin end to pin
    // end (U1's lane wire through its room, the join, R1's stub: one run in KiCad's form).
    const HandNet net("A", {U1Pin(), R1Facing()});
    ASSERT_EQ(net.Net().labelPin, (PinRef{"U1", "2"}));
    const NetDrawing drawing = net.Draw({R1ToU1()});
    EXPECT_EQ(Labels(drawing), (std::vector<std::pair<std::string, PointNm>>{{"U1.2", G(50, 20)}}));
    EXPECT_EQ(OfKind(drawing, DrawnKind::k_LocalLabel).at(0).direction, Direction::k_Right);
    EXPECT_EQ(WiresOf(drawing), (Wires{W(G(50, 20), G(70, 20))}));
    EXPECT_TRUE(OfKind(drawing, DrawnKind::k_Junction).empty());
    EXPECT_EQ(drawing.joins, 1);
    EXPECT_EQ(drawing.pieces, 1);
}

TEST(TidyWiringLabelsTest, ASecondJoinThatFailsKeepsItsPinsLabelOnItsStubsEnd)
{
    // R1 joins U1 as above; R2.1, far below, fails its join (too long). Two pieces, two labels: U1.2's on the
    // lane at its end, R2.1's where the labelled form has it, on its stub's end G(50, 38); R2's stub stays.
    const HandNet net("A", {U1Pin(), R1Facing(), {"R2", "1", G(50, 40), Direction::k_Up}});
    const NetDrawing drawing = net.Draw({R1ToU1(), std::nullopt});
    EXPECT_EQ(Labels(drawing),
              (std::vector<std::pair<std::string, PointNm>>{{"U1.2", G(50, 20)}, {"R2.1", G(50, 38)}}));
    EXPECT_EQ(WiresOf(drawing), (Wires{W(G(50, 20), G(70, 20)), W(G(50, 38), G(50, 40))}));
    EXPECT_EQ(drawing.joins, 1);
    EXPECT_EQ(drawing.pieces, 2);
    // B901 item 4: only the joined group's label is a carrier; R2.1's lone piece keeps its own label, which
    // no pin tried can move.
    EXPECT_EQ(drawing.carriers, (std::set<PinRef>{{"U1", "2"}}));
}

// R1.1 at G(10, 10) facing right and R2.1 at G(16, 14) facing up, joined by a wire from R2's stub end
// G(16, 12) up to G(16, 10) and left into R1's stub end G(12, 10): it bends 6 steps out of R1's pin and 4 out
// of R2's, inside both rooms (8 steps), so neither pin can carry the label on its lane.
PinSpec R1Right()
{
    return {"R1", "1", G(10, 10), Direction::k_Right};
}
PinSpec R2Up()
{
    return {"R2", "1", G(16, 14), Direction::k_Up};
}
Wires BentJoin()
{
    return {W(G(16, 12), G(16, 10)), W(G(16, 10), G(12, 10))};
}

TEST(TidyWiringLabelsTest, APieceWithNoPinThatCanCarryItsLabelLosesItsLastJoin)
{
    // W5 point 3: the joined piece {R1, R2} has no pin whose wire runs straight through its room, so its one
    // join is taken back: two lone pins, each with its label on its stub's end, and only their stubs.
    const HandNet net("A", {R1Right(), R2Up()});
    const NetDrawing drawing = net.Draw({std::pair{0, BentJoin()}});
    EXPECT_EQ(Labels(drawing),
              (std::vector<std::pair<std::string, PointNm>>{{"R1.1", G(12, 10)}, {"R2.1", G(16, 12)}}));
    EXPECT_EQ(WiresOf(drawing), (Wires{W(G(10, 10), G(12, 10)), W(G(16, 12), G(16, 14))}));
    EXPECT_EQ(drawing.joins, 0);
    EXPECT_EQ(drawing.takenBack, 1);
    EXPECT_EQ(drawing.pieces, 2);
}

TEST(TidyWiringLabelsTest, ATakenBackJoinLeavesNoWireEndJoiningNothing)
{
    // U1's join is the first and fails; R2's join to R1 is taken back (as above). Three lone pins. U1's piece
    // was handed the router with its lane wire through its whole room (W2); with no join at its terminal,
    // W7 takes that wire back to the label on its stub's end, so no wire end is left joining nothing.
    const HandNet net("A", {U1Pin(), R1Right(), R2Up()});
    const NetDrawing drawing = net.Draw({std::nullopt, std::pair{1, BentJoin()}});
    EXPECT_EQ(Labels(drawing), (std::vector<std::pair<std::string, PointNm>>{
                                   {"U1.2", G(52, 20)}, {"R1.1", G(12, 10)}, {"R2.1", G(16, 12)}}));
    EXPECT_EQ(WiresOf(drawing),
              (Wires{W(G(10, 10), G(12, 10)), W(G(16, 12), G(16, 14)), W(G(50, 20), G(52, 20))}));
    EXPECT_EQ(drawing.takenBack, 1);
}

TEST(TidyWiringLabelsTest, APieceWithoutTheLabelPinTakesItsAnchorPinBeforeASmallPartsPin)
{
    // W5 point 2: U1.2 is the label pin (two anchors of 8 pins, the lower reference); its join fails, so it
    // stays alone with its labelled form. U2.2 and R1.1 are joined straight, and both can carry the label
    // (U2's lane wire through its room, R1's stub and the join through its room); R1.1 is first by PinRef,
    // but the piece's anchor pin comes first: the label is on the lane at U2.2.
    const HandNet net(
        "A",
        {U1Pin(), {"U2", "2", G(50, 60), Direction::k_Right}, {"R1", "1", G(70, 60), Direction::k_Left}});
    ASSERT_EQ(net.Net().labelPin, (PinRef{"U1", "2"}));
    const NetDrawing drawing = net.Draw({std::nullopt, std::pair{1, Wires{W(G(68, 60), G(58, 60))}}});
    EXPECT_EQ(Labels(drawing),
              (std::vector<std::pair<std::string, PointNm>>{{"U1.2", G(52, 20)}, {"U2.2", G(50, 60)}}));
    EXPECT_EQ(drawing.pieces, 2);
}

TEST(TidyWiringLabelsTest, ALabelTriedAtItsCarrierGoesToTheNextPinOfItsPieceAndBackWhenEveryPinWasTried)
{
    // T2.11 T7 rule 5 (B895): U1.2 is the label pin and carries the joined piece's label (the first test).
    // Once its label was tried there and did not fit, W5 takes the piece's next pin that can carry it: R1.1,
    // its stub and the join running straight through its whole room; the label lies on the lane at R1.1's
    // end, the text running out along the lane (left). The wires and the router's label pin stay the same.
    HandNet net("A", {U1Pin(), R1Facing()});
    net.MarkTried(PinRef{"U1", "2"});
    ASSERT_EQ(net.Net().labelPin, (PinRef{"U1", "2"}));
    const NetDrawing drawing = net.Draw({R1ToU1()});
    EXPECT_EQ(Labels(drawing), (std::vector<std::pair<std::string, PointNm>>{{"R1.1", G(70, 20)}}));
    EXPECT_EQ(OfKind(drawing, DrawnKind::k_LocalLabel).at(0).direction, Direction::k_Left);
    EXPECT_EQ(WiresOf(drawing), (Wires{W(G(50, 20), G(70, 20))}));
    EXPECT_EQ(drawing.joins, 1);
    EXPECT_EQ(drawing.pieces, 1);
    EXPECT_EQ(drawing.carriers, (std::set<PinRef>{{"R1", "1"}})); // the pin a later round may try (B901)
    // Every pin of the piece tried: none takes it, so W5's own first pin again (the caller then refuses).
    net.MarkTried(PinRef{"R1", "1"});
    EXPECT_EQ(Labels(net.Draw({R1ToU1()})),
              (std::vector<std::pair<std::string, PointNm>>{{"U1.2", G(50, 20)}}));
}

TEST(TidyWiringLabelsTest, ANetInOneBlockTakesThatBlocksPlaceAndANetBetweenBlocksComesAfterEvery)
{
    // W3: a net whose pins are all in one block is routed in that block's group (its place in A11's order);
    // a net between blocks after every block's.
    EXPECT_EQ(HandNet("A", {U1Pin(), R1Facing()}, {{"U1", 2}, {"R1", 2}}).Net().group, 2);
    EXPECT_EQ(HandNet("A", {U1Pin(), R1Facing()}, {{"U1", 0}, {"R1", 1}}).Net().group,
              std::numeric_limits<std::int32_t>::max());
}

TEST(TidyWiringLabelsTest, AStaggeredPinIsKeptOutOfTheRouterAndKeepsItsLabelledForm)
{
    // W2 (the helper's reading): R2.1's label is staggered 6 steps out (A5), so it can't lie on the lane at
    // its end; its piece is not given to the router and keeps its stub and its label there, while U1 and R1
    // are joined as above.
    const HandNet net("A", {U1Pin(), R1Facing(), {"R2", "1", G(50, 40), Direction::k_Up, 6}});
    ASSERT_EQ(net.Net().pieces.size(), 2U);
    const NetDrawing drawing = net.Draw({R1ToU1()});
    EXPECT_EQ(Labels(drawing),
              (std::vector<std::pair<std::string, PointNm>>{{"U1.2", G(50, 20)}, {"R2.1", G(50, 34)}}));
    EXPECT_EQ(WiresOf(drawing), (Wires{W(G(50, 20), G(70, 20)), W(G(50, 34), G(50, 40))}));
    EXPECT_EQ(drawing.pieces, 2);
}

TEST(TidyWiringLabelsTest, ANetWithNoNameHasNoLabelWhenWiredWholeAndTheEngineNameOnEachPieceWhenSplit)
{
    // W5 point 4 (Q99): N$1 in one piece needs no label; split by a failed join, each piece shows N$1.
    const HandNet whole("N$1", {U1Pin(), R1Facing()});
    const NetDrawing joined = whole.Draw({R1ToU1()});
    EXPECT_TRUE(Labels(joined).empty());
    EXPECT_EQ(WiresOf(joined), (Wires{W(G(50, 20), G(70, 20))}));
    const HandNet split("N$1", {U1Pin(), R1Facing()});
    const NetDrawing apart = split.Draw({std::nullopt});
    EXPECT_EQ(Labels(apart),
              (std::vector<std::pair<std::string, PointNm>>{{"U1.2", G(52, 20)}, {"R1.1", G(68, 20)}}));
    for (const DrawnItem& label : OfKind(apart, DrawnKind::k_LocalLabel)) {
        EXPECT_EQ(label.text, "N$1");
    }
    EXPECT_EQ(apart.pieces, 2);
}

} // namespace
