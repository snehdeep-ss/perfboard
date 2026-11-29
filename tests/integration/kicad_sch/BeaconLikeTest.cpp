// M8b-T6: the beacon-like reference design (tests/schematics/beacon-like/, BACKLOG B520), a cut of KiCad's
// demo royalblue54L_feather made by scripts/beacon-like.py from the demo's own netlist, drawn from nothing by
// its transactions (kicad_sch/TransactionRunner.hpp): every transaction is accepted, so the proof is equal
// after every one (100 %, the M8b plan's exit check 4, its proof part), and the design at the end is the
// script's expected netlist. The saved copy is a fixed point. ERC's counts are shown (exit check 4's ERC part
// is judged at M8b-T10).

#include "DemoProject.hpp"
#include "DrawingSupport.hpp"
#include "perfboard/kicad_sch/EmptyProject.hpp"
#include "perfboard/kicad_sch/SchematicErc.hpp"
#include "perfboard/kicad_sch/SchematicLoader.hpp"
#include "perfboard/kicad_sch/SchematicNetlist.hpp"
#include "perfboard/kicad_sch/SchematicSaver.hpp"
#include "perfboard/kicad_sch/TransactionRunner.hpp"
#include "perfboard/schematic/DrawnGeometry.hpp"
#include "perfboard/schematic/Netlist.hpp"
#include "perfboard/schematic/NetlistCompare.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::test_schematics {
namespace {

namespace fs = std::filesystem;

constexpr const char* k_scratchDemo = "ecc83";

fs::path BeaconFolder()
{
    return fs::path(PERFBOARD_REPO_ROOT) / "tests/schematics/beacon-like";
}

std::vector<std::string> TransactionLines()
{
    std::ifstream in(BeaconFolder() / "transactions.jsonl", std::ios::binary);
    std::vector<std::string> lines;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.front() != '#') {
            lines.push_back(line);
        }
    }
    return lines;
}

// The net of a pin in the design, or "no net".
std::string NetOf(const schematic::Design& design, const schematic::PinRef& pin)
{
    for (const schematic::Net& net : design.nets) {
        if (std::ranges::find(net.pins, pin) != net.pins.end()) {
            return net.name;
        }
    }
    return "no net";
}

// The proof takes no name for a net with no name (Q99). So check it here: each such net is drawn under
// KiCad's own name ("Net-(...)") or under its own engine name (as a label shows it, after any sheet path),
// never under another net's name.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the intended design, then the drawn one, as the proof
void ExpectUnnamedNetsDrawnUnderNoOtherName(const schematic::Design& intended, const schematic::Design& drawn,
                                            const std::size_t transaction)
{
    for (const schematic::Net& net : intended.nets) {
        if (!schematic::IsEngineNetName(net.name) || net.pins.empty()) {
            continue;
        }
        const std::string drawnName = NetOf(drawn, net.pins.front());
        const std::string_view base = std::string_view(drawnName).substr(drawnName.rfind('/') + 1);
        EXPECT_TRUE(drawnName.starts_with("Net-(") || base == net.name)
            << "transaction " << transaction << ": " << net.name << " is drawn as " << drawnName;
    }
}

TEST(BeaconLikeTest, IsDrawnFromNothingWithTheProofEqualAfterEveryTransaction)
{
    const std::vector<std::string> lines = TransactionLines();
    ASSERT_GE(lines.size(), 8U);
    const DemoProject scratch(k_scratchDemo);
    {
        kicad_sch::SchematicLoader loader(kicad_sch::MakeEmptyProject(scratch.Beside("project"), "beacon"));
        kicad_sch::TransactionRunner runner(loader);
        std::size_t proven = 0;
        for (std::size_t index = 0; index < lines.size(); ++index) {
            const schematic::TransactionReport report = runner.Run(Transaction(lines[index]));
            ASSERT_TRUE(report.isAccepted) << "transaction " << index + 1 << ": " << Describe(report);
            // The runner proved it; prove it once more from outside, on KiCad's netlist as it is now (the
            // intended side as the proof takes it: its 11 nets with no name may be drawn under any name,
            // Q99; since M8b2-T7 a net drawn with local labels under KiCad's "/sheet/" name, Q97 a).
            const schematic::NetlistDiff diff = schematic::CompareNetlists(
                schematic::MakeIntendedNetlist(runner.GetDesignConst()),
                schematic::MakeNetlist(kicad_sch::ReadDesign(loader.GetSchematic())),
                schematic::LocalLabelNetNames(runner.GetLayoutConst(), runner.GetDesignConst()));
            EXPECT_TRUE(diff.IsEqual()) << "transaction " << index + 1 << ":\n" << diff.ToText();
            ExpectUnnamedNetsDrawnUnderNoOtherName(runner.GetDesignConst(),
                                                   kicad_sch::ReadDesign(loader.GetSchematic()), index + 1);
            if (diff.IsEqual()) {
                ++proven;
            }
        }
        EXPECT_EQ(proven, lines.size()) << "the proof equal after every transaction";
        const schematic::Design& design = runner.GetDesignConst();
        std::cout << "beacon-like: " << lines.size() << " transactions, " << design.parts.size() << " parts, "
                  << design.sheets.size() << " sheets, " << design.nets.size() << " nets; proof equal after "
                  << proven << " of " << lines.size() << "\n";
        EXPECT_EQ(schematic::ToCanonicalText(schematic::MakeNetlist(design)),
                  ReadFile(BeaconFolder() / "expected-netlist.txt"));

        // ERC on the drawing as it ends (M8b-T4's RunErc): shown, not judged here (exit check 4's ERC part is
        // judged at M8b-T10).
        const schematic::ErcReport erc = kicad_sch::RunErc(loader);
        std::cout << "beacon-like ERC: " << erc.errors << " errors, " << erc.warnings << " warnings\n";
        for (const schematic::ErcCount& count : erc.counts) {
            std::cout << "  " << count.type << ": " << count.errors << " errors, " << count.warnings
                      << " warnings\n";
        }
        for (const schematic::ErcFinding& finding : erc.findings) {
            if (finding.severity != schematic::ErcSeverity::k_Error) {
                continue;
            }
            std::cout << "  error " << finding.type << ":";
            for (const schematic::ErcItem& item : finding.items) {
                if (item.kind == schematic::ErcItemKind::k_Pin) {
                    std::cout << " " << item.ref << "." << item.pin << " on "
                              << NetOf(design, {item.ref, item.pin});
                } else {
                    std::cout << " " << item.description;
                }
            }
            std::cout << "\n";
        }
        static_cast<void>(kicad_sch::SaveSchematicCopy(loader, scratch.Beside("A")));
    }
    // The saved copy is a fixed point: opened and saved again, the same bytes (exit check 2's first part).
    kicad_sch::SchematicLoader copy(scratch.Beside("A") / "beacon.kicad_sch");
    static_cast<void>(kicad_sch::SaveSchematicCopy(copy, scratch.Beside("B")));
    EXPECT_TRUE(ReadFolder(scratch.Beside("A")) == ReadFolder(scratch.Beside("B")));
}

// The M8b plan's exit check 4 by the worker's `run` (M8b-T7): the design from nothing in a second process,
// every transaction accepted (the session proves each before it stays: the proof equal after every one, 100
// %), one journal entry each; ERC on the saved copy, by type: shown, not judged (B529: not 0 errors today).
TEST(BeaconLikeTest, IsDrawnByTheWorkersRunWithEveryTransactionProved)
{
    const std::vector<std::string> lines = TransactionLines();
    const DemoProject scratch(k_scratchDemo);
    const fs::path journal = scratch.Beside("beacon.journal");
    ASSERT_EQ(RunWorker({"run", "new", (BeaconFolder() / "transactions.jsonl").string(), "--journal",
                         journal.string(), "--save-copy", scratch.Beside("A").string()},
                        scratch.Beside("data"), scratch.Beside("run.out")),
              0)
        << ReadFile(scratch.Beside("run.out"));
    const std::string out = ReadFile(scratch.Beside("run.out"));
    std::size_t answers = 0;
    std::size_t proved = 0;
    for (std::size_t start = 0; start < out.size();) {
        const std::size_t end = std::min(out.find('\n', start), out.size());
        const std::string_view line = std::string_view(out).substr(start, end - start);
        if (line.starts_with("{")) {
            ++answers;
            if (line.find(R"("accepted":true)") != std::string_view::npos) {
                ++proved;
            }
        }
        start = end + 1;
    }
    EXPECT_EQ(answers, lines.size());
    EXPECT_EQ(proved, lines.size()) << out;
    std::size_t entries = 0;
    for (const char c : ReadFile(journal)) {
        if (c == '\n') {
            ++entries;
        }
    }
    EXPECT_EQ(entries, lines.size() + 1); // the header and one entry each
    std::cout << "exit check 4 by run: " << lines.size() << " transactions, the proof equal after " << proved
              << " of " << answers << "\n";

    kicad_sch::SchematicLoader copy(scratch.Beside("A") / "perfboard.kicad_sch");
    const schematic::ErcReport erc = kicad_sch::RunErc(copy);
    std::cout << "exit check 4 by run, ERC on the saved copy (shown, B529): " << erc.errors << " errors, "
              << erc.warnings << " warnings\n";
    for (const schematic::ErcCount& count : erc.counts) {
        if (count.errors > 0) {
            std::cout << "  " << count.type << ": " << count.errors << " errors\n";
        }
    }
    for (const schematic::ErcSkippedCheck& skipped : erc.engineSkippedRules) {
        std::cout << "  skipped by the engine: " << skipped.type << "\n";
    }
}

} // namespace
} // namespace perfboard::test_schematics
