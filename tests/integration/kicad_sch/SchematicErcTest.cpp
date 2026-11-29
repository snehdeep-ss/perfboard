// M8b-T4: KiCad's ERC on a loaded schematic, in our own form (kicad_sch/SchematicErc.hpp). The expected
// counts are kicad-cli's: `kicad-cli sch erc --format json --severity-all` from our KiCad pin, an empty
// config, on a copy of the demo, as `scripts/sch-crosscheck.sh --erc` ran it on the build machine on
// 2026-11-19 (check commit bbbfa17, build/sch-crosscheck-erc/out/<project>/kicad-cli.json): every type but
// footprint_link_issues, which needs the footprint libraries and which our report lists in engineSkippedRules
// instead (ecc83-pp: 6 of it in kicad-cli's report; multichannel_mixer: 119).

#include "perfboard/kicad_sch/SchematicErc.hpp"

#include "DemoProject.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/ErrorCode.hpp"
#include "perfboard/kicad_sch/SchematicLoader.hpp"
#include "perfboard/schematic/ErcJson.hpp"
#include "perfboard/schematic/ErcReport.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <ostream>
#include <string>
#include <vector>

namespace perfboard::test_schematics {
namespace {

using kicad_sch::RunErc;
using kicad_sch::SchematicLoader;
using schematic::ErcCount;
using schematic::ErcFinding;
using schematic::ErcItemKind;
using schematic::ErcReport;
using schematic::ErcSeverity;

// The checks both demos switch off, and the three K7 names (both have them on, by KiCad's defaults or their
// own file).
std::vector<std::string> DemoDisabledRules()
{
    return {"footprint_filter", "four_way_junction", "simulation_model_issue", "single_global_label"};
}
std::vector<std::string> K7SkippedTypes()
{
    return {"footprint_link_issues", "pin_map_bad_pad", "pin_map_unmapped_pin"};
}

struct Expected
{
    const char* folder;
    const char* rootSheet;
    std::vector<ErcCount> counts;
};

void PrintTo(const Expected& expected, std::ostream* out)
{
    *out << expected.rootSheet;
}

std::vector<std::string> SkippedTypes(const ErcReport& report)
{
    std::vector<std::string> types;
    for (const schematic::ErcSkippedCheck& check : report.engineSkippedRules) {
        types.push_back(check.type);
        EXPECT_FALSE(check.reason.empty()) << check.type;
    }
    return types;
}

ErcReport RunErcOn(const std::filesystem::path& rootSheet)
{
    SchematicLoader loader(rootSheet);
    return RunErc(loader);
}

class SchematicErcTest : public ::testing::TestWithParam<Expected>
{
};

TEST_P(SchematicErcTest, CountsAreKicadClis)
{
    const Expected& expected = GetParam();
    const DemoProject demo(expected.folder);
    const ErcReport report = RunErcOn(demo.GetFolderConst() / expected.rootSheet);

    EXPECT_EQ(report.counts, expected.counts);
    std::int64_t errors = 0;
    for (const ErcCount& count : expected.counts) {
        errors += count.errors;
    }
    EXPECT_EQ(report.errors, errors);
    EXPECT_TRUE(report.excludedFindings.empty()); // the demos exclude nothing
    EXPECT_TRUE(report.excludedCounts.empty());
    EXPECT_EQ(report.disabledRules, DemoDisabledRules());
    EXPECT_EQ(SkippedTypes(report), K7SkippedTypes());
}

// Two loads give the same sorted list (two processes: scripts/sch-crosscheck.sh --erc compares their files).
TEST_P(SchematicErcTest, TwoRunsGiveTheSameReport)
{
    const DemoProject demo(GetParam().folder);
    const ErcReport first = RunErcOn(demo.GetFolderConst() / GetParam().rootSheet);
    const ErcReport second = RunErcOn(demo.GetFolderConst() / GetParam().rootSheet);
    EXPECT_EQ(first, second);
    EXPECT_EQ(schematic::ToErcJson(first), schematic::ToErcJson(second));
}

INSTANTIATE_TEST_SUITE_P(
    Demos, SchematicErcTest,
    ::testing::Values(Expected{"ecc83", "ecc83-pp.kicad_sch", {}},
                      Expected{"multichannel",
                               "multichannel_mixer.kicad_sch",
                               {{"pin_not_connected", 1, 0}, {"power_pin_not_driven", 3, 0}}}),
    [](const ::testing::TestParamInfo<Expected>& param) { return std::string(param.param.folder); });

// A finding names its items by reference and pin, with its sheet and places in nm (kicad-cli's report for the
// same finding: J6 pin R at 193.04, 76.2 mm on the root sheet).
TEST(SchematicErc, AFindingNamesItsPinBySymbolAndNumber)
{
    const DemoProject demo("multichannel");
    const ErcReport report = RunErcOn(demo.GetFolderConst() / "multichannel_mixer.kicad_sch");
    ASSERT_FALSE(report.findings.empty());
    const ErcFinding& finding = report.findings.front(); // sorted: pin_not_connected comes first on "/"
    EXPECT_EQ(finding.type, "pin_not_connected");
    EXPECT_EQ(finding.severity, ErcSeverity::k_Error);
    EXPECT_EQ(finding.message, "Pin not connected");
    EXPECT_EQ(finding.sheetPath, "/");
    EXPECT_EQ(finding.xNm, 193040000);
    EXPECT_EQ(finding.yNm, 76200000);
    ASSERT_EQ(finding.items.size(), 1U);
    EXPECT_EQ(finding.items[0].kind, ErcItemKind::k_Pin);
    EXPECT_EQ(finding.items[0].ref, "J6");
    EXPECT_EQ(finding.items[0].pin, "R");
    EXPECT_EQ(finding.items[0].description, "Symbol J6 Pin R [Passive, Line]");
    EXPECT_EQ(finding.items[0].uuid, "8554cdeb-6b13-4628-b2f8-991ff8ffb9db");
}

// An exclusion the project keeps is found as KiCad finds it and kept apart: not a finding, not an error, with
// its comment. Planted into the copy's project file in KiCad's own form (the ERC settings' schema 1: the
// marker as KiCad's API message, as KiCad's editor writes it), for multichannel's one pin_not_connected.
// kicad-cli takes the same planted exclusion the same way (checked on the build machine on 2026-11-19, check
// commit 83bc8aa: its report marks that finding excluded, with the comment).
TEST(SchematicErc, AnExcludedFindingIsKeptApart)
{
    const DemoProject demo("multichannel");
    const std::filesystem::path projectFile = demo.GetFolderConst() / "multichannel_mixer.kicad_pro";
    std::string text = ReadFile(projectFile);
    const std::string before = "\"erc_exclusions\": [],\n    \"meta\": {\n      \"version\": 0\n    },";
    const std::string sheet = R"({"path": [{"value": "203cc2bf-f6fc-43f5-9a16-6804dfef98e8"}]})";
    const std::string after = R"("erc_exclusions": [{"marker": {"error_type": "ERCET_PIN_NOT_CONNECTED", )"
                              R"("position": {"x_nm": "193040000", "y_nm": "76200000"}, )"
                              R"("items": [{"value": "8554cdeb-6b13-4628-b2f8-991ff8ffb9db"}], )"
                              R"("sheet_specific_path": )" +
                              sheet + R"(, "main_item_sheet_path": )" + sheet +
                              R"(}, "comment": "J6's right channel is not used"}],
    "meta": {
      "version": 1
    },)";
    const std::size_t at = text.find(before);
    ASSERT_NE(at, std::string::npos) << "the demo's project file changed: plant the exclusion anew";
    text.replace(at, before.size(), after);
    {
        std::ofstream out(projectFile, std::ios::binary | std::ios::trunc);
        out << text;
        ASSERT_TRUE(out.good());
    }

    const ErcReport report = RunErcOn(demo.GetFolderConst() / "multichannel_mixer.kicad_sch");
    ASSERT_EQ(report.excludedFindings.size(), 1U);
    const ErcFinding& excluded = report.excludedFindings[0];
    EXPECT_TRUE(excluded.isExcluded);
    EXPECT_EQ(excluded.type, "pin_not_connected");
    EXPECT_EQ(excluded.severity, ErcSeverity::k_Error); // the project's severity, as kicad-cli's report gives
    EXPECT_EQ(excluded.exclusionComment, "J6's right channel is not used");
    ASSERT_EQ(excluded.items.size(), 1U);
    EXPECT_EQ(excluded.items[0].ref, "J6");
    EXPECT_EQ(report.excludedCounts, (std::vector<ErcCount>{{"pin_not_connected", 1, 0}}));
    EXPECT_EQ(report.counts, (std::vector<ErcCount>{{"power_pin_not_driven", 3, 0}}));
    EXPECT_EQ(report.errors, 3);
}

TEST(SchematicErc, AMissingFileIsAClearError)
{
    const DemoProject demo("ecc83");
    try {
        static_cast<void>(RunErcOn(demo.GetFolderConst() / "no-such.kicad_sch"));
        FAIL() << "no error for a missing file";
    } catch (const core::EngineException& error) {
        EXPECT_EQ(error.GetCode(), core::ErrorCode::k_NotFound);
        EXPECT_NE(std::string(error.what()).find("no-such.kicad_sch"), std::string::npos) << error.what();
    }
}

} // namespace
} // namespace perfboard::test_schematics
