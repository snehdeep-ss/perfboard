// M8b-T3: opening a schematic project read only, as kicad-cli opens it (kicad_sch/SchematicLoader.hpp). The
// demos are copies (DemoProject.hpp).

#include "perfboard/kicad_sch/SchematicLoader.hpp"

#include "DemoProject.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/ErrorCode.hpp"
#include "perfboard/kicad_sch/SchematicNetlist.hpp"
#include "perfboard/schematic/Design.hpp"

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

class SchematicLoaderTest : public ::testing::TestWithParam<Demo>
{
};

// Loading (and KiCad's netlist of the load) writes nothing into the project: the same bytes before and after,
// and KiCad's lock file is gone.
TEST_P(SchematicLoaderTest, LeavesTheProjectUntouched)
{
    const DemoProject demo(GetParam().folder);
    const auto before = ReadFolder(demo.GetFolderConst());
    {
        SchematicLoader loader(demo.GetFolderConst() / GetParam().rootSheet);
        EXPECT_TRUE(loader.HasProjectFile());
        EXPECT_FALSE(kicad_sch::ReadDesign(loader.GetSchematic()).parts.empty());
        EXPECT_TRUE(LockFilesIn(demo.GetFolderConst()).empty()) << "the lock file is released at once";
    }
    EXPECT_EQ(ChangedFiles(before, demo.GetFolderConst()), std::vector<std::string>{})
        << "a file of the project changed";
    EXPECT_TRUE(LockFilesIn(demo.GetFolderConst()).empty());
}

INSTANTIATE_TEST_SUITE_P(Demos, SchematicLoaderTest,
                         ::testing::Values(Demo{"ecc83", "ecc83-pp.kicad_sch"},
                                           Demo{"multichannel", "multichannel_mixer.kicad_sch"},
                                           Demo{"complex_hierarchy", "complex_hierarchy.kicad_sch"}),
                         [](const ::testing::TestParamInfo<Demo>& param) {
                             std::string name = param.param.folder;
                             std::erase(name, '_');
                             return name;
                         });

ErrorCode CodeOfLoading(const std::filesystem::path& file, std::string& message)
{
    try {
        const SchematicLoader loader(file);
    } catch (const EngineException& error) {
        message = error.what();
        return error.GetCode();
    }
    return ErrorCode::k_Ok;
}

TEST(SchematicLoaderErrors, MissingFileIsNotFound)
{
    const DemoProject demo("ecc83");
    std::string message;
    EXPECT_EQ(CodeOfLoading(demo.GetFolderConst() / "no-such.kicad_sch", message), ErrorCode::k_NotFound);
    EXPECT_NE(message.find("no-such.kicad_sch"), std::string::npos) << message;
}

TEST(SchematicLoaderErrors, OtherFileKindIsRefused)
{
    const DemoProject demo("ecc83");
    std::string message;
    EXPECT_EQ(CodeOfLoading(demo.GetFolderConst() / "ecc83-pp.kicad_pcb", message),
              ErrorCode::k_InvalidArgument);
}

// A broken file gives KiCad's own reason, and leaves KiCad ready for the next load.
TEST(SchematicLoaderErrors, BrokenFileIsInvalidWithKicadsReason)
{
    const DemoProject demo("ecc83");
    const std::filesystem::path broken = demo.GetFolderConst() / "broken.kicad_sch";
    std::ofstream(broken)
        << "(kicad_sch (version 20250114) (generator \"eeschema\")\n  (paper \"A4\"\n  (oops\n";
    std::string message;
    EXPECT_EQ(CodeOfLoading(broken, message), ErrorCode::k_InvalidArgument);
    const std::string prefix = "not a valid schematic: " + broken.string() + ": ";
    ASSERT_EQ(message.rfind(prefix, 0), 0U) << message;
    EXPECT_GT(message.size(), prefix.size() + 10) << "KiCad's reason is missing: " << message;
    EXPECT_TRUE(LockFilesIn(demo.GetFolderConst()).empty());

    const SchematicLoader loader(demo.GetFolderConst() / "ecc83-pp.kicad_sch");
    EXPECT_TRUE(SchematicLoader::IsAnyOpen());
}

} // namespace
} // namespace perfboard::test_schematics
