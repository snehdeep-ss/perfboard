// M8b-T6's review: the undo of a refused push, for every kind of edit, and when the proof itself throws. Each
// case starts from the same accepted state (SmallTransactions()[0]: R1 and C1 on +3V3, GND and SIG), runs one
// transaction whose drawing a test hook breaks (a "+3V3" label on C1's SIG stub, so the proof must refuse),
// and checks that the saved schematic is byte for byte the state before: removed items back (with their
// lib_symbols entry), label texts and fields back, new items, new sheets (page, file) and new lib_symbols
// entries gone.

#include "DemoProject.hpp"
#include "DrawingSupport.hpp"
#include "perfboard/kicad_sch/EmptyProject.hpp"
#include "perfboard/kicad_sch/SchematicLoader.hpp"
#include "perfboard/kicad_sch/SchematicSaver.hpp"
#include "perfboard/kicad_sch/TransactionRunner.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"

#include <filesystem>
#include <gtest/gtest.h>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace perfboard::test_schematics {
namespace {

using kicad_sch::SchematicLoader;
using kicad_sch::TransactionRunner;
using schematic::DrawEdit;
using schematic::DrawnItem;
using schematic::DrawnKind;

constexpr const char* k_scratchDemo = "ecc83";

// Where C1's label on `pin` stands in the layout (its stub's end: M8b2-T7's step-by-step drawing gives a lone
// pin a stub and a label there, A15).
schematic::PointNm StubEnd(const schematic::SchematicLayout& layout, const std::string& pin)
{
    for (const DrawnItem& item : layout.items) {
        const bool isLabel = item.kind == DrawnKind::k_LocalLabel || item.kind == DrawnKind::k_GlobalLabel;
        if (isLabel && item.owner == "C1" && item.pin == pin) {
            return item.aNm;
        }
    }
    ADD_FAILURE() << "no label on C1." << pin;
    return {};
}

// A hook that adds a global label "+3V3" on the end of C1's pin 2 stub: SIG shorted to +3V3. A label, not a
// wire: KiCad's clean-up merges a wire that lies along a stub, which the drawing's own checks never allow.
TransactionRunner::EditHook ShortC1(const TransactionRunner& runner)
{
    return [&runner](std::vector<DrawEdit>& edits) {
        DrawnItem label;
        label.kind = DrawnKind::k_GlobalLabel;
        label.owner = "test-short";
        label.text = "+3V3";
        label.aNm = StubEnd(runner.GetLayoutConst(), "2");
        edits.push_back(DrawEdit{DrawEdit::Action::k_Add, label, {}, {}});
    };
}

struct Case
{
    std::string name;
    std::string transaction;
};

std::vector<Case> Cases()
{
    return {
        {"remove the last Device:R user", Line({R"({"op_id":"rm","remove_symbol":{"symbol":"R1"}})"})},
        {"rename a net", Line({R"({"op_id":"n","name_net":{"old_name":"SIG","new_name":"OUT"}})"})},
        {"set fields",
         Line({R"({"op_id":"f","set_fields":{"symbol":"R1","fields":{"Value":"22k","MPN":"X1"}}})"})},
        {"a sheet with a part on it",
         Line({R"({"op_id":"s","add_sheet":{"name":"sub"}})",
               R"({"op_id":"r","add_symbol":{"refdes_prefix":"R","symbol_lib_id":"Device:R","sheet":"sub"}})",
               Connect("g", "GND", {{"@r", "2"}})})},
        {"a part with a new symbol text",
         Line({AddSymbol("j", "J", ConnectorText()), Connect("p", "GND", {{"@j", "1"}})})},
    };
}

// One case: the state before, the broken transaction refused, the saved bytes as before, then accepted
// unbroken.
void ExpectUndoneByteForByte(const Case& undoCase)
{
    SCOPED_TRACE(undoCase.name);
    const DemoProject scratch(k_scratchDemo);
    SchematicLoader loader(kicad_sch::MakeEmptyProject(scratch.Beside("project"), "perfboard"));
    TransactionRunner runner(loader);
    ASSERT_TRUE(runner.Run(Transaction(SmallTransactions()[0])).isAccepted);
    static_cast<void>(kicad_sch::SaveSchematicCopy(loader, scratch.Beside("before")));

    runner.SetEditHookForTest(ShortC1(runner));
    const schematic::TransactionReport report = runner.Run(Transaction(undoCase.transaction));
    EXPECT_FALSE(report.isAccepted);
    EXPECT_EQ(report.refusal.value_or(schematic::SchErrorInfo{}).code, schematic::k_proofFailedCode)
        << Describe(report);
    EXPECT_EQ(runner.GetRevision(), 1U);
    static_cast<void>(kicad_sch::SaveSchematicCopy(loader, scratch.Beside("after")));
    EXPECT_TRUE(ReadFolder(scratch.Beside("after")) == ReadFolder(scratch.Beside("before")));

    // Unbroken, the same transaction is accepted: the refusal above was the proof's, not the planner's.
    runner.SetEditHookForTest({});
    const schematic::TransactionReport again = runner.Run(Transaction(undoCase.transaction));
    EXPECT_TRUE(again.isAccepted) << Describe(again);
}

TEST(UndoTest, RemovingTheLastUserOfASymbolIsUndone)
{
    ExpectUndoneByteForByte(Cases()[0]);
}

TEST(UndoTest, RenamingANetIsUndone)
{
    ExpectUndoneByteForByte(Cases()[1]);
}

TEST(UndoTest, SettingFieldsIsUndone)
{
    ExpectUndoneByteForByte(Cases()[2]);
}

TEST(UndoTest, AddingASheetWithAPartIsUndone)
{
    ExpectUndoneByteForByte(Cases()[3]);
}

TEST(UndoTest, AddingAPartWithANewSymbolTextIsUndone)
{
    ExpectUndoneByteForByte(Cases()[4]);
}

// A proof that throws (here by a test hook) undoes the push and lets the exception go on: the schematic, the
// design and the revision stay as before, and the same transaction is accepted afterwards.
TEST(UndoTest, AProofThatThrowsUndoesThePush)
{
    const DemoProject scratch(k_scratchDemo);
    SchematicLoader loader(kicad_sch::MakeEmptyProject(scratch.Beside("project"), "perfboard"));
    TransactionRunner runner(loader);
    ASSERT_TRUE(runner.Run(Transaction(SmallTransactions()[0])).isAccepted);
    static_cast<void>(kicad_sch::SaveSchematicCopy(loader, scratch.Beside("before")));
    const schematic::Design designBefore = runner.GetDesignConst();

    runner.SetProofHookForTest([] { throw std::runtime_error("the proof broke"); });
    EXPECT_THROW(static_cast<void>(runner.Run(Transaction(SmallTransactions()[1]))), std::runtime_error);
    EXPECT_EQ(runner.GetRevision(), 1U);
    EXPECT_EQ(runner.GetDesignConst(), designBefore);
    static_cast<void>(kicad_sch::SaveSchematicCopy(loader, scratch.Beside("after")));
    EXPECT_TRUE(ReadFolder(scratch.Beside("after")) == ReadFolder(scratch.Beside("before")));

    runner.SetProofHookForTest({});
    EXPECT_TRUE(runner.Run(Transaction(SmallTransactions()[1])).isAccepted);
}

} // namespace
} // namespace perfboard::test_schematics
