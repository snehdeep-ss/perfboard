// M8b3-T6: a saved copy for an older KiCad (kicad_sch/SchematicDowngrade.hpp), by KiCad's own downgrade. On
// demo projects of one and of several sheets, for KiCad 10.0 and 9.0: every sheet of the copy and its project
// file are written, each sheet stamped with the release's file version; two runs give the same bytes; our
// KiCad reads the copy back with the same netlist as the original. An unknown release and a folder that is
// there already are refused. Whether KiCad 10.0 and 9.0 themselves open the copies is
// scripts/sch-open-check.sh's (their images).

#include "perfboard/kicad_sch/SchematicDowngrade.hpp"

#include "DemoProject.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/ErrorCode.hpp"
#include "perfboard/kicad_sch/SchematicLoader.hpp"
#include "perfboard/kicad_sch/SchematicNetlist.hpp"
#include "perfboard/kicad_sch/SchematicSaver.hpp"
#include "perfboard/schematic/Netlist.hpp"
#include "perfboard/schematic/PipeProtocol.hpp"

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
using schematic::SchDowngrade;
using schematic::SchDowngradeOutcome;

struct Case
{
    const char* folder;
    const char* rootSheet;
    const char* target;
    const char* fileVersion; // the release's schematic file version, as the sheets' (version ...) line has it
};

void PrintTo(const Case& one, std::ostream* out)
{
    *out << one.rootSheet << " for " << one.target;
}

std::string CanonicalNetlist(SchematicLoader& loader)
{
    return schematic::ToCanonicalText(schematic::MakeNetlist(kicad_sch::ReadDesign(loader.GetSchematic())));
}

// The demo loaded and saved into `newest` (beside it); its netlist.
std::string SaveNewest(const DemoProject& demo, const Case& one, const std::filesystem::path& newest)
{
    SchematicLoader loader(demo.GetFolderConst() / one.rootSheet);
    static_cast<void>(kicad_sch::SaveSchematicCopy(loader, newest));
    return CanonicalNetlist(loader);
}

void WriteFiles(const SchDowngrade& downgrade, const std::filesystem::path& folder)
{
    for (const auto& [file, bytes] : downgrade.files) {
        std::filesystem::create_directories((folder / file).parent_path());
        std::ofstream(folder / file, std::ios::binary) << bytes;
    }
}

class SchematicDowngradeTest : public ::testing::TestWithParam<Case>
{
};

TEST_P(SchematicDowngradeTest, EverySheetIsWrittenForTheReleaseTheSameEachTimeWithTheSameNetlist)
{
    const Case& one = GetParam();
    const DemoProject demo(one.folder);
    const std::filesystem::path newest = demo.Beside("newest");
    const std::string original = SaveNewest(demo, one, newest);
    const schematic::SaveCopyParams ask{one.target, false};
    const SchDowngrade first =
        kicad_sch::DowngradeSchematicCopy(newest, one.rootSheet, demo.Beside("o1"), ask);
    const SchDowngrade second =
        kicad_sch::DowngradeSchematicCopy(newest, one.rootSheet, demo.Beside("o2"), ask);

    ASSERT_EQ(first.outcome, SchDowngradeOutcome::k_Written) << first.reason;
    EXPECT_EQ(std::to_string(first.fileVersion), one.fileVersion);
    EXPECT_TRUE(first.changes.empty()) << first.changes.front().feature;
    EXPECT_TRUE(first.files == second.files) << "two runs gave other bytes";
    const auto saved = ReadFolder(newest);
    ASSERT_EQ(first.files.size(), saved.size());
    for (const auto& [file, bytes] : saved) {
        ASSERT_TRUE(first.files.contains(file)) << file;
        if (file.ends_with(".kicad_sch")) {
            EXPECT_NE(first.files.at(file).find(std::string("(version ") + one.fileVersion + ")"),
                      std::string::npos)
                << file;
        }
    }

    const std::filesystem::path older = demo.Beside("older");
    WriteFiles(first, older);
    SchematicLoader reloaded(older / one.rootSheet);
    EXPECT_EQ(CanonicalNetlist(reloaded), original) << "the copy for " << one.target << " reads otherwise";
}

INSTANTIATE_TEST_SUITE_P(
    Demos, SchematicDowngradeTest,
    ::testing::Values(Case{"ecc83", "ecc83-pp.kicad_sch", "10.0", "20260306"},
                      Case{"ecc83", "ecc83-pp.kicad_sch", "9.0", "20250114"},
                      Case{"complex_hierarchy", "complex_hierarchy.kicad_sch", "KiCad 10.0", "20260306"},
                      Case{"multichannel", "multichannel_mixer.kicad_sch", "10.0", "20260306"},
                      Case{"multichannel", "multichannel_mixer.kicad_sch", "9.0", "20250114"}),
    [](const ::testing::TestParamInfo<Case>& param) {
        std::string name = std::string(param.param.folder) + "_" + param.param.target;
        std::erase_if(name, [](const char c) { return c == '.' || c == ' '; });
        std::erase(name, '_');
        return name;
    });

ErrorCode CodeOf(const std::filesystem::path& newest, const std::string& rootSheet,
                 const std::filesystem::path& out, const std::string& target)
{
    try {
        static_cast<void>(kicad_sch::DowngradeSchematicCopy(newest, rootSheet, out, {target, false}));
    } catch (const EngineException& error) {
        return error.GetCode();
    }
    return ErrorCode::k_Ok;
}

TEST(SchematicDowngradeRefusals, AnUnknownReleaseOrATakenFolderIsRefused)
{
    const DemoProject demo("ecc83");
    const std::filesystem::path newest = demo.Beside("newest");
    static_cast<void>(SaveNewest(demo, Case{"ecc83", "ecc83-pp.kicad_sch", "", ""}, newest));
    EXPECT_EQ(CodeOf(newest, "ecc83-pp.kicad_sch", demo.Beside("o"), "8.0"), ErrorCode::k_InvalidArgument);
    EXPECT_FALSE(std::filesystem::exists(demo.Beside("o")));
    std::filesystem::create_directories(demo.Beside("taken"));
    EXPECT_EQ(CodeOf(newest, "ecc83-pp.kicad_sch", demo.Beside("taken"), "10.0"), ErrorCode::k_Conflict);
    EXPECT_EQ(CodeOf(newest, "nothing.kicad_sch", demo.Beside("o"), "10.0"), ErrorCode::k_InvalidArgument);
    EXPECT_EQ(kicad_sch::FindSchematicTarget("kicad 9.0"), "KiCad 9.0");
    EXPECT_FALSE(kicad_sch::FindSchematicTarget("11.0").has_value());
}

// A schematic variant (KiCad 9.0's files have none, 20250922): for 9.0 KiCad leaves the variant out, so the
// copy is refused with KiCad's report, written nowhere; asked again with the loss accepted it is written,
// with the same report. KiCad 10.0 keeps variants: no loss.
TEST(SchematicDowngradeLoss, ALossIsRefusedWithKicadsReportUnlessAccepted)
{
    const DemoProject demo("ecc83");
    const std::filesystem::path newest = demo.Beside("newest");
    static_cast<void>(SaveNewest(demo, Case{"ecc83", "ecc83-pp.kicad_sch", "", ""}, newest));
    const std::filesystem::path project = newest / "ecc83-pp.kicad_pro";
    std::string text = ReadFile(project);
    const std::size_t section = text.find("\"schematic\": {");
    ASSERT_NE(section, std::string::npos);
    text.insert(section + std::string("\"schematic\": {").size(),
                "\n    \"variants\": [{\"name\": \"Lite\"}],");
    std::ofstream(project, std::ios::binary | std::ios::trunc) << text;

    const SchDowngrade refused =
        kicad_sch::DowngradeSchematicCopy(newest, "ecc83-pp.kicad_sch", demo.Beside("r"), {"9.0", false});
    EXPECT_EQ(refused.outcome, SchDowngradeOutcome::k_RefusedLoss) << refused.reason;
    ASSERT_FALSE(refused.changes.empty());
    EXPECT_TRUE(refused.files.empty());
    EXPECT_FALSE(refused.reason.empty());
    EXPECT_FALSE(std::filesystem::exists(demo.Beside("r"))) << "a refusal wrote files";
    bool isVariantNamed = false;
    for (const schematic::SchDowngradeChange& change : refused.changes) {
        isVariantNamed = isVariantNamed || change.feature.find("ariant") != std::string::npos;
    }
    EXPECT_TRUE(isVariantNamed) << refused.changes.front().feature;

    const SchDowngrade accepted =
        kicad_sch::DowngradeSchematicCopy(newest, "ecc83-pp.kicad_sch", demo.Beside("a"), {"9.0", true});
    ASSERT_EQ(accepted.outcome, SchDowngradeOutcome::k_Written) << accepted.reason;
    EXPECT_EQ(accepted.changes, refused.changes);
    EXPECT_TRUE(accepted.files.contains("ecc83-pp.kicad_sch"));

    const SchDowngrade ten =
        kicad_sch::DowngradeSchematicCopy(newest, "ecc83-pp.kicad_sch", demo.Beside("t"), {"10.0", false});
    EXPECT_EQ(ten.outcome, SchDowngradeOutcome::k_Written) << ten.reason;
}

// A saved copy with no project file (its source had none): the copy for 10.0 has none either.
TEST(SchematicDowngradeNoProject, ACopyWithNoProjectFileGetsNone)
{
    const DemoProject demo("ecc83");
    const std::filesystem::path newest = demo.Beside("newest");
    static_cast<void>(SaveNewest(demo, Case{"ecc83", "ecc83-pp.kicad_sch", "", ""}, newest));
    std::filesystem::remove(newest / "ecc83-pp.kicad_pro");
    const SchDowngrade ten =
        kicad_sch::DowngradeSchematicCopy(newest, "ecc83-pp.kicad_sch", demo.Beside("t"), {"10.0", false});
    ASSERT_EQ(ten.outcome, SchDowngradeOutcome::k_Written) << ten.reason;
    EXPECT_EQ(ten.files.size(), 1U);
    EXPECT_TRUE(ten.files.contains("ecc83-pp.kicad_sch"));
}

} // namespace
} // namespace perfboard::test_schematics
