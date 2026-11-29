// schematic nets with no name (M8b2-T4, Q99, T2.7b's tests): `Connect` with an empty name, each row of the
// lead's table and each refusal once, the engine's numbers, the other ops on such a net, and the proof handed
// the intended netlist with engine names made empty. Every expected value is worked out by hand in the
// comment beside it; every accepted design passes Validate (PlanAccepted).

#include "DrawingTestSupport.hpp"
#include "PlannerTestSupport.hpp"
#include "SchematicTestSupport.hpp"
#include "perfboard/schematic/Netlist.hpp"
#include "perfboard/schematic/NetlistCompare.hpp"
#include "perfboard/schematic/SchematicPlanner.hpp"
#include "perfboard/schematic/TidyLayout.hpp"
#include "perfboard/schematic/TransactionJson.hpp"

#include <algorithm>
#include <gtest/gtest.h>
#include <string>
#include <variant>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::AddFromLibrary;
using test_support::Chip;
using test_support::DrawSession;
using test_support::ErrorOf;
using test_support::Op;
using test_support::P;
using test_support::Plan;
using test_support::PlanAccepted;
using test_support::RefusalOf;
using test_support::Resistor;
using test_support::Transaction;

// R1, R2, R3 and U2 (the test chip: 1 VCC power_in, 2 OUT output, 3 IN input, 4 GND power_in) on the root;
// R9 on the sheet "power". One named net, RUN = R3.1 U2.3; R3.2 is marked no-connect. U3 has one pin, a
// power_out.
Design Open()
{
    Part chip = Chip();
    chip.refdes = "U2";
    Part r9 = Resistor("R9");
    r9.sheet = "power";
    Part source = Resistor("U3");
    source.pins = {{"1", "OUT", PinType::k_PowerOut}};
    return Design{{Resistor("R1"), Resistor("R2"), Resistor("R3"), r9, chip, source},
                  {{"RUN", {P("R3", "1"), P("U2", "3")}}},
                  {{"power", ""}},
                  {P("R3", "2")}};
}

Design With(Design design, std::vector<Net> nets)
{
    design.nets.insert(design.nets.end(), nets.begin(), nets.end());
    return design;
}

std::vector<PinRef> PinsOf(const Design& design, const std::string& name)
{
    const auto net = std::ranges::find(design.nets, name, &Net::name);
    return net == design.nets.end() ? std::vector<PinRef>{} : net->pins;
}

bool HasNet(const Design& design, const std::string& name)
{
    return std::ranges::find(design.nets, name, &Net::name) != design.nets.end();
}

SchOp Unnamed(std::vector<PinRef> pins)
{
    return Op("c", Connect{std::move(pins), ""});
}

// ---- the table's rows ----

// No pin on a net, 2 pins: a new net with no name. The design has no engine name yet, so it is N$1 (one more
// than the highest, 0). The op's note gives the name and the pins; the change keeps the empty name (the
// journal's entry is the transaction as given).
TEST(SchematicUnnamedNetTest, TwoFreePinsMakeANewNetWithNoName)
{
    const SchematicPlan plan = PlanAccepted(Transaction({Unnamed({P("R1", "1"), P("R2", "1")})}), Open());
    EXPECT_EQ(PinsOf(plan.designAfter, "N$1"), (std::vector{P("R1", "1"), P("R2", "1")}));
    EXPECT_EQ(plan.results[0].notes,
              std::vector<std::string>{"a net with no name, engine name N$1, joins R1.1, R2.1"});
    ASSERT_EQ(plan.changes.size(), 1U);
    EXPECT_EQ(std::get<Connect>(plan.changes[0].op).net, "");
    EXPECT_TRUE(IsEngineNetName("N$1"));
    EXPECT_FALSE(IsEngineNetName("AN$1"));
    EXPECT_FALSE(IsEngineNetName("N1"));
}

// Some pins on one net with no name: the others join it. N$4 holds R1.1, R2.1; Connect "" R2.1, R1.2: R1.2
// joins N$4 (no new net, so no N$5). Both pins on it already: accepted, nothing changed.
TEST(SchematicUnnamedNetTest, PinsJoinTheNetWithNoNameTheyShare)
{
    const Design design = With(Open(), {{"N$4", {P("R1", "1"), P("R2", "1")}}});
    const SchematicPlan plan = PlanAccepted(Transaction({Unnamed({P("R2", "1"), P("R1", "2")})}), design);
    EXPECT_EQ(PinsOf(plan.designAfter, "N$4"), (std::vector{P("R1", "1"), P("R1", "2"), P("R2", "1")}));
    EXPECT_FALSE(HasNet(plan.designAfter, "N$5"));
    EXPECT_EQ(plan.results[0].notes, std::vector<std::string>{"R1.2 joins the net with no name N$4"});
    const SchematicPlan again = PlanAccepted(Transaction({Unnamed({P("R1", "1"), P("R2", "1")})}), design);
    EXPECT_EQ(again.results[0].notes,
              std::vector<std::string>{"the pins are on N$4 already: nothing changed"});
}

// Fewer than 2 pins: NAME_NEEDED. One pin, or one pin named twice (1 pin after); 2 pins are accepted (above).
TEST(SchematicUnnamedNetTest, OnePinAloneNeedsAName)
{
    EXPECT_EQ(RefusalOf(Unnamed({P("R1", "1")}), Open()), "NAME_NEEDED");
    EXPECT_EQ(RefusalOf(Unnamed({P("R1", "1"), P("R1", "1")}), Open()), "NAME_NEEDED");
    const SchematicPlan plan = Plan(Transaction({Unnamed({P("R1", "1")})}), Open());
    EXPECT_EQ(ErrorOf(plan.results[0]).message,
              "a net with no name needs 2 or more pins; it would hold only R1.1");
    EXPECT_EQ(ErrorOf(plan.results[0]).hint, "one pin alone is connected with a name, or stays open");
}

// A pin on a named net: NAME_NEEDED, and RUN keeps its pin (no named pin pulled into an unnamed net).
TEST(SchematicUnnamedNetTest, APinOnANamedNetNeedsThatName)
{
    const SchematicPlan plan = Plan(Transaction({Unnamed({P("R1", "1"), P("R3", "1")})}), Open());
    const SchErrorInfo error = ErrorOf(plan.results[0]);
    EXPECT_EQ(error.code, "NAME_NEEDED");
    EXPECT_EQ(error.message, "pin R3.1 is on RUN");
    EXPECT_EQ(error.hint, "connect with that name (RUN) to add pins to it");
    EXPECT_EQ(PinsOf(plan.designAfter, "RUN"), (std::vector{P("R3", "1"), P("U2", "3")}));
    EXPECT_EQ(plan.designAfter.nets.size(), 1U);
}

// Pins on two different nets with no name: PIN_ON_OTHER_NET (no op joins two nets by accident).
TEST(SchematicUnnamedNetTest, PinsOnTwoNetsWithNoNameAreRefused)
{
    const Design design =
        With(Open(), {{"N$1", {P("R1", "1"), P("R2", "1")}}, {"N$2", {P("R1", "2"), P("R2", "2")}}});
    const SchematicPlan plan = Plan(Transaction({Unnamed({P("R1", "1"), P("R2", "2")})}), design);
    EXPECT_EQ(ErrorOf(plan.results[0]).code, "PIN_ON_OTHER_NET");
    EXPECT_EQ(ErrorOf(plan.results[0]).message,
              "pin R1.1 is on N$1 and pin R2.2 on N$2: two nets with no name");
}

// A power_in or power_out pin: NAME_NEEDED (a rail shows its name on its power symbols). The chip's output
// pin (not power) is accepted: the edge's other side.
TEST(SchematicUnnamedNetTest, APowerPinNeedsAName)
{
    EXPECT_EQ(RefusalOf(Unnamed({P("R1", "1"), P("U2", "1")}), Open()), "NAME_NEEDED"); // power_in
    EXPECT_EQ(RefusalOf(Unnamed({P("U3", "1"), P("R1", "1")}), Open()), "NAME_NEEDED"); // power_out
    const SchematicPlan plan = Plan(Transaction({Unnamed({P("R1", "1"), P("U2", "1")})}), Open());
    EXPECT_EQ(ErrorOf(plan.results[0]).message, "pin U2.1 is a power pin (power_in)");
    PlanAccepted(Transaction({Unnamed({P("R1", "1"), P("U2", "2")})}), Open());
}

// Pins on 2 sheets: NAME_NEEDED (a net that crosses sheets shows a label, with a name, on each). The same
// sheet: accepted. A pin already on the net counts: N$1 (R1.1, R2.1) on the root, joined by R9.1 on "power":
// refused.
TEST(SchematicUnnamedNetTest, PinsOnTwoSheetsNeedAName)
{
    EXPECT_EQ(RefusalOf(Unnamed({P("R1", "1"), P("R9", "1")}), Open()), "NAME_NEEDED");
    const SchematicPlan plan = Plan(Transaction({Unnamed({P("R1", "1"), P("R9", "1")})}), Open());
    EXPECT_EQ(ErrorOf(plan.results[0]).message, "the pins R1.1, R9.1 are on 2 sheets");
    PlanAccepted(Transaction({Unnamed({P("R9", "1"), P("R9", "2")})}), Open());
    const Design design = With(Open(), {{"N$1", {P("R1", "1"), P("R2", "1")}}});
    EXPECT_EQ(RefusalOf(Unnamed({P("R2", "1"), P("R9", "1")}), design), "NAME_NEEDED");
}

// No pin, an unknown part or pin, a pin marked no-connect: part 1's codes.
TEST(SchematicUnnamedNetTest, PartOnesCodesStay)
{
    EXPECT_EQ(RefusalOf(Unnamed({}), Open()), "NO_PINS");
    EXPECT_EQ(RefusalOf(Unnamed({P("R1", "1"), P("U9", "1")}), Open()), "UNKNOWN_REF");
    EXPECT_EQ(RefusalOf(Unnamed({P("R1", "1"), P("R1", "7")}), Open()), "UNKNOWN_PIN");
    EXPECT_EQ(RefusalOf(Unnamed({P("R1", "1"), P("R3", "2")}), Open()), "PIN_IS_NO_CONNECT");
}

// ---- the number ----

// One more than the highest engine number the design has, whatever the order of its nets: N$7 and N$2 give
// N$8. Two new nets in one transaction get two numbers (N$8, then N$9), never one.
TEST(SchematicUnnamedNetTest, TheNumberIsOneMoreThanTheHighest)
{
    Design design =
        With(Open(), {{"N$7", {P("R1", "1"), P("R2", "1")}}, {"N$2", {P("R1", "2"), P("R2", "2")}}});
    design.parts.push_back(Resistor("R4"));
    design.parts.push_back(Resistor("R5"));
    const SchematicPlan plan = PlanAccepted(Transaction({Op("a", Connect{{P("R4", "1"), P("R5", "1")}, ""}),
                                                         Op("b", Connect{{P("R4", "2"), P("R5", "2")}, ""})}),
                                            design);
    EXPECT_EQ(PinsOf(plan.designAfter, "N$8"), (std::vector{P("R4", "1"), P("R5", "1")}));
    EXPECT_EQ(PinsOf(plan.designAfter, "N$9"), (std::vector{P("R4", "2"), P("R5", "2")}));
    // The same transaction on the same design gives the same names (a replay gets the same numbers).
    EXPECT_EQ(Plan(Transaction({Op("a", Connect{{P("R4", "1"), P("R5", "1")}, ""})}), design).designAfter,
              Plan(Transaction({Op("a", Connect{{P("R4", "1"), P("R5", "1")}, ""})}), design).designAfter);
}

// A number comes back after its net is gone: N$1 (R1.1, R2.1) and N$2 (R1.2, R2.2); Disconnect R1.2 leaves
// N$2 one pin, so it goes; the next net with no name is N$2 again (the highest is 1), with new pins: R2.2
// (free again) and U2.2.
TEST(SchematicUnnamedNetTest, ANumberComesBackAfterItsNetIsGone)
{
    const Design design =
        With(Open(), {{"N$1", {P("R1", "1"), P("R2", "1")}}, {"N$2", {P("R1", "2"), P("R2", "2")}}});
    const SchematicPlan plan = PlanAccepted(
        Transaction({Op("d", Disconnect{{P("R1", "2")}}), Unnamed({P("R2", "2"), P("U2", "2")})}), design);
    EXPECT_EQ(PinsOf(plan.designAfter, "N$2"), (std::vector{P("R2", "2"), P("U2", "2")}));
    EXPECT_EQ(
        plan.results[0].notes,
        std::vector<std::string>{
            "net N$2 (no name) has 1 pin left, R2.2: a net with no name needs 2, so it is gone and R2.2 is "
            "on no net"});
}

// A net with no name is drawn with its engine name where it needs a label (M8b2-T7: the readable drawing,
// step by step; a net in one piece on its page needs none, Q99). When a number comes back after its net is
// gone, nothing is taken as unchanged by its name: R1.2 left N$2 (gone with 1 pin) and carries no item of it
// any more; the new N$2's pins, R2.2 and R3.1, are drawn as one net again, and the drawing is legal.
TEST(SchematicUnnamedNetTest, TheDrawingShowsTheEngineNameAndANumberThatComesBack)
{
    DrawSession session;
    ASSERT_FALSE(session
                     .Apply({AddFromLibrary("ra", "R", "Device:R"), AddFromLibrary("rb", "R", "Device:R"),
                             AddFromLibrary("rc", "R", "Device:R"), Unnamed({P("@ra", "1"), P("@rb", "1")}),
                             Op("d", Connect{{P("@ra", "2"), P("@rb", "2")}, ""})})
                     .refusal);
    const auto itemsOf = [&session](const std::string& net) {
        std::vector<DrawnItem> items;
        for (const DrawnItem& item : session.GetLayoutConst().items) {
            if (item.text == net && item.kind != DrawnKind::k_Symbol) {
                items.push_back(item);
            }
        }
        return items;
    };
    EXPECT_FALSE(itemsOf("N$2").empty());
    const DrawResult again =
        session.Apply({Op("x", Disconnect{{P("R1", "2")}}), Unnamed({P("R2", "2"), P("R3", "1")})});
    ASSERT_FALSE(again.refusal) << test_support::RefusalText(again);
    EXPECT_EQ(PinsOf(session.GetDesignConst(), "N$2"), (std::vector{P("R2", "2"), P("R3", "1")}));
    for (const DrawnItem& item : itemsOf("N$2")) {
        EXPECT_NE(item.owner, "R1") << ToString(item.kind) << " of R1." << item.pin;
    }
    EXPECT_EQ(
        CheckLayout(session.GetLayoutConst(), session.GetDesignConst(), test_support::DrawLibrary(), {""}),
        std::vector<DrawingProblem>{});
}

// ---- the other ops ----

// Connect with a real name on a pin of an unnamed net: PIN_ON_OTHER_NET as today, with a hint that names
// NameNet. NameNet from the engine name gives the net a name; to an engine name it is refused (a net can't be
// un-named).
TEST(SchematicUnnamedNetTest, NamingANetWithNoName)
{
    const Design design = With(Open(), {{"N$3", {P("R1", "1"), P("R2", "1")}}});
    const SchematicPlan refused = Plan(Transaction({Op("c", Connect{{P("R1", "1")}, "XOUT"})}), design);
    EXPECT_EQ(ErrorOf(refused.results[0]).code, "PIN_ON_OTHER_NET");
    EXPECT_EQ(
        ErrorOf(refused.results[0]).hint,
        "N$3 is a net with no name: to name it, NameNet from N$3; or disconnect the pin first (Disconnect)");
    const SchematicPlan named = PlanAccepted(Transaction({Op("n", NameNet{"N$3", "XOUT"})}), design);
    EXPECT_EQ(PinsOf(named.designAfter, "XOUT"), (std::vector{P("R1", "1"), P("R2", "1")}));
    // The note names the pins: a number can come back after its net is gone, so the journal shows which net
    // got the name. A named net's rename has no such note.
    EXPECT_EQ(named.results[0].notes,
              std::vector<std::string>{"net N$3 (R1.1, R2.1), a net with no name, is now XOUT"});
    EXPECT_TRUE(
        PlanAccepted(Transaction({Op("n", NameNet{"RUN", "RESET"})}), design).results[0].notes.empty());
    EXPECT_FALSE(HasNet(named.designAfter, "N$3"));
    EXPECT_EQ(RefusalOf(Op("n", NameNet{"RUN", "N$5"}), design), "RESERVED_NET_NAME");
}

// Disconnect: a net with no name left with 1 pin is gone (its last pin on no net), with 2 it stays. N$1 holds
// R1.1, R2.1, R1.2: Disconnect R1.2 leaves 2 (stays); Disconnect R1.2 and R2.1 leaves 1 (gone, R1.1 free).
// A named net left with 1 pin stays, as in part 1.
TEST(SchematicUnnamedNetTest, DisconnectDropsANetWithNoNameLeftWithOnePin)
{
    const Design design = With(Open(), {{"N$1", {P("R1", "1"), P("R1", "2"), P("R2", "1")}}});
    const SchematicPlan two = PlanAccepted(Transaction({Op("d", Disconnect{{P("R1", "2")}})}), design);
    EXPECT_EQ(PinsOf(two.designAfter, "N$1"), (std::vector{P("R1", "1"), P("R2", "1")}));
    EXPECT_TRUE(two.results[0].notes.empty());
    const SchematicPlan one =
        PlanAccepted(Transaction({Op("d", Disconnect{{P("R1", "2"), P("R2", "1")}})}), design);
    EXPECT_FALSE(HasNet(one.designAfter, "N$1"));
    EXPECT_EQ(
        one.results[0].notes,
        std::vector<std::string>{
            "net N$1 (no name) has 1 pin left, R1.1: a net with no name needs 2, so it is gone and R1.1 is "
            "on no net"});
    const SchematicPlan named = PlanAccepted(Transaction({Op("d", Disconnect{{P("U2", "3")}})}), design);
    EXPECT_EQ(PinsOf(named.designAfter, "RUN"), std::vector{P("R3", "1")});
}

// RemoveSymbol: R1 taken from N$1 (R1.1, R2.1) leaves R2.1 alone: N$1 goes, and the result lists it as left
// short. From N$2 (R1.2, R2.2, U2.2) it leaves 2: N$2 stays.
TEST(SchematicUnnamedNetTest, RemoveSymbolDropsANetWithNoNameLeftWithOnePin)
{
    const Design design = With(
        Open(), {{"N$1", {P("R1", "1"), P("R2", "1")}}, {"N$2", {P("R1", "2"), P("R2", "2"), P("U2", "2")}}});
    const SchematicPlan plan = PlanAccepted(Transaction({Op("r", RemoveSymbol{"R1"})}), design);
    EXPECT_FALSE(HasNet(plan.designAfter, "N$1"));
    EXPECT_EQ(PinsOf(plan.designAfter, "N$2"), (std::vector{P("R2", "2"), P("U2", "2")}));
    EXPECT_EQ(plan.results[0].netsLeftShort, std::vector<std::string>{"N$1"});
    EXPECT_EQ(
        plan.results[0].notes,
        std::vector<std::string>{
            "net N$1 (no name) has 1 pin left, R2.1: a net with no name needs 2, so it is gone and R2.1 is "
            "on no net"});
}

// The journal's form: the transaction's line keeps "net": "" (the reader takes an empty text).
TEST(SchematicUnnamedNetTest, TheTransactionLineKeepsTheEmptyName)
{
    const auto read = ReadTransactionJson(
        R"({"ops":[{"op_id":"c","connect":{"net":"","pins":[{"ref":"R1","pin":"1"},{"ref":"R2","pin":"1"}]}}]})");
    ASSERT_TRUE(std::holds_alternative<SchematicTransaction>(read));
    EXPECT_EQ(std::get<Connect>(std::get<SchematicTransaction>(read).ops.at(0).kind).net, "");
}

// ---- the proof ----

// The intended netlist with engine names made empty: N$3 (R1.1, R2.1) drawn under KiCad's own name passes;
// split in two it is still split_net; joined to RUN it is a short; joined to the other net with no name, N$4
// (R1.2, R2.2), it is a short too; a wrong name on the named RUN beside them is still found.
TEST(SchematicUnnamedNetTest, TheProofIsHandedEngineNamesAsEmpty)
{
    const Design intended =
        With(Open(), {{"N$3", {P("R1", "1"), P("R2", "1")}}, {"N$4", {P("R1", "2"), P("R2", "2")}}});
    const Netlist intendedNetlist = MakeIntendedNetlist(intended);
    const auto kinds = [&intendedNetlist](std::vector<Net> nets) {
        Design drawn = Open();
        drawn.nets = std::move(nets);
        std::vector<NetlistFindingKind> found;
        for (const NetlistFinding& finding : CompareNetlists(intendedNetlist, MakeNetlist(drawn)).findings) {
            found.push_back(finding.kind);
        }
        return found;
    };
    const Net run{"RUN", {P("R3", "1"), P("U2", "3")}};
    const Net n4{"Net-(R1-Pad2)", {P("R1", "2"), P("R2", "2")}};
    EXPECT_TRUE(kinds({run, n4, {"Net-(R1-Pad1)", {P("R1", "1"), P("R2", "1")}}}).empty());
    EXPECT_TRUE(kinds({run, n4, {"/power/N$3", {P("R1", "1"), P("R2", "1")}}}).empty());
    EXPECT_EQ(kinds({run, n4, {"Net-(R1-Pad1)", {P("R1", "1")}}, {"Net-(R2-Pad1)", {P("R2", "1")}}}),
              std::vector{NetlistFindingKind::k_SplitNet});
    EXPECT_EQ(kinds({n4, {"RUN", {P("R1", "1"), P("R2", "1"), P("R3", "1"), P("U2", "3")}}}),
              std::vector{NetlistFindingKind::k_Short});
    EXPECT_EQ(kinds({run, {"Net-(R1-Pad1)", {P("R1", "1"), P("R1", "2"), P("R2", "1"), P("R2", "2")}}}),
              std::vector{NetlistFindingKind::k_Short});
    EXPECT_EQ(
        kinds({n4, {"RUX", {P("R3", "1"), P("U2", "3")}}, {"Net-(R1-Pad1)", {P("R1", "1"), P("R2", "1")}}}),
        std::vector{NetlistFindingKind::k_NetNameDiffers});
    // The plain netlist still names it, for the tests that print it.
    EXPECT_EQ(MakeNetlist(intended).nets.size(), MakeIntendedNetlist(intended).nets.size());
}

} // namespace
