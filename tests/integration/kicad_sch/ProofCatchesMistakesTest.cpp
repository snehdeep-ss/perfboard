// M8b-T6, the M8b plan's exit check 6: the proof catches mistakes (since M8b2-T7 on the step-by-step drawing,
// with the needed-junction guard before the proof on every push). A test hook (TransactionRunner's
// SetEditHookForTest, which no command line reaches) breaks the drawing of a transaction on purpose, in three
// ways: a label left off a net that goes on (a split: the layout spike's first real mistake), a power symbol
// on another net's stub (a short: its second; since M8b2-T7 a GND label there), and a pin left off its net
// (its stub taken away). The proof
// must refuse 3 of 3 and name the nets, and the schematic must be exactly as before (its saved bytes), so a
// correct transaction after it gives the same bytes as in a run that never saw the mistake.

#include "DemoProject.hpp"
#include "DrawingSupport.hpp"
#include "perfboard/kicad_sch/EmptyProject.hpp"
#include "perfboard/kicad_sch/SchematicLoader.hpp"
#include "perfboard/kicad_sch/SchematicSaver.hpp"
#include "perfboard/kicad_sch/TransactionRunner.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"

#include <algorithm>
#include <filesystem>
#include <functional>
#include <gtest/gtest.h>
#include <map>
#include <string>
#include <vector>

namespace perfboard::test_schematics {
namespace {

namespace fs = std::filesystem;
using kicad_sch::SchematicLoader;
using kicad_sch::TransactionRunner;
using schematic::DrawEdit;
using schematic::DrawnKind;
using schematic::TransactionReport;

constexpr const char* k_scratchDemo = "ecc83";

// The first added item of this kind and net (M8b2-T7: the step-by-step drawing's wires and junctions have no
// owner, and a net's label may sit at any of its pins).
std::vector<DrawEdit>::iterator FindAdd(std::vector<DrawEdit>& edits, const DrawnKind kind,
                                        const std::string& net)
{
    const auto found = std::ranges::find_if(edits, [&](const DrawEdit& edit) {
        const bool isLabel = kind == DrawnKind::k_LocalLabel && (edit.item.kind == DrawnKind::k_LocalLabel ||
                                                                 edit.item.kind == DrawnKind::k_GlobalLabel);
        return edit.action == DrawEdit::Action::k_Add && (edit.item.kind == kind || isLabel) &&
               edit.item.text == net;
    });
    EXPECT_NE(found, edits.end()) << "no added " << schematic::ToString(kind) << " of " << net;
    return found;
}

struct Mistake
{
    std::string name;
    std::function<void(std::vector<DrawEdit>&)> plant;
    std::vector<std::string> nets; // the nets the refusal must name
};

// The three mistakes, on the edits of SmallTransactions()[1] (R2: pin 1 on SIG, pin 2 on GND).
std::vector<Mistake> Mistakes()
{
    return {
        {"a label left off a net that goes on",
         [](std::vector<DrawEdit>& edits) {
             const auto label = FindAdd(edits, DrawnKind::k_LocalLabel, "SIG");
             if (label != edits.end()) {
                 edits.erase(label);
             }
         },
         {"SIG"}},
        {"a GND label on another net's wire",
         [](std::vector<DrawEdit>& edits) {
             const auto wire = FindAdd(edits, DrawnKind::k_Wire, "SIG");
             if (wire != edits.end()) {
                 // A label the layout does not know (as UndoTest's short): GND shorted to SIG at its wire
                 // end.
                 schematic::DrawnItem label;
                 label.kind = DrawnKind::k_GlobalLabel;
                 label.owner = "test-short";
                 label.text = "GND";
                 label.aNm = wire->item.bNm;
                 edits.push_back(DrawEdit{DrawEdit::Action::k_Add, label, {}, {}});
             }
         },
         {"GND", "SIG"}},
        {"a pin left off its net",
         [](std::vector<DrawEdit>& edits) {
             const auto stub = FindAdd(edits, DrawnKind::k_Wire, "GND"); // R2.2's stub to its power symbol
             if (stub != edits.end()) {
                 edits.erase(stub);
             }
         },
         {"GND"}},
    };
}

TEST(ProofCatchesMistakesTest, RefusesThreeOfThreeAndLeavesTheSchematicAsItWas)
{
    const DemoProject scratch(k_scratchDemo);
    const std::vector<std::string> transactions = SmallTransactions();
    {
        SchematicLoader loader(kicad_sch::MakeEmptyProject(scratch.Beside("project"), "perfboard"));
        TransactionRunner runner(loader);
        ASSERT_TRUE(runner.Run(Transaction(transactions[0])).isAccepted);
        static_cast<void>(kicad_sch::SaveSchematicCopy(loader, scratch.Beside("before")));
        const std::map<std::string, std::string> before = ReadFolder(scratch.Beside("before"));
        const schematic::Design designBefore = runner.GetDesignConst();

        int refused = 0;
        for (const Mistake& mistake : Mistakes()) {
            SCOPED_TRACE(mistake.name);
            runner.SetEditHookForTest(mistake.plant);
            const TransactionReport report = runner.Run(Transaction(transactions[1]));
            ASSERT_FALSE(report.isAccepted) << Describe(report);
            // The proof, or (M8b2-T7, B885: on every push) the needed-junction guard before it.
            const std::string code = report.refusal.value_or(schematic::SchErrorInfo{}).code;
            EXPECT_TRUE(code == schematic::k_proofFailedCode || code == schematic::k_drawingWouldJoinCode)
                << code;
            std::string named = report.refusal.value_or(schematic::SchErrorInfo{}).message + "\n";
            for (const schematic::NetlistFinding& finding : report.findings) {
                named += finding.ToText() + "\n";
            }
            for (const std::string& net : mistake.nets) {
                EXPECT_NE(named.find(net), std::string::npos) << "the findings don't name " << net << ":\n"
                                                              << named;
            }
            refused += report.isAccepted ? 0 : 1;
            EXPECT_EQ(runner.GetRevision(), 1U);
            EXPECT_EQ(runner.GetDesignConst(), designBefore);
            const fs::path after = scratch.Beside("after-" + std::to_string(refused));
            static_cast<void>(kicad_sch::SaveSchematicCopy(loader, after));
            EXPECT_TRUE(ReadFolder(after) == before) << "the schematic changed: " << after;
        }
        EXPECT_EQ(refused, 3);

        // The same transaction, unbroken, is accepted after the three refusals.
        runner.SetEditHookForTest({});
        const TransactionReport report = runner.Run(Transaction(transactions[1]));
        ASSERT_TRUE(report.isAccepted) << Describe(report);
        static_cast<void>(kicad_sch::SaveSchematicCopy(loader, scratch.Beside("after-refusals")));
    }
    // A run that never saw a mistake saves the same bytes: a refused push leaves no trace, not even in the
    // IDs.
    {
        SchematicLoader loader(kicad_sch::MakeEmptyProject(scratch.Beside("project-clean"), "perfboard"));
        TransactionRunner runner(loader);
        ASSERT_TRUE(runner.Run(Transaction(transactions[0])).isAccepted);
        ASSERT_TRUE(runner.Run(Transaction(transactions[1])).isAccepted);
        static_cast<void>(kicad_sch::SaveSchematicCopy(loader, scratch.Beside("clean")));
    }
    EXPECT_TRUE(ReadFolder(scratch.Beside("clean")) == ReadFolder(scratch.Beside("after-refusals")));
}

} // namespace
} // namespace perfboard::test_schematics
