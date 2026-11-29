// M8b2-T6a-1b step D3: the worker sets KiCad's visible flag of each field from a part's shown marks once it
// has one (the Reference always, the Value by its mark, each user field by its own); a part never marked
// keeps its library's flags and a new user field is hidden, as before D3. A SetFields that only changes a
// mark changes the flags; fields are placed again only when the set of visible fields changes, and only when
// KiCad auto-placed them; a failed proof puts the fields back; the design read back from the drawing
// (kicad_sch's ReadDesign) gives the same marks. Flags and places are read from the saved sheet file, as
// KiCad wrote it.

#include "DemoProject.hpp"
#include "DrawingSupport.hpp"
#include "perfboard/kicad_sch/EmptyProject.hpp"
#include "perfboard/kicad_sch/SchematicLoader.hpp"
#include "perfboard/kicad_sch/SchematicNetlist.hpp"
#include "perfboard/kicad_sch/SchematicSaver.hpp"
#include "perfboard/kicad_sch/TransactionRunner.hpp"
#include "perfboard/schematic/SExpression.hpp"

#include <algorithm>
#include <filesystem>
#include <format>
#include <fstream>
#include <gtest/gtest.h>
#include <map>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace perfboard::test_schematics {
namespace {

namespace fs = std::filesystem;
using kicad_sch::SchematicLoader;
using kicad_sch::TransactionRunner;
using schematic::SNode;

constexpr const char* k_scratchDemo = "ecc83"; // any demo copy gives a test a scratch folder of its own

const SNode* Child(const SNode& list, const std::string_view head)
{
    const auto found =
        std::ranges::find_if(list.children, [head](const SNode& one) { return one.GetHead() == head; });
    return found == list.children.end() ? nullptr : &*found;
}

// Whether a (property ...) is hidden: (hide yes) in it, as KiCad 9 writes it, or in its effects (older
// files).
bool IsHidden(const SNode& property)
{
    const auto isYes = [](const SNode* hide) {
        return hide != nullptr && hide->children.size() >= 2 && hide->children[1].text == "yes";
    };
    const SNode* effects = Child(property, "effects");
    return isYes(Child(property, "hide")) || (effects != nullptr && isYes(Child(*effects, "hide")));
}

// One field of a placed symbol in the file: shown or not, and where it stands from the symbol's origin.
struct FieldInFile
{
    bool isShown = false;
    std::string at; // "dx dy" from the symbol's (at), as text: a place that moved differs

    bool operator==(const FieldInFile&) const = default;
};

double Number(const SNode& atom)
{
    return std::stod(atom.text);
}

// The placed symbols of a saved sheet, by "reference/unit" ("R1/1"): each field by its name.
std::map<std::string, std::map<std::string, FieldInFile>> FieldsInFile(const fs::path& sheet)
{
    std::ostringstream text;
    text << std::ifstream(sheet).rdbuf();
    const SNode root = schematic::ParseSExpression(text.str());
    std::map<std::string, std::map<std::string, FieldInFile>> placed;
    for (const SNode& symbol : root.children) {
        const SNode* symbolAt = Child(symbol, "at");
        if (symbol.GetHead() != "symbol" || Child(symbol, "lib_id") == nullptr || symbolAt == nullptr) {
            continue; // the lib_symbols' own symbols have no lib_id
        }
        const SNode* unit = Child(symbol, "unit");
        std::map<std::string, FieldInFile> fields;
        std::string reference;
        for (const SNode& property : symbol.children) {
            if (property.GetHead() != "property" || property.children.size() < 3) {
                continue;
            }
            const SNode* at = Child(property, "at");
            const std::string place =
                at == nullptr
                    ? std::string()
                    : std::format("{:.4f} {:.4f}", Number(at->children[1]) - Number(symbolAt->children[1]),
                                  Number(at->children[2]) - Number(symbolAt->children[2]));
            fields[property.children[1].text] = FieldInFile{!IsHidden(property), place};
            if (property.children[1].text == "Reference") {
                reference = property.children[2].text;
            }
        }
        placed[std::format("{}/{}", reference, unit == nullptr ? std::string("1") : unit->children[1].text)] =
            fields;
    }
    return placed;
}

std::map<std::string, std::map<std::string, FieldInFile>> Saved(SchematicLoader& loader,
                                                                const fs::path& folder)
{
    return FieldsInFile(kicad_sch::SaveSchematicCopy(loader, folder).rootSheet);
}

// A copy (a reference into the design would trip GCC's dangling-reference warning at the calls).
schematic::Part PartOf(const schematic::Design& design, const std::string& refdes)
{
    return *std::ranges::find(design.parts, refdes, &schematic::Part::refdes);
}

bool IsUserFieldShown(const schematic::Part& part, const std::string& name)
{
    const auto found = std::ranges::find(part.fields, name, &schematic::Field::name);
    return found != part.fields.end() && found->isShown;
}

// An AddSymbol op of the resistor's text with these fields and, when not empty, these marks (JSON).
std::string AddResistor(const std::string& opId, const std::string& fields, const std::string& shown = "",
                        const std::string& text = ResistorText())
{
    return std::format(
        R"({{"op_id":"{}","add_symbol":{{"refdes_prefix":"R","symbol_text":{},"fields":{}{}}}}})", opId,
        JsonQuote(text), fields, shown.empty() ? "" : R"(,"shown":)" + shown);
}

std::string SetFieldsLine(const std::string& symbol, const std::string& body)
{
    return Line({std::format(R"({{"op_id":"f","set_fields":{{"symbol":"{}",{}}}}})", symbol, body)});
}

// A runner on a new, empty project in the scratch folder.
struct Project
{
    DemoProject scratch{k_scratchDemo};
    SchematicLoader loader{kicad_sch::MakeEmptyProject(scratch.Beside("project"), "perfboard")};
    TransactionRunner runner{loader};

    void Run(const std::string& line)
    {
        const schematic::TransactionReport report = runner.Run(Transaction(line));
        ASSERT_TRUE(report.isAccepted) << Describe(report);
    }
};

TEST(ShownFieldsTest, TheWorkerSetsKicadsFlagsFromTheMarksAndReadsThemBack)
{
    Project project;
    // R1 with the marks {"Value": false, "Val": true} (MPN not named: hidden); R2 with no mark.
    project.Run(Line({AddResistor("r", R"({"Value":"R_10k_0402","Val":"10k","MPN":"RC0402"})",
                                  R"({"Value":false,"Val":true})"),
                      AddResistor("r2", R"({"Value":"1k","MPN":"RC1"})")}));
    const auto first = Saved(project.loader, project.scratch.Beside("A"));
    EXPECT_TRUE(first.at("R1/1").at("Reference").isShown);
    EXPECT_FALSE(first.at("R1/1").at("Value").isShown);
    EXPECT_TRUE(first.at("R1/1").at("Val").isShown);
    EXPECT_FALSE(first.at("R1/1").at("MPN").isShown) << "a user field the marks leave out is hidden";
    // No mark: as before D3.
    EXPECT_TRUE(first.at("R2/1").at("Reference").isShown);
    EXPECT_TRUE(first.at("R2/1").at("Value").isShown);
    EXPECT_FALSE(first.at("R2/1").at("MPN").isShown);
    // The design read back from the drawing has the same marks as the intended one.
    const schematic::Design drawn = kicad_sch::ReadDesign(project.loader.GetSchematic());
    for (const std::string refdes : {"R1", "R2"}) {
        const schematic::Part intended = PartOf(project.runner.GetDesignConst(), refdes);
        const schematic::Part read = PartOf(drawn, refdes);
        EXPECT_EQ(read.isValueShown, intended.isValueShown) << refdes;
        EXPECT_EQ(read.fields, intended.fields) << refdes;
    }

    // A SetFields that shows more of R1's fields: since M8b2-T7 they must fit beside R2, drawn as close to R1
    // as R1's fields of then allowed (A8). R1's fields stay where they stand, the newly shown ones at A6's
    // places, else all at A6's places; neither fits. Until M8b2-T8d that was SHEET_FULL ("the room it had");
    // since T2.11 rule 5d each field takes the next free place of A6's list (StepDrawingTest's KiCad-free
    // half), so the worker accepts it, with its guards and the proof, and KiCad shows the new marks. R2
    // stays.
    const schematic::TransactionReport marked = project.runner.Run(
        Transaction(SetFieldsLine("R1", R"("shown":{"Value":true,"Val":false,"MPN":true})")));
    ASSERT_TRUE(marked.isAccepted) << Describe(marked);
    const auto shown = Saved(project.loader, project.scratch.Beside("B"));
    EXPECT_TRUE(shown.at("R1/1").at("Value").isShown);
    EXPECT_FALSE(shown.at("R1/1").at("Val").isShown);
    EXPECT_TRUE(shown.at("R1/1").at("MPN").isShown);
    EXPECT_EQ(shown.at("R2/1"), first.at("R2/1")) << "R2's fields do not move";
}

TEST(ShownFieldsTest, FieldsStayWhereTheyStandWhenTheVisibleSetChanges)
{
    Project project;
    project.Run(Line({AddResistor("r", R"({"Value":"10k"})"),
                      AddResistor("s", R"({"Value":"R_10k","Val":"10k"})", R"({"Val":true})")}));
    const auto before = Saved(project.loader, project.scratch.Beside("A"));
    // (a) A new user field with no mark is hidden: nothing shown changed, so no field moves (an old request,
    // the old result).
    project.Run(SetFieldsLine("R1", R"("fields":{"MPN":"X"})"));
    const auto added = Saved(project.loader, project.scratch.Beside("B"));
    EXPECT_FALSE(added.at("R1/1").at("MPN").isShown);
    EXPECT_EQ(added.at("R1/1").at("Reference"), before.at("R1/1").at("Reference"));
    EXPECT_EQ(added.at("R1/1").at("Value"), before.at("R1/1").at("Value"));
    // (b) A shown field removed: the visible set changed. Since M8b2-T7 (the lead's decision of 2026-11-27 on
    // T2.11 rule 1) the fields left stay where they stand; they are placed again by A6 only when that does
    // not fit (StepDrawingTest's field tests).
    project.Run(SetFieldsLine("R2", R"("fields":{"Val":""})"));
    const auto removed = Saved(project.loader, project.scratch.Beside("C"));
    EXPECT_FALSE(removed.at("R2/1").contains("Val"));
    EXPECT_EQ(removed.at("R2/1").at("Reference"), before.at("R2/1").at("Reference"));
    EXPECT_EQ(removed.at("R2/1").at("Value"), before.at("R2/1").at("Value"));
}

TEST(ShownFieldsTest, APartNeverMarkedKeepsItsLibrarysFlags)
{
    // A made-up resistor whose library hides its Value: with no mark the drawing keeps it hidden, as before
    // D3; a mark, once given, decides.
    std::string hidden = ResistorText();
    const std::string value = R"((property "Value" "R" (at -2.54 0 90) (effects (font (size 1.27 1.27))))";
    ASSERT_NE(hidden.find(value), std::string::npos);
    hidden.replace(hidden.find(value), value.size(),
                   R"((property "Value" "R" (at -2.54 0 90) (hide yes) (effects (font (size 1.27 1.27))))");
    hidden.replace(hidden.find("Device:R"), 8, "Test:R");
    Project project;
    project.Run(Line({AddResistor("r", R"({"Value":"10k"})", "", hidden)}));
    EXPECT_FALSE(Saved(project.loader, project.scratch.Beside("A")).at("R1/1").at("Value").isShown);
    project.Run(SetFieldsLine("R1", R"("fields":{"Value":"22k"})"));
    EXPECT_FALSE(Saved(project.loader, project.scratch.Beside("B")).at("R1/1").at("Value").isShown);
    project.Run(SetFieldsLine("R1", R"("shown":{"Value":true})"));
    EXPECT_TRUE(Saved(project.loader, project.scratch.Beside("C")).at("R1/1").at("Value").isShown);
}

TEST(ShownFieldsTest, EveryUnitOfAPartTakesTheMarks)
{
    // A made-up part of two units, one pin each: both units' symbols follow the marks.
    const auto pin = [](const std::string& number) {
        return std::format(
            "\t\t(pin passive line (at 0 3.81 270) (length 1.27) (name \"~\" (effects (font (size "
            "1.27 1.27)))) (number \"{}\" (effects (font (size 1.27 1.27)))))\n",
            number);
    };
    const std::string dual =
        "(symbol \"Test:Dual\"\n\t(pin_names (offset 0))\n\t(exclude_from_sim no)\n\t(in_bom "
        "yes)\n\t(on_board yes)\n"
        "\t(property \"Reference\" \"U\" (at 2.54 0 0) (effects (font (size 1.27 1.27))))\n"
        "\t(property \"Value\" \"Dual\" (at -2.54 0 0) (effects (font (size 1.27 1.27))))\n"
        "\t(symbol \"Dual_0_1\"\n\t\t(rectangle (start -1.27 -2.54) (end 1.27 2.54) (stroke (width 0.254) "
        "(type "
        "default)) (fill (type none)))\n\t)\n"
        "\t(symbol \"Dual_1_1\"\n" +
        pin("1") + "\t)\n\t(symbol \"Dual_2_1\"\n" + pin("2") + "\t)\n\t(embedded_fonts no)\n)\n";
    Project project;
    project.Run(Line(
        {std::format(R"({{"op_id":"u","add_symbol":{{"refdes_prefix":"U","symbol_text":{},)"
                     R"("fields":{{"Value":"Dual","Val":"2x"}},"shown":{{"Value":false,"Val":true}}}}}})",
                     JsonQuote(dual))}));
    const auto saved = Saved(project.loader, project.scratch.Beside("A"));
    for (const std::string unit : {"U1/1", "U1/2"}) {
        ASSERT_TRUE(saved.contains(unit)) << unit;
        EXPECT_FALSE(saved.at(unit).at("Value").isShown) << unit;
        EXPECT_TRUE(saved.at(unit).at("Val").isShown) << unit;
    }
    const schematic::Design drawn = kicad_sch::ReadDesign(project.loader.GetSchematic());
    EXPECT_FALSE(PartOf(drawn, "U1").isValueShown);
    EXPECT_TRUE(IsUserFieldShown(PartOf(drawn, "U1"), "Val"));
}

// A proof that throws after a push that shows a field: the push is undone and the fields, their places and
// their auto-placed flag are as they were (the saved file to the byte).
TEST(ShownFieldsTest, AFailedProofPutsTheFieldsBack)
{
    Project project;
    project.Run(Line({AddResistor("r", R"({"Value":"R_10k","Val":"10k"})")}));
    const fs::path before =
        kicad_sch::SaveSchematicCopy(project.loader, project.scratch.Beside("A")).rootSheet;
    project.runner.SetProofHookForTest([] { throw std::runtime_error("the proof broke"); });
    EXPECT_THROW(static_cast<void>(project.runner.Run(
                     Transaction(SetFieldsLine("R1", R"("shown":{"Value":false,"Val":true})")))),
                 std::runtime_error);
    project.runner.SetProofHookForTest({});
    const fs::path after =
        kicad_sch::SaveSchematicCopy(project.loader, project.scratch.Beside("B")).rootSheet;
    std::ostringstream beforeText;
    std::ostringstream afterText;
    beforeText << std::ifstream(before).rdbuf();
    afterText << std::ifstream(after).rdbuf();
    EXPECT_EQ(afterText.str(), beforeText.str());
}

} // namespace
} // namespace perfboard::test_schematics
