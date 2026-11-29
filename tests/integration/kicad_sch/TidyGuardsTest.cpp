// M8b2-T6b's guards and new items on the readable drawing's push (T2.10 rules 1 to 5 of
// docs/plan/milestones/M8b2-readable-drawing.md), on the beacon-like design laid out and drawn by
// TransactionRunner::DrawLayout:
// - the two new planted mistakes (rule 5), each stopped by its own guard with its own answer: a wire of
//   another net over a pin end by the needed-junction guard (DRAWING_WOULD_JOIN, the point and both nets
//   named, the schematic as it was); two nets' wires along each other by K8's guard (INTERNAL naming both
//   nets; a new project that replays the transactions draws the same bytes as a run that never saw it).
//   Part 1's three planted mistakes stay ProofCatchesMistakesTest's: the same proof code;
// - the proof's name rule (rule 3): a wrong name on a net drawn with local labels is still found, and the
//   push is taken back (the saved bytes as before);
// - every turn and mirror of a symbol with no symmetry: KiCad's pin ends and body box where the layout's pin
//   math says (rule 1, K9);
// - a transaction after the readable drawing is drawn step by step by the same rules (M8b2-T7; B594's
//   refusal is gone with part 1's plain method);
// - `--check-overlaps` (rule 4): the count is in the answer only when asked.

#include "DemoProject.hpp"
#include "DrawingSupport.hpp"
#include "TidyDrawingSupport.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad_sch/DrawingCompare.hpp"
#include "perfboard/kicad_sch/EmptyProject.hpp"
#include "perfboard/kicad_sch/ProjectFolder.hpp"
#include "perfboard/kicad_sch/SchematicLoader.hpp"
#include "perfboard/kicad_sch/SchematicSaver.hpp"
#include "perfboard/kicad_sch/TransactionRunner.hpp"
#include "perfboard/schematic/SchematicGeometry.hpp"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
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

// The beacon-like design drawn by its transactions in a new project of `scratch`.
struct Beacon
{
    explicit Beacon(const fs::path& folder)
        : loader(kicad_sch::MakeEmptyProject(folder, "perfboard")), runner(loader)
    {
        const RunCount count = RunLines(runner, TransactionLines(BeaconFolder()));
        EXPECT_EQ(count.refused, 0);
    }
    std::map<std::string, std::string> Saved(const fs::path& folder)
    {
        static_cast<void>(kicad_sch::SaveSchematicCopy(loader, folder));
        return ReadFolder(folder);
    }

    SchematicLoader loader;
    TransactionRunner runner;
};

std::string Text(const schematic::TransactionReport& report)
{
    return report.refusal ? report.refusal->code + ": " + report.refusal->message : std::string("no refusal");
}

TEST(TidyGuardsTest, AWireOverAnotherNetsPinEndIsRefusedAsDrawingWouldJoin)
{
    const kicad_sch::TemporaryFolder scratch;
    Beacon beacon(scratch.GetPathConst() / "project");
    const std::map<std::string, std::string> before = beacon.Saved(scratch.GetPathConst() / "before");
    const schematic::DrawResult laidOut = LayOutEveryPage(beacon.runner);
    ASSERT_FALSE(laidOut.refusal);
    std::vector<std::string> nets;
    beacon.runner.SetEditHookForTest([&](std::vector<DrawEdit>& edits) {
        PlantWireOverPinEnd(edits, laidOut.layoutAfter, beacon.runner.GetDesignConst(),
                            beacon.runner.GetSymbolTextsConst(), nets);
    });
    const schematic::TransactionReport refused = beacon.runner.DrawLayout(laidOut);
    ASSERT_FALSE(refused.isAccepted);
    EXPECT_EQ(refused.refusal.value_or(schematic::SchErrorInfo{}).code, schematic::k_drawingWouldJoinCode)
        << Text(refused);
    ASSERT_EQ(nets.size(), 2U);
    for (const std::string& net : nets) {
        EXPECT_NE(Text(refused).find(net), std::string::npos) << net << " is not named: " << Text(refused);
    }
    EXPECT_NE(Text(refused).find(" nm on "), std::string::npos)
        << "the point is not named: " << Text(refused);
    EXPECT_TRUE(beacon.Saved(scratch.GetPathConst() / "after") == before) << "the schematic changed";

    // The same layout with no mistake is drawn.
    beacon.runner.SetEditHookForTest({});
    EXPECT_TRUE(beacon.runner.DrawLayout(laidOut).isAccepted);
}

TEST(TidyGuardsTest, TwoNetsWiresAlongEachOtherAreStoppedByTheCleanUpGuard)
{
    const kicad_sch::TemporaryFolder scratch;
    {
        Beacon beacon(scratch.GetPathConst() / "project");
        const schematic::DrawResult laidOut = LayOutEveryPage(beacon.runner);
        ASSERT_FALSE(laidOut.refusal);
        std::vector<std::string> nets;
        beacon.runner.SetEditHookForTest([&](std::vector<DrawEdit>& edits) {
            PlantWiresAlongEachOther(edits, beacon.runner.GetDesignConst(), nets);
        });
        try {
            static_cast<void>(beacon.runner.DrawLayout(laidOut));
            ADD_FAILURE() << "KiCad's clean-up merged two nets' wires and nothing was said";
        } catch (const core::EngineException& error) {
            EXPECT_EQ(error.GetCode(), core::ErrorCode::k_Internal) << error.what();
            const std::string message = error.what();
            EXPECT_NE(message.find("the clean-up merged wires of nets"), std::string::npos) << message;
            for (const std::string& net : nets) {
                EXPECT_NE(message.find(net), std::string::npos) << net << " is not named: " << message;
            }
        }
    }
    // The schematic is no longer the design's: the session's answer is a replay into a new project (T2.10
    // rule 2). Replayed with no mistake, it draws the same bytes as a run that never saw it.
    std::map<std::string, std::string> replayed;
    {
        Beacon again(scratch.GetPathConst() / "replayed");
        ASSERT_TRUE(again.runner.DrawLayout(LayOutEveryPage(again.runner)).isAccepted);
        replayed = again.Saved(scratch.GetPathConst() / "replayed-copy");
    }
    Beacon clean(scratch.GetPathConst() / "clean");
    ASSERT_TRUE(clean.runner.DrawLayout(LayOutEveryPage(clean.runner)).isAccepted);
    EXPECT_TRUE(clean.Saved(scratch.GetPathConst() / "clean-copy") == replayed);
}

TEST(TidyGuardsTest, AWrongNameOnANetDrawnWithLocalLabelsIsFound)
{
    const kicad_sch::TemporaryFolder scratch;
    Beacon beacon(scratch.GetPathConst() / "project");
    const std::map<std::string, std::string> before = beacon.Saved(scratch.GetPathConst() / "before");
    const schematic::DrawResult laidOut = LayOutEveryPage(beacon.runner);
    ASSERT_FALSE(laidOut.refusal);
    std::string net;
    beacon.runner.SetEditHookForTest([&](std::vector<DrawEdit>& edits) {
        PlantWrongLocalName(edits, beacon.runner.GetDesignConst(), net);
    });
    const schematic::TransactionReport refused = beacon.runner.DrawLayout(laidOut);
    ASSERT_FALSE(refused.isAccepted);
    EXPECT_EQ(refused.refusal.value_or(schematic::SchErrorInfo{}).code, schematic::k_proofFailedCode)
        << Text(refused);
    ASSERT_FALSE(refused.findings.empty());
    EXPECT_EQ(refused.findings.front().kind, schematic::NetlistFindingKind::k_NetNameDiffers)
        << refused.findings.front().ToText();
    EXPECT_NE(refused.findings.front().ToText().find(net), std::string::npos)
        << refused.findings.front().ToText();
    EXPECT_TRUE(beacon.Saved(scratch.GetPathConst() / "after") == before) << "the schematic changed";
}

TEST(TidyGuardsTest, EveryTurnAndMirrorPutsThePinsWhereTheLayoutSays)
{
    const kicad_sch::TemporaryFolder scratch;
    SchematicLoader loader(kicad_sch::MakeEmptyProject(scratch.GetPathConst() / "project", "perfboard"));
    TransactionRunner runner(loader);
    constexpr int k_forms = 8;
    std::vector<std::string> ops;
    ops.reserve(k_forms);
    for (int index = 0; index < k_forms; ++index) {
        ops.push_back(AddSymbol(std::format("u{}", index), "U", OddText()));
    }
    ASSERT_TRUE(runner.Run(Transaction(Line(ops))).isAccepted);
    // Each part takes one of the eight forms where the plain drawing put it.
    schematic::DrawResult turned;
    turned.layoutAfter = runner.GetLayoutConst();
    std::map<std::string, schematic::SymbolTurn> turnOf;
    int form = 0;
    for (schematic::PartPlacement& part : turned.layoutAfter.parts) {
        part.turn = schematic::SymbolTurn{form % 4, form >= 4};
        turnOf[part.refdes] = part.turn;
        ++form;
    }
    for (schematic::DrawnItem& item : turned.layoutAfter.items) {
        if (item.kind == schematic::DrawnKind::k_Symbol) {
            item.turn = turnOf.at(item.owner);
        }
    }
    schematic::SortLayout(turned.layoutAfter);
    const schematic::TransactionReport drawn = runner.DrawLayout(turned);
    ASSERT_TRUE(drawn.isAccepted) << Text(drawn);
    const kicad_sch::DrawingCompare compare =
        kicad_sch::CompareDrawing(loader.GetSchematic(), runner.GetLayoutConst(), runner.GetDesignConst(),
                                  runner.GetSymbolTextsConst());
    EXPECT_EQ(compare.symbolsCompared, 8);
    EXPECT_EQ(compare.pinsCompared, 24);
    EXPECT_EQ(compare.pinsOff, std::vector<std::string>{});
    EXPECT_EQ(compare.bodiesNotHeld, std::vector<std::string>{});
}

// B594 (M8b2-T7): a transaction after the readable drawing is drawn step by step, never refused: accepted
// with its guards and the proof, and no part drawn before moves.
TEST(TidyGuardsTest, ATransactionAfterTheReadableDrawingIsDrawnStepByStep)
{
    const kicad_sch::TemporaryFolder scratch;
    Beacon beacon(scratch.GetPathConst() / "project");
    ASSERT_TRUE(beacon.runner.DrawLayout(LayOutEveryPage(beacon.runner)).isAccepted);
    const std::vector<schematic::PartPlacement> before = beacon.runner.GetLayoutConst().parts;
    const schematic::TransactionReport report =
        beacon.runner.Run(Transaction(Line({AddSymbol("r", "R", ResistorText())})));
    ASSERT_TRUE(report.isAccepted) << Text(report);
    for (const schematic::PartPlacement& part : before) {
        EXPECT_NE(std::ranges::find(beacon.runner.GetLayoutConst().parts, part),
                  beacon.runner.GetLayoutConst().parts.end())
            << part.refdes << " moved";
    }
}

TEST(TidyGuardsTest, TheOverlapCountIsInTheAnswerOnlyWhenAsked)
{
    const kicad_sch::TemporaryFolder scratch;
    SchematicLoader loader(kicad_sch::MakeEmptyProject(scratch.GetPathConst() / "project", "perfboard"));
    TransactionRunner runner(loader);
    const std::vector<std::string> transactions = SmallTransactions();
    const schematic::TransactionReport plain = runner.Run(Transaction(transactions[0]));
    ASSERT_TRUE(plain.isAccepted) << Text(plain);
    EXPECT_FALSE(plain.overlapPairs.has_value());
    runner.SetOverlapCheck(true);
    const schematic::TransactionReport checked = runner.Run(Transaction(transactions[1]));
    ASSERT_TRUE(checked.isAccepted) << Text(checked);
    ASSERT_TRUE(checked.overlapPairs.has_value());
    EXPECT_GE(checked.overlapPairs.value_or(-1), 0);
    EXPECT_NE(Describe(checked).find("\"overlaps\":"), std::string::npos) << Describe(checked);
    EXPECT_EQ(Describe(plain).find("\"overlaps\""), std::string::npos) << Describe(plain);
}

// The worker's `run --check-overlaps` (T2.10 rule 4): every accepted transaction's answer has the count.
TEST(TidyGuardsTest, TheWorkersRunChecksOverlapsWhenAsked)
{
    const kicad_sch::TemporaryFolder scratch;
    const fs::path requests = scratch.GetPathConst() / "requests.jsonl";
    {
        std::ofstream out(requests);
        out << SmallTransactions()[0] << "\n";
    }
    const fs::path output = scratch.GetPathConst() / "run.out";
    ASSERT_EQ(RunWorker({"run", "new", requests.string(), "--check-overlaps"},
                        scratch.GetPathConst() / "data", output),
              0)
        << ReadFile(output);
    EXPECT_NE(ReadFile(output).find("\"overlaps\":"), std::string::npos) << ReadFile(output);
    const fs::path without = scratch.GetPathConst() / "run-without.out";
    ASSERT_EQ(RunWorker({"run", "new", requests.string()}, scratch.GetPathConst() / "data2", without), 0)
        << ReadFile(without);
    EXPECT_EQ(ReadFile(without).find("\"overlaps\""), std::string::npos) << ReadFile(without);
}

} // namespace
} // namespace perfboard::test_schematics
