// M8b-T6: small transactions drawn on a new, empty project and put into KiCad through one SCH_COMMIT each,
// then proved (kicad_sch/TransactionRunner.hpp, SchematicEditor.hpp): a resistor and a capacitor on GND and
// +3V3, a part removed, a net renamed, a no-connect mark, a PWR_FLAG; every one accepted with the proof
// equal, the saved copy a fixed point, and the same bytes from two processes of the worker program.

#include "perfboard/kicad_sch/TransactionRunner.hpp"

#include "DemoProject.hpp"
#include "DrawingSupport.hpp"
#include "perfboard/kicad_sch/EmptyProject.hpp"
#include "perfboard/kicad_sch/SchematicErc.hpp"
#include "perfboard/kicad_sch/SchematicLoader.hpp"
#include "perfboard/kicad_sch/SchematicNetlist.hpp"
#include "perfboard/kicad_sch/SchematicSaver.hpp"
#include "perfboard/schematic/DrawnGeometry.hpp"
#include "perfboard/schematic/Netlist.hpp"
#include "perfboard/schematic/NetlistCompare.hpp"

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <gtest/gtest.h>
#include <iostream>
#include <string>
#include <vector>

namespace perfboard::test_schematics {
namespace {

namespace fs = std::filesystem;
using kicad_sch::SchematicLoader;
using kicad_sch::TransactionRunner;
using schematic::TransactionReport;

constexpr const char* k_scratchDemo = "ecc83"; // any demo copy gives a test a scratch folder of its own

void ExpectProvenEqual(SchematicLoader& loader, TransactionRunner& runner)
{
    const schematic::Design drawn = kicad_sch::ReadDesign(loader.GetSchematic());
    // M8b2-T7: a net drawn with local labels has KiCad's "/sheet/" name (Q97 a).
    const schematic::NetlistDiff diff = schematic::CompareNetlists(
        schematic::MakeNetlist(runner.GetDesignConst()), schematic::MakeNetlist(drawn),
        schematic::LocalLabelNetNames(runner.GetLayoutConst(), runner.GetDesignConst()));
    EXPECT_TRUE(diff.IsEqual()) << diff.ToText();
}

TEST(TransactionRunnerTest, SmallTransactionsAreAcceptedAndProved)
{
    const DemoProject scratch(k_scratchDemo);
    const fs::path root = kicad_sch::MakeEmptyProject(scratch.Beside("project"), "perfboard");
    SchematicLoader loader(root);
    TransactionRunner runner(loader);
    std::vector<std::string> lines = {ConnectorFirst()};
    for (const std::string& line : SmallTransactions()) {
        lines.push_back(line);
    }
    for (std::size_t index = 0; index < lines.size(); ++index) {
        const TransactionReport report = runner.Run(Transaction(lines[index]));
        ASSERT_TRUE(report.isAccepted) << "transaction " << index + 1 << ": " << Describe(report);
        EXPECT_EQ(report.revision, index + 1);
        ExpectProvenEqual(loader, runner);
        if (index == 0) {
            // A connector feeds +5V and GND: a PWR_FLAG on each (no power_out pin on either).
            ASSERT_EQ(report.pwrFlags.size(), 2U) << Describe(report);
            EXPECT_EQ(report.pwrFlags[0].reference, "#FLG01");
        }
    }
    const schematic::Design& design = runner.GetDesignConst();
    EXPECT_EQ(design.parts.size(), 4U); // C1, C2, J1, R1 (R2 removed)
    EXPECT_EQ(design.noConnectPins, (std::vector<schematic::PinRef>{{"C2", "2"}}));
    bool hasOut = false;
    for (const schematic::Net& net : design.nets) {
        hasOut = hasOut || net.name == "OUT" || net.name == "/OUT"; // a local label's net: "/OUT"
        EXPECT_NE(net.name, "SIG");
    }
    EXPECT_TRUE(hasOut);

    // ERC runs on the drawing (M8b-T4's RunErc); its counts are shown, not judged (open pins are ERC's to
    // name).
    const schematic::ErcReport erc = kicad_sch::RunErc(loader);
    std::cout << "small transactions ERC: " << erc.errors << " errors, " << erc.warnings << " warnings\n";
    for (const schematic::ErcCount& count : erc.counts) {
        std::cout << "  " << count.type << ": " << count.errors << " errors, " << count.warnings
                  << " warnings\n";
    }

    // A copy saves (the two-process test below checks its bytes and that it is a fixed point).
    const kicad_sch::SavedCopy saved = kicad_sch::SaveSchematicCopy(loader, scratch.Beside("A"));
    EXPECT_TRUE(saved.olderSheets.empty());
}

// A renamed net: its labels carry the new name (M8b2-T7: the net is drawn again).
TEST(TransactionRunnerTest, RenamingANetChangesItsLabels)
{
    const DemoProject scratch(k_scratchDemo);
    SchematicLoader loader(kicad_sch::MakeEmptyProject(scratch.Beside("project"), "perfboard"));
    TransactionRunner runner(loader);
    ASSERT_TRUE(runner.Run(Transaction(SmallTransactions()[0])).isAccepted);
    const TransactionReport renamed = runner.Run(
        Transaction(Line({R"({"op_id":"rename","name_net":{"old_name":"SIG","new_name":"OUT"}})"})));
    ASSERT_TRUE(renamed.isAccepted) << Describe(renamed);
    ExpectProvenEqual(loader, runner);
    const schematic::Design drawn = kicad_sch::ReadDesign(loader.GetSchematic());
    bool hasOut = false;
    for (const schematic::Net& net : drawn.nets) {
        hasOut = hasOut || net.name == "OUT" || net.name == "/OUT"; // a local label's net: "/OUT"
    }
    EXPECT_TRUE(hasOut);
}

// B527 (M8b2-T6a-1, T2.9 A19): sheet file names are made safe for a file system and unique, cases folded. Two
// sheets whose names differ only by case, and two that differ only by a character a file system refuses, each
// get a file of their own.
TEST(TransactionRunnerTest, SheetFileNamesAreSafeAndUniqueWhateverTheirCase)
{
    const DemoProject scratch(k_scratchDemo);
    SchematicLoader loader(kicad_sch::MakeEmptyProject(scratch.Beside("project"), "perfboard"));
    TransactionRunner runner(loader);
    const TransactionReport report = runner.Run(Transaction(Line(
        {R"({"op_id":"a","add_sheet":{"name":"Power"}})", R"({"op_id":"b","add_sheet":{"name":"power"}})",
         R"({"op_id":"c","add_sheet":{"name":"a:b"}})", R"({"op_id":"d","add_sheet":{"name":"a?b"}})"})));
    ASSERT_TRUE(report.isAccepted) << Describe(report);
    const kicad_sch::SavedCopy saved = kicad_sch::SaveSchematicCopy(loader, scratch.Beside("copy"));
    std::vector<std::string> sheets;
    for (const std::string& file : saved.files) {
        if (file.ends_with(".kicad_sch") && file != "perfboard.kicad_sch") {
            sheets.push_back(file);
        }
    }
    EXPECT_EQ(sheets, (std::vector<std::string>{"Power.kicad_sch", "a_b.kicad_sch", "a_b_2.kicad_sch",
                                                "power_2.kicad_sch"}));
}

// The worker program, run twice in two processes on the same file, saves the same bytes; and its copy, opened
// and saved again, is a fixed point.
TEST(TransactionRunnerTest, TwoProcessesSaveTheSameBytes)
{
    const DemoProject scratch(k_scratchDemo);
    const fs::path transactions = scratch.Beside("small.jsonl");
    {
        std::ofstream out(transactions, std::ios::binary);
        out << "# M8b-T6's small transactions\n" << ConnectorFirst() << "\n";
        for (const std::string& line : SmallTransactions()) {
            out << line << "\n";
        }
    }
    for (const char* run : {"one", "two"}) {
        const std::string command =
            std::format("PERFBOARD_ENGINE_DATA='{}' '{}' run new '{}' --save-copy '{}' > '{}' 2>&1",
                        scratch.Beside(std::string("data-") + run).string(), WorkerProgram().string(),
                        transactions.string(), scratch.Beside(run).string(),
                        scratch.Beside(std::string(run) + ".out").string());
        // A second process of the worker, by a shell line of our own (no input from outside the test).
        // NOLINTNEXTLINE(cert-env33-c,concurrency-mt-unsafe): one process at a time, on the test's own files.
        ASSERT_EQ(std::system(command.c_str()), 0) << ReadFile(scratch.Beside(std::string(run) + ".out"));
    }
    // The JSON lines are the same; the "saved:" line names each run's own folder.
    const auto jsonLines = [](const std::string& text) {
        std::string lines;
        std::size_t start = 0;
        while (start < text.size()) {
            const std::size_t end = std::min(text.find('\n', start), text.size());
            if (text[start] == '{') {
                lines += text.substr(start, end - start) + "\n";
            }
            start = end + 1;
        }
        return lines;
    };
    EXPECT_EQ(jsonLines(ReadFile(scratch.Beside("one.out"))), jsonLines(ReadFile(scratch.Beside("two.out"))));
    EXPECT_TRUE(ReadFolder(scratch.Beside("one")) == ReadFolder(scratch.Beside("two")));
    const std::string out = ReadFile(scratch.Beside("one.out"));
    EXPECT_EQ(out.find(R"("accepted":false)"), std::string::npos) << out;

    SchematicLoader loader(scratch.Beside("one") / "perfboard.kicad_sch");
    static_cast<void>(kicad_sch::SaveSchematicCopy(loader, scratch.Beside("again")));
    EXPECT_TRUE(ReadFolder(scratch.Beside("one")) == ReadFolder(scratch.Beside("again")));
}

} // namespace
} // namespace perfboard::test_schematics
