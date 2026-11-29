// M8b-T3: saving a copy of a schematic project into a new folder (kicad_sch/SchematicSaver.hpp), as exit
// check 2 of the M8b plan asks (its G1 note): load the demo, save A; load A, save B; load B, save C. A's
// netlist equals the original's, B equals C byte for byte (a file our KiCad wrote saves to the same bytes
// again), the source is untouched and no lock file is left. A may differ from B: KiCad's load changes some
// older files (B516, B517); scripts/sch-crosscheck.sh judges those differences on its 16 demo folders.

#include "perfboard/kicad_sch/SchematicSaver.hpp"

#include "DemoProject.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/ErrorCode.hpp"
#include "perfboard/kicad_sch/SchematicLoader.hpp"
#include "perfboard/kicad_sch/SchematicNetlist.hpp"
#include "perfboard/schematic/Netlist.hpp"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <ostream>
#include <string>
#include <vector>

namespace perfboard::test_schematics {
namespace {

using core::EngineException;
using core::ErrorCode;
using kicad_sch::SavedCopy;
using kicad_sch::SchematicLoader;

struct Demo
{
    const char* folder;
    const char* rootSheet;
};

void PrintTo(const Demo& demo, std::ostream* out)
{
    *out << demo.rootSheet;
}

std::string CanonicalNetlist(SchematicLoader& loader)
{
    return schematic::ToCanonicalText(schematic::MakeNetlist(kicad_sch::ReadDesign(loader.GetSchematic())));
}

// Loads `rootSheet`, saves a copy into the folder `copyName` beside the demo; returns the copy's root sheet.
// `netlist`: the load's netlist.
std::filesystem::path LoadAndSave(const std::filesystem::path& rootSheet, const DemoProject& demo,
                                  const char* copyName, std::string& netlist)
{
    const std::filesystem::path folder = demo.Beside(copyName);
    SchematicLoader loader(rootSheet);
    netlist = CanonicalNetlist(loader);
    const SavedCopy saved = kicad_sch::SaveSchematicCopy(loader, folder);
    EXPECT_EQ(saved.folder, folder);
    EXPECT_NE(std::ranges::find(saved.files, rootSheet.filename().string()), saved.files.end());
    EXPECT_NE(std::ranges::find(saved.files, rootSheet.filename().replace_extension(".kicad_pro").string()),
              saved.files.end());
    return saved.rootSheet;
}

class SchematicSaverTest : public ::testing::TestWithParam<Demo>
{
};

TEST_P(SchematicSaverTest, SavedCopyIsAFixedPoint)
{
    const DemoProject demo(GetParam().folder);
    const auto source = ReadFolder(demo.GetFolderConst());
    std::string original;
    std::string netlistA;
    std::string netlistB;
    const auto rootA = LoadAndSave(demo.GetFolderConst() / GetParam().rootSheet, demo, "A", original);
    const auto rootB = LoadAndSave(rootA, demo, "B", netlistA);
    static_cast<void>(LoadAndSave(rootB, demo, "C", netlistB));

    EXPECT_EQ(netlistA, original) << "the saved copy's netlist differs from the original's";
    EXPECT_EQ(netlistB, original);
    EXPECT_TRUE(ReadFolder(demo.Beside("B")) == ReadFolder(demo.Beside("C"))) << "B and C differ";
    EXPECT_EQ(ChangedFiles(source, demo.GetFolderConst()), std::vector<std::string>{})
        << "a file of the source changed";
    EXPECT_TRUE(LockFilesIn(demo.GetFolderConst()).empty());
    EXPECT_TRUE(LockFilesIn(demo.Beside("A")).empty());
}

INSTANTIATE_TEST_SUITE_P(Demos, SchematicSaverTest,
                         ::testing::Values(Demo{"ecc83", "ecc83-pp.kicad_sch"},
                                           Demo{"multichannel", "multichannel_mixer.kicad_sch"},
                                           Demo{"complex_hierarchy", "complex_hierarchy.kicad_sch"}),
                         [](const ::testing::TestParamInfo<Demo>& param) {
                             std::string name = param.param.folder;
                             std::erase(name, '_');
                             return name;
                         });

ErrorCode CodeOfSaving(SchematicLoader& loader, const std::filesystem::path& folder)
{
    try {
        static_cast<void>(kicad_sch::SaveSchematicCopy(loader, folder));
    } catch (const EngineException& error) {
        return error.GetCode();
    }
    return ErrorCode::k_Ok;
}

TEST(SchematicSaverRefusals, NeverWritesIntoAFolderThatIsNotEmpty)
{
    const DemoProject demo("ecc83");
    const std::filesystem::path folder = demo.Beside("taken");
    std::filesystem::create_directories(folder);
    std::ofstream(folder / "ecc83-pp.kicad_sch") << "mine";
    SchematicLoader loader(demo.GetFolderConst() / "ecc83-pp.kicad_sch");
    EXPECT_EQ(CodeOfSaving(loader, folder), ErrorCode::k_Conflict);
    EXPECT_EQ(ReadFile(folder / "ecc83-pp.kicad_sch"), "mine");
    EXPECT_EQ(ReadFolder(folder).size(), 1U);
}

TEST(SchematicSaverRefusals, NeverWritesIntoTheProjectsOwnFolder)
{
    const DemoProject demo("ecc83");
    const auto before = ReadFolder(demo.GetFolderConst());
    SchematicLoader loader(demo.GetFolderConst() / "ecc83-pp.kicad_sch");
    EXPECT_EQ(CodeOfSaving(loader, demo.GetFolderConst()), ErrorCode::k_InvalidArgument);
    EXPECT_EQ(CodeOfSaving(loader, demo.GetFolderConst() / "."), ErrorCode::k_InvalidArgument);
    EXPECT_EQ(ChangedFiles(before, demo.GetFolderConst()), std::vector<std::string>{});
}

// A folder inside the project's folder is fine (as the MCP adapter's perfboard-out/ for boards).
TEST(SchematicSaverRefusals, AFolderInsideTheProjectIsFine)
{
    const DemoProject demo("ecc83");
    SchematicLoader loader(demo.GetFolderConst() / "ecc83-pp.kicad_sch");
    EXPECT_EQ(CodeOfSaving(loader, demo.GetFolderConst() / "perfboard-out" / "copy"), ErrorCode::k_Ok);
}

// The demo was written by an older KiCad: the first copy says so (B516); a copy of the copy is all ours.
TEST(SchematicSaverOlderFiles, FirstCopyNamesTheOlderSheets)
{
    const DemoProject demo("complex_hierarchy");
    std::filesystem::path rootA;
    {
        SchematicLoader loader(demo.GetFolderConst() / "complex_hierarchy.kicad_sch");
        const SavedCopy saved = kicad_sch::SaveSchematicCopy(loader, demo.Beside("A"));
        ASSERT_EQ(saved.olderSheets.size(), 2U);
        EXPECT_EQ(saved.olderSheets[0].file, "ampli_ht.kicad_sch");
        EXPECT_EQ(saved.olderSheets[0].fileVersion, 20250114);
        EXPECT_EQ(saved.olderSheets[1].file, "complex_hierarchy.kicad_sch");
        EXPECT_GT(saved.ourFileVersion, 20250114);
        rootA = saved.rootSheet;
    }
    SchematicLoader loader(rootA);
    EXPECT_TRUE(kicad_sch::SaveSchematicCopy(loader, demo.Beside("B")).olderSheets.empty());
}

// Two saves of one original, each from its own load in one process, give the same bytes (the T3 row: two
// loads give the same netlist and bytes; KiCad's item-ID generator is seeded before each load).
TEST(SchematicSaverRepeat, TwoSavesOfOneOriginalAreTheSameBytes)
{
    for (const Demo demo :
         {Demo{"ecc83", "ecc83-pp.kicad_sch"}, Demo{"multichannel", "multichannel_mixer.kicad_sch"}}) {
        SCOPED_TRACE(demo.rootSheet);
        const DemoProject project(demo.folder);
        for (const char* copy : {"A1", "A2"}) {
            SchematicLoader loader(project.GetFolderConst() / demo.rootSheet);
            static_cast<void>(kicad_sch::SaveSchematicCopy(loader, project.Beside(copy)));
        }
        EXPECT_TRUE(ReadFolder(project.Beside("A1")) == ReadFolder(project.Beside("A2")))
            << "A1 and A2 differ";
    }
}

// A project with no .kicad_pro: KiCad loads it with its default project, which every later load shares. The
// save writes the sheets only and leaves that project alone, so a later load in the same process reads the
// same.
TEST(SchematicSaverNoProjectFile, SaveLeavesKicadsDefaultProjectAlone)
{
    const DemoProject demo("ecc83");
    std::filesystem::remove(demo.GetFolderConst() / "ecc83-pp.kicad_pro");
    const std::filesystem::path root = demo.GetFolderConst() / "ecc83-pp.kicad_sch";
    std::string first;
    {
        SchematicLoader loader(root);
        EXPECT_FALSE(loader.HasProjectFile());
        first = CanonicalNetlist(loader);
        const SavedCopy saved = kicad_sch::SaveSchematicCopy(loader, demo.Beside("A"));
        EXPECT_EQ(saved.files, std::vector<std::string>{"ecc83-pp.kicad_sch"});
    }
    {
        SchematicLoader loader(root);
        EXPECT_EQ(CanonicalNetlist(loader), first) << "the save changed what a later load reads";
    }
    SchematicLoader copy(demo.Beside("A") / "ecc83-pp.kicad_sch");
    EXPECT_EQ(CanonicalNetlist(copy), first);
}

} // namespace
} // namespace perfboard::test_schematics
