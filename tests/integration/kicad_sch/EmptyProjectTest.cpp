// M8b-T3: a new, empty schematic project (kicad_sch/EmptyProject.hpp), the start of a schematic drawn from
// nothing (M8b-T6).

#include "perfboard/kicad_sch/EmptyProject.hpp"

#include "DemoProject.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/ErrorCode.hpp"
#include "perfboard/kicad_sch/SchematicLoader.hpp"
#include "perfboard/kicad_sch/SchematicNetlist.hpp"
#include "perfboard/kicad_sch/SchematicSaver.hpp"
#include "perfboard/schematic/Design.hpp"

#include <filesystem>
#include <gtest/gtest.h>
#include <string>

namespace perfboard::test_schematics {
namespace {

using core::EngineException;
using core::ErrorCode;
using kicad_sch::MakeEmptyProject;
using kicad_sch::SchematicLoader;

// Any demo copy gives the test a scratch folder of its own.
constexpr const char* k_scratchDemo = "ecc83";

TEST(EmptyProjectTest, OpensWithNoPartsAndNoNets)
{
    const DemoProject scratch(k_scratchDemo);
    const std::filesystem::path root = MakeEmptyProject(scratch.Beside("new"), "beacon");
    EXPECT_EQ(root, scratch.Beside("new") / "beacon.kicad_sch");
    EXPECT_TRUE(std::filesystem::is_regular_file(scratch.Beside("new") / "beacon.kicad_pro"));
    EXPECT_TRUE(LockFilesIn(scratch.Beside("new")).empty());

    SchematicLoader loader(root);
    EXPECT_TRUE(loader.HasProjectFile());
    const schematic::Design design = kicad_sch::ReadDesign(loader.GetSchematic());
    EXPECT_TRUE(design.parts.empty());
    EXPECT_TRUE(design.nets.empty());
    EXPECT_TRUE(kicad_sch::SaveSchematicCopy(loader, scratch.Beside("A")).olderSheets.empty());
}

// The same name gives the same bytes; the project saves to the same bytes again (a file our KiCad wrote).
TEST(EmptyProjectTest, IsTheSameEveryTimeAndAFixedPoint)
{
    const DemoProject scratch(k_scratchDemo);
    const std::filesystem::path first = MakeEmptyProject(scratch.Beside("one"), "beacon");
    static_cast<void>(MakeEmptyProject(scratch.Beside("two"), "beacon"));
    EXPECT_TRUE(ReadFolder(scratch.Beside("one")) == ReadFolder(scratch.Beside("two")));
    {
        SchematicLoader loader(first);
        static_cast<void>(kicad_sch::SaveSchematicCopy(loader, scratch.Beside("A")));
    }
    SchematicLoader loader(scratch.Beside("A") / "beacon.kicad_sch");
    static_cast<void>(kicad_sch::SaveSchematicCopy(loader, scratch.Beside("B")));
    EXPECT_TRUE(ReadFolder(scratch.Beside("A")) == ReadFolder(scratch.Beside("B")));
    EXPECT_EQ(ReadFile(first), ReadFile(scratch.Beside("A") / "beacon.kicad_sch"));
}

ErrorCode CodeOfMaking(const std::filesystem::path& folder, const std::string& name)
{
    try {
        static_cast<void>(MakeEmptyProject(folder, name));
    } catch (const EngineException& error) {
        return error.GetCode();
    }
    return ErrorCode::k_Ok;
}

TEST(EmptyProjectTest, RefusesAFolderInUseAndABadName)
{
    const DemoProject scratch(k_scratchDemo);
    EXPECT_EQ(CodeOfMaking(scratch.GetFolderConst(), "beacon"), ErrorCode::k_Conflict);
    EXPECT_EQ(CodeOfMaking(scratch.Beside("new"), "../beacon"), ErrorCode::k_InvalidArgument);
    EXPECT_EQ(CodeOfMaking(scratch.Beside("new"), ""), ErrorCode::k_InvalidArgument);
    EXPECT_FALSE(std::filesystem::exists(scratch.Beside("new")));
}

} // namespace
} // namespace perfboard::test_schematics
