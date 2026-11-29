// schematic PlanSchematicTransaction (M8b-T5): the transaction's codes, op ids, "@<op_id>" names, ops that
// see the ops before them, all or nothing and allow_partial, every problem at once, repeatable reference
// numbers, and the power nets and PWR_FLAGs the plan reports.

#include "perfboard/schematic/SchematicPlanner.hpp"

#include "PlannerTestSupport.hpp"
#include "SchematicTestSupport.hpp"
#include "perfboard/schematic/Digest.hpp"

#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::AddFromLibrary;
using test_support::ErrorOf;
using test_support::Op;
using test_support::P;
using test_support::Plan;
using test_support::PlanAccepted;
using test_support::RefusalOf;
using test_support::ThreeResistorsAndAChip;
using test_support::Transaction;

using Status = SchOpResult::Status;

std::vector<std::string> CodesOf(const SchematicPlan& plan)
{
    std::vector<std::string> codes;
    codes.reserve(plan.results.size());
    for (const SchOpResult& result : plan.results) {
        codes.push_back(result.error ? ErrorOf(result).code : "");
    }
    return codes;
}

std::vector<Status> StatusesOf(const SchematicPlan& plan)
{
    std::vector<Status> statuses;
    statuses.reserve(plan.results.size());
    for (const SchOpResult& result : plan.results) {
        statuses.push_back(result.status);
    }
    return statuses;
}

Design Sorted(Design design)
{
    SortDesign(design);
    return design;
}

// A transaction error refuses the whole transaction: every op skipped, nothing changes.
TEST(SchematicPlannerTest, TransactionErrors)
{
    const Design design = ThreeResistorsAndAChip();
    const auto errorOf = [&design](const SchematicTransaction& transaction) {
        const SchematicPlan plan =
            PlanSchematicTransaction(transaction, design, 2, test_support::MadeUpLibrary);
        if (!plan.transactionError) {
            return std::string();
        }
        EXPECT_FALSE(plan.HasChanges());
        EXPECT_EQ(plan.designAfter, Sorted(design));
        EXPECT_EQ(plan.results.size(), transaction.ops.size());
        for (const SchOpResult& result : plan.results) {
            EXPECT_EQ(result.status, Status::k_Skipped);
        }
        return plan.transactionError->code;
    };
    SchematicTransaction transaction = Transaction({Op("s", AddSheet{"usb", ""})});
    EXPECT_EQ(errorOf(transaction), "");
    transaction.branchId = "main";
    transaction.expectRevision = 2;
    EXPECT_EQ(errorOf(transaction), "");
    transaction.branchId = "other";
    EXPECT_EQ(errorOf(transaction), "UNKNOWN_BRANCH");
    transaction.branchId = std::string(257, 'b');
    EXPECT_EQ(errorOf(transaction), "TEXT_TOO_LONG");
    transaction.branchId = "";
    transaction.expectRevision = 1;
    EXPECT_EQ(errorOf(transaction), "STALE_REVISION");
    transaction.expectRevision.reset();
    transaction.intent = std::string(4'001, 'i');
    EXPECT_EQ(errorOf(transaction), "TEXT_TOO_LONG");
    EXPECT_EQ(errorOf(Transaction({})), "NO_OPS");
    EXPECT_EQ(errorOf(Transaction(std::vector<SchOp>(10'001, Op("x", AddSheet{"a", ""})))), "TOO_MANY_OPS");
}

TEST(SchematicPlannerTest, OpIdsAndOpText)
{
    SchOp longRationale = Op("r", AddSheet{"a", ""});
    longRationale.rationale = std::string(4'001, 'r');
    SchOp manySources = Op("s", AddSheet{"b", ""});
    manySources.sources.resize(33);
    SchOp longSource = Op("q", AddSheet{"c", ""});
    longSource.sources = {{"datasheet", "", std::string(2'001, 'l'), ""}};
    const SchematicPlan plan = Plan(
        Transaction({Op("", AddSheet{"d", ""}), Op("a", AddSheet{"e", ""}), Op("a", AddSheet{"f", ""}),
                     Op(std::string(129, 'o'), AddSheet{"g", ""}), longRationale, manySources, longSource}));
    EXPECT_EQ(CodesOf(plan), (std::vector<std::string>{"EMPTY_OP_ID", "", "DUPLICATE_OP_ID", "TEXT_TOO_LONG",
                                                       "TEXT_TOO_LONG", "TEXT_TOO_LONG", "TEXT_TOO_LONG"}));
    EXPECT_EQ(plan.results[3].opId, std::string(128, 'o') + "...");
}

// "@<op_id>" names the part an earlier AddSymbol op added; the plan's changes carry the reference instead.
TEST(SchematicPlannerTest, AnOpNamesAPartAnEarlierOpAdded)
{
    const SchematicPlan plan =
        PlanAccepted(Transaction({AddFromLibrary("pullup", "R", "Device:R"),
                                  Op("c", Connect{{P("@pullup", "1"), P("U1", "1")}, "VCC"}),
                                  Op("f", SetFields{"@pullup", {{"Value", "4k7"}}})}),
                     ThreeResistorsAndAChip());
    EXPECT_EQ(plan.results[0].reference, "R4");
    ASSERT_EQ(plan.changes.size(), 3U);
    EXPECT_EQ(std::get<Connect>(plan.changes[1].op).pins, (std::vector{P("R4", "1"), P("U1", "1")}));
    EXPECT_EQ(std::get<SetFields>(plan.changes[2].op).symbol, "R4");
    EXPECT_EQ(plan.changes[2].opIndex, 2U);
}

TEST(SchematicPlannerTest, AnAtNameThatPointsNowhere)
{
    Design design;
    for (int number = 1; number <= 8; ++number) {
        design.parts.push_back(test_support::Resistor("R" + std::to_string(number)));
    }
    SchOp longRationale = AddFromLibrary("long", "R", "Device:R");
    longRationale.rationale = std::string(4'001, 'r');
    const SchematicPlan plan =
        Plan(Transaction({Op("c1", Connect{{P("@nope", "1")}, "A"}),
                          AddFromLibrary("bad", "R", "Device:Nope"), Op("c2", Connect{{P("@bad", "1")}, "A"}),
                          Op("c3", Connect{{P("@later", "1")}, "A"}), // a later op
                          AddFromLibrary("later", "C", "Device:C"),
                          Op("c4", Connect{{P("@c1", "1")}, "A"}), // not an AddSymbol
                          longRationale,                           // refused by the op-text check
                          Op("c5", Connect{{P("@long", "1")}, "A"}), AddFromLibrary("a", "R", "Device:R"),
                          Op("x", RemoveSymbol{"@a"}), AddFromLibrary("b", "R", "Device:R"),
                          Op("c6", Connect{{P("@a", "1")}, "A"}), Op("c7", Connect{{P("@b", "1")}, "B"})},
                         true),
             design);
    EXPECT_EQ(CodesOf(plan), (std::vector<std::string>{"UNKNOWN_REF", "UNKNOWN_SYMBOL", "UNKNOWN_REF",
                                                       "UNKNOWN_REF", "", "UNKNOWN_REF", "TEXT_TOO_LONG",
                                                       "UNKNOWN_REF", "", "", "", "UNKNOWN_REF", ""}));
    EXPECT_EQ(ErrorOf(plan.results[0]).message, "no earlier AddSymbol op has op_id nope");
    EXPECT_EQ(ErrorOf(plan.results[2]).message, "@bad names the part of op bad, which was refused");
    EXPECT_EQ(ErrorOf(plan.results[3]).message, "no earlier AddSymbol op has op_id later");
    EXPECT_EQ(ErrorOf(plan.results[5]).message, "no earlier AddSymbol op has op_id c1");
    EXPECT_EQ(ErrorOf(plan.results[7]).message, "@long names the part of op long, which was refused");
    // a got R9 and was removed; b got R9 again; "@a" still names nothing.
    EXPECT_EQ(plan.results[8].reference, "R9");
    EXPECT_EQ(plan.results[10].reference, "R9");
    EXPECT_EQ(ErrorOf(plan.results[11]).message, "the part op a added was removed by op x");
    EXPECT_EQ(std::get<Connect>(plan.changes.back().op).pins, (std::vector{P("R9", "1")}));
    EXPECT_TRUE(Validate(plan.designAfter).empty());
}

// Each op sees the valid ops before it, and a refused op changes nothing later ops see.
TEST(SchematicPlannerTest, OpsSeeTheOpsBeforeThem)
{
    PlanAccepted(Transaction({Op("d", Disconnect{{P("R1", "1")}}), Op("c", Connect{{P("R1", "1")}, "GND"})}),
                 ThreeResistorsAndAChip());
    const SchematicPlan plan =
        Plan(Transaction({Op("c", Connect{{P("R1", "1")}, "GND"}), Op("d", Disconnect{{P("R1", "1")}}),
                          Op("s", AddSheet{"a", "nowhere"}), Op("t", AddSheet{"a", ""})},
                         true),
             ThreeResistorsAndAChip());
    EXPECT_EQ(CodesOf(plan), (std::vector<std::string>{"PIN_ON_OTHER_NET", "", "UNKNOWN_SHEET", ""}));
}

// All or nothing: every problem is reported at once, the valid ops are skipped, and nothing changes.
TEST(SchematicPlannerTest, AllOrNothingReportsEveryProblem)
{
    const Design design = ThreeResistorsAndAChip();
    const SchematicPlan plan =
        Plan(Transaction({AddFromLibrary("r", "R", "Device:R"), Op("c", Connect{{P("U9", "1")}, "A"}),
                          Op("n", NameNet{"OUT", "IN"}), Op("s", AddSheet{"usb", ""})}),
             design);
    EXPECT_FALSE(plan.transactionError.has_value());
    EXPECT_EQ(CodesOf(plan), (std::vector<std::string>{"", "UNKNOWN_REF", "NAME_TAKEN", ""}));
    EXPECT_EQ(StatusesOf(plan), (std::vector<Status>{Status::k_Skipped, Status::k_Rejected,
                                                     Status::k_Rejected, Status::k_Skipped}));
    EXPECT_FALSE(plan.HasChanges());
    EXPECT_EQ(plan.designAfter, Sorted(design));
    EXPECT_EQ(plan.results[0].reference, ""); // a skipped op gave nothing
}

TEST(SchematicPlannerTest, AllowPartialAppliesTheValidOps)
{
    const SchematicPlan plan =
        Plan(Transaction({AddFromLibrary("r", "R", "Device:R"), Op("c", Connect{{P("U9", "1")}, "A"}),
                          Op("s", AddSheet{"usb", ""})},
                         true),
             ThreeResistorsAndAChip());
    EXPECT_EQ(StatusesOf(plan), (std::vector<Status>{Status::k_Ok, Status::k_Rejected, Status::k_Ok}));
    ASSERT_EQ(plan.changes.size(), 2U);
    EXPECT_EQ(plan.changes[0].opIndex, 0U);
    EXPECT_EQ(plan.changes[1].opIndex, 2U);
    EXPECT_EQ(plan.designAfter.parts.size(), 5U);
    EXPECT_EQ(plan.designAfter.sheets, (std::vector<Sheet>{{"usb", ""}}));
    EXPECT_TRUE(Validate(plan.designAfter).empty());
}

// The same transaction on the same design gives the same references and the same design, every time.
TEST(SchematicPlannerTest, NumberingIsRepeatable)
{
    const SchematicTransaction transaction = Transaction(
        {AddFromLibrary("a", "C", "Device:C"), AddFromLibrary("b", "R", "Device:R"),
         AddFromLibrary("c", "C", "Device:C"), Op("k", Connect{{P("@a", "2"), P("@c", "2")}, "GND"})});
    const SchematicPlan first = PlanAccepted(transaction, ThreeResistorsAndAChip());
    const SchematicPlan second = PlanAccepted(transaction, ThreeResistorsAndAChip());
    EXPECT_EQ(first.results[0].reference, "C1");
    EXPECT_EQ(first.results[1].reference, "R4");
    EXPECT_EQ(first.results[2].reference, "C2");
    EXPECT_EQ(first.results, second.results);
    EXPECT_EQ(first.changes, second.changes);
    EXPECT_EQ(Digest(first.designAfter), Digest(second.designAfter));
    EXPECT_EQ(first.designAfter, second.designAfter);
}

// "One more than the highest number that prefix has in the design now": after R7 is removed, the next is R7
// again only if no R8 exists.
TEST(SchematicPlannerTest, HighestPlusOneAfterARemoval)
{
    Design design;
    for (int number = 1; number <= 7; ++number) {
        design.parts.push_back(test_support::Resistor("R" + std::to_string(number)));
    }
    const SchematicTransaction removeR7ThenAdd =
        Transaction({Op("x", RemoveSymbol{"R7"}), AddFromLibrary("a", "R", "Device:R")});
    EXPECT_EQ(PlanAccepted(removeR7ThenAdd, design).results[1].reference, "R7");
    design.parts.push_back(test_support::Resistor("R8"));
    EXPECT_EQ(PlanAccepted(removeR7ThenAdd, design).results[1].reference, "R9");
    // The highest now, not the highest ever: a part added and removed in one transaction frees its number.
    const SchematicPlan plan =
        PlanAccepted(Transaction({AddFromLibrary("a", "R", "Device:R"), Op("x", RemoveSymbol{"@a"}),
                                  AddFromLibrary("b", "R", "Device:R")}),
                     design);
    EXPECT_EQ(plan.results[0].reference, "R9");
    EXPECT_EQ(plan.results[2].reference, "R9");
}

TEST(SchematicPlannerTest, NextReferenceCountsThePrefixAndDigitsOnly)
{
    Design design;
    for (const char* refdes : {"R07", "RV12", "R3A", "BT1", "R"}) {
        design.parts.push_back(test_support::Resistor(refdes));
    }
    EXPECT_EQ(NextReference(design, "R"), "R8");
    EXPECT_EQ(NextReference(design, "RV"), "RV13");
    EXPECT_EQ(NextReference(design, "B"), "B1");
    EXPECT_EQ(NextReference(design, "C"), "C1");
    design.parts.push_back(test_support::Resistor("R18446744073709551615")); // too big to count
    EXPECT_EQ(NextReference(design, "R"), "R8");
}

// The plan lists the design's power nets and where a PWR_FLAG is needed: +5V and GND come in through J1 and
// get one; +3V3 is driven by the regulator's power_out and gets none; VDD joins only a chip's power_in pin.
TEST(SchematicPlannerTest, ThePlanReportsPowerNetsAndFlags)
{
    const SchematicPlan plan = PlanAccepted(Transaction({
        AddFromLibrary("j", "J", "Connector:Conn_01x02"),
        AddFromLibrary("ldo", "U", "Regulator:LDO"),
        AddFromLibrary("mcu", "U", "MCU:Chip"),
        AddFromLibrary("chip", "U", "MCU:Chip"),
        Op("c1", Connect{{P("@j", "1"), P("@ldo", "1")}, "+5V"}),
        Op("c2", Connect{{P("@j", "2"), P("@ldo", "2"), P("@mcu", "2")}, "GND"}),
        Op("c3", Connect{{P("@ldo", "3"), P("@mcu", "1")}, "+3V3"}),
        Op("c4", Connect{{P("@chip", "1")}, "VDD"}),
    }));
    ASSERT_EQ(plan.powerNets.size(), 4U);
    EXPECT_EQ(plan.powerNets[0].name, "+3V3");
    EXPECT_FALSE(plan.powerNets[0].needsPwrFlag);
    EXPECT_EQ(plan.powerNets[1].name, "+5V");
    EXPECT_TRUE(plan.powerNets[1].needsPwrFlag);
    EXPECT_EQ(plan.powerNets[1].flagReason, "no power_out pin; fed through J1.1");
    EXPECT_EQ(plan.powerNets[2].name, "GND");
    EXPECT_TRUE(plan.powerNets[2].needsPwrFlag);
    EXPECT_EQ(plan.powerNets[3].name, "VDD");
    EXPECT_FALSE(plan.powerNets[3].needsPwrFlag);
}

TEST(SchematicPlannerTest, ARefusedOpLeavesTheDesignAsItWas)
{
    const Design design = ThreeResistorsAndAChip();
    EXPECT_EQ(RefusalOf(Op("c", Connect{{P("R1", "1")}, "GND"}), design), "PIN_ON_OTHER_NET");
    const SchematicPlan plan = Plan(Transaction({Op("c", Connect{{P("R1", "1")}, "GND"})}, true), design);
    EXPECT_EQ(plan.designAfter, Sorted(design));
    EXPECT_FALSE(plan.HasChanges());
}

} // namespace
