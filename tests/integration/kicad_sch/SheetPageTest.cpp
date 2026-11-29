// M8b2-T6a-1b's last step (Q103 a): the worker writes the page the layout chose for a sheet as KiCad's own
// paper (kicad_sch::SetSheetPages), so the saved file carries it and KiCad opens the sheet with that frame.
// Only a sheet whose page the layout changed gets a paper; every other sheet keeps the one it has, and a
// transaction drawn step by step that does not grow a page (M8b2-T7) touches none; a sheet gone from the
// schematic with its page is skipped (B873 item 3). Read from the saved sheet files, as KiCad wrote them.

#include "DemoProject.hpp"
#include "DrawingSupport.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad_sch/EmptyProject.hpp"
#include "perfboard/kicad_sch/SchematicLoader.hpp"
#include "perfboard/kicad_sch/SchematicSaver.hpp"
#include "perfboard/kicad_sch/SchematicSheets.hpp"
#include "perfboard/kicad_sch/TransactionRunner.hpp"
#include "perfboard/schematic/SExpression.hpp"
#include "perfboard/schematic/SchematicLayout.hpp"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <gtest/gtest.h>
#include <sstream>
#include <string>

namespace perfboard::test_schematics {
namespace {

namespace fs = std::filesystem;
using kicad_sch::SchematicLoader;
using kicad_sch::TransactionRunner;

constexpr const char* k_scratchDemo = "ecc83"; // any demo copy gives a test a scratch folder of its own

// The paper a saved sheet file names: "(paper \"A2\")" gives "A2"; empty when there is none.
std::string PaperOf(const fs::path& sheet)
{
    std::ostringstream text;
    text << std::ifstream(sheet).rdbuf();
    const schematic::SNode root = schematic::ParseSExpression(text.str());
    const auto paper = std::ranges::find_if(
        root.children, [](const schematic::SNode& one) { return one.GetHead() == "paper"; });
    return paper == root.children.end() || paper->children.size() < 2 ? std::string()
                                                                      : paper->children[1].text;
}

struct Papers
{
    std::string root;
    std::string power;
};

// A new empty project with a sheet "power" holding one resistor.
struct Project
{
    DemoProject scratch{k_scratchDemo};
    SchematicLoader loader{kicad_sch::MakeEmptyProject(scratch.Beside("project"), "perfboard")};
    TransactionRunner runner{loader};

    void Run(const std::string& line)
    {
        const schematic::TransactionReport report = runner.Run(Transaction(line));
        ASSERT_TRUE(report.isAccepted) << Describe(report);
        EXPECT_TRUE(report.pageNotes.empty()) << "a page that holds the new parts does not change";
    }
    Papers Saved(const std::string& name)
    {
        const kicad_sch::SavedCopy copy = kicad_sch::SaveSchematicCopy(loader, scratch.Beside(name));
        return Papers{PaperOf(copy.rootSheet), PaperOf(copy.folder / "power.kicad_sch")};
    }
};

std::string AddResistorOn(const std::string& opId, const std::string& sheet)
{
    return std::format(R"({{"op_id":"{}","add_symbol":{{"refdes_prefix":"R","symbol_text":{},)"
                       R"("sheet":"{}","fields":{{"Value":"10k"}}}}}})",
                       opId, JsonQuote(ResistorText()), sheet);
}

TEST(SheetPageTest, TheSavedFileCarriesThePaperTheLayoutChose)
{
    Project project;
    project.Run(Line({R"({"op_id":"s","add_sheet":{"name":"power"}})", AddResistorOn("r", "power")}));
    const Papers made = project.Saved("A");
    // B869 (M8b2-T6b): every page the worker makes is A3, the drawing's own page, not KiCad's new A4.
    EXPECT_EQ(made.root, "A3");
    EXPECT_EQ(made.power, "A3");

    // The layout puts "power" on A2: its file says A2; the root page, not changed, keeps its paper.
    const schematic::SchematicLayout plain = project.runner.GetLayoutConst();
    schematic::SchematicLayout onA2 = plain;
    schematic::SetPageOfSheet(onA2, "power", schematic::PageSize::k_A2);
    kicad_sch::SetSheetPages(project.loader.GetSchematic(), plain, onA2);
    const Papers grown = project.Saved("B");
    EXPECT_EQ(grown.power, "A2");
    EXPECT_EQ(grown.root, made.root);

    // A transaction drawn step by step that fits changes no page: A2 stays.
    project.Run(Line({AddResistorOn("r2", "power")}));
    EXPECT_EQ(project.Saved("C").power, "A2");

    // Back to A3 when the layout says so; A1 by its name.
    kicad_sch::SetSheetPages(project.loader.GetSchematic(), onA2, plain);
    EXPECT_EQ(project.Saved("D").power, "A3");
    schematic::SchematicLayout onA1 = plain;
    schematic::SetPageOfSheet(onA1, "power", schematic::PageSize::k_A1);
    kicad_sch::SetSheetPages(project.loader.GetSchematic(), plain, onA1);
    const Papers biggest = project.Saved("E");
    EXPECT_EQ(biggest.power, "A1");
    EXPECT_EQ(biggest.root, made.root);

    // A sheet the schematic does not have is refused by its name.
    schematic::SchematicLayout unknown = plain;
    schematic::SetPageOfSheet(unknown, "radio", schematic::PageSize::k_A2);
    try {
        kicad_sch::SetSheetPages(project.loader.GetSchematic(), plain, unknown);
        ADD_FAILURE() << "an unknown sheet was not refused";
    } catch (const core::EngineException& error) {
        EXPECT_EQ(error.GetCode(), core::ErrorCode::k_NotFound) << error.what();
    }
    // B873 item 3: a sheet with a page only in the layout before, which the schematic no longer has, is gone
    // with its page: skipped, every other paper as it was.
    schematic::SchematicLayout gone = plain;
    schematic::SetPageOfSheet(gone, "radio", schematic::PageSize::k_A2);
    EXPECT_NO_THROW(kicad_sch::SetSheetPages(project.loader.GetSchematic(), gone, plain));
    EXPECT_EQ(project.Saved("F").power, biggest.power);
}

} // namespace
} // namespace perfboard::test_schematics
