// schematic ErcReport and ErcJson (M8b-T4): excluded findings kept apart, counts per type, every list in one
// fixed order whatever order KiCad gave, and the worker's JSON form.

#include "perfboard/schematic/ErcReport.hpp"

#include "perfboard/schematic/ErcJson.hpp"

#include <algorithm>
#include <cstdint>
#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

using perfboard::schematic::ErcCount;
using perfboard::schematic::ErcFinding;
using perfboard::schematic::ErcItem;
using perfboard::schematic::ErcItemKind;
using perfboard::schematic::ErcReport;
using perfboard::schematic::ErcSeverity;
using perfboard::schematic::ErcSkippedCheck;
using perfboard::schematic::MakeErcReport;
using perfboard::schematic::ToErcJson;

ErcItem PinItem(const std::string& ref, const std::string& pin)
{
    ErcItem item;
    item.kind = ErcItemKind::k_Pin;
    item.ref = ref;
    item.pin = pin;
    return item;
}

ErcFinding Finding(const std::string& sheet, const std::string& type, const ErcSeverity severity,
                   const std::int64_t xNm)
{
    ErcFinding finding;
    finding.sheetPath = sheet;
    finding.type = type;
    finding.severity = severity;
    finding.message = type + " message";
    finding.xNm = xNm;
    finding.items = {PinItem("R1", "1")};
    return finding;
}

std::vector<ErcFinding> SomeFindings()
{
    std::vector<ErcFinding> findings = {
        Finding("/power/", "pin_not_connected", ErcSeverity::k_Error, 300),
        Finding("/", "pin_not_connected", ErcSeverity::k_Error, 200),
        Finding("/", "label_dangling", ErcSeverity::k_Warning, 100),
        Finding("/", "pin_not_connected", ErcSeverity::k_Error, 100),
    };
    ErcFinding excluded = Finding("/", "power_pin_not_driven", ErcSeverity::k_Error, 50);
    excluded.isExcluded = true;
    excluded.exclusionComment = "fed by the connector";
    findings.push_back(excluded);
    return findings;
}

TEST(ErcReportTest, ExcludedFindingsAreKeptApartAndNotCounted)
{
    const ErcReport report = MakeErcReport(SomeFindings(), {}, {});
    ASSERT_EQ(report.findings.size(), 4U);
    ASSERT_EQ(report.excludedFindings.size(), 1U);
    EXPECT_EQ(report.excludedFindings[0].type, "power_pin_not_driven");
    EXPECT_EQ(report.excludedFindings[0].exclusionComment, "fed by the connector");
    EXPECT_EQ(report.errors, 3);
    EXPECT_EQ(report.warnings, 1);
    EXPECT_EQ(report.counts, (std::vector<ErcCount>{{"label_dangling", 0, 1}, {"pin_not_connected", 3, 0}}));
    EXPECT_EQ(report.excludedCounts, (std::vector<ErcCount>{{"power_pin_not_driven", 1, 0}}));
}

// One key, two severities: KiCad's pin_to_pin has a warning code and an error code. Counted apart.
TEST(ErcReportTest, OneTypeCountsErrorsAndWarningsApart)
{
    const ErcReport report = MakeErcReport({Finding("/", "pin_to_pin", ErcSeverity::k_Error, 100),
                                            Finding("/", "pin_to_pin", ErcSeverity::k_Warning, 200),
                                            Finding("/", "pin_to_pin", ErcSeverity::k_Warning, 300)},
                                           {}, {});
    EXPECT_EQ(report.counts, (std::vector<ErcCount>{{"pin_to_pin", 1, 2}}));
    EXPECT_EQ(report.errors, 1);
    EXPECT_EQ(report.warnings, 2);
    const std::string json = ToErcJson(report);
    EXPECT_NE(json.find(R"("type": "pin_to_pin",
      "errors": 1,
      "warnings": 2)"),
              std::string::npos)
        << json;
}

TEST(ErcReportTest, FindingsAreSortedBySheetThenTypeThenPlace)
{
    const ErcReport report = MakeErcReport(SomeFindings(), {}, {});
    std::vector<std::string> order;
    order.reserve(report.findings.size());
    for (const ErcFinding& finding : report.findings) {
        order.push_back(finding.sheetPath + " " + finding.type + " " + std::to_string(finding.xNm));
    }
    EXPECT_EQ(order, (std::vector<std::string>{"/ label_dangling 100", "/ pin_not_connected 100",
                                               "/ pin_not_connected 200", "/power/ pin_not_connected 300"}));
}

TEST(ErcReportTest, TheOrderGivenDoesNotChangeTheReport)
{
    std::vector<ErcFinding> reversed = SomeFindings();
    std::ranges::reverse(reversed);
    const std::vector<ErcSkippedCheck> skipped = {{"pin_map_bad_pad", "b", "needs_footprints"},
                                                  {"footprint_link_issues", "a", "needs_footprints"}};
    const ErcReport first = MakeErcReport(SomeFindings(), {"similar_labels", "bus_entry_needed"}, skipped);
    const ErcReport second =
        MakeErcReport(reversed, {"bus_entry_needed", "similar_labels"}, {skipped[1], skipped[0]});
    EXPECT_EQ(first, second);
    EXPECT_EQ(ToErcJson(first), ToErcJson(second));
    EXPECT_EQ(first.disabledRules, (std::vector<std::string>{"bus_entry_needed", "similar_labels"}));
    ASSERT_EQ(first.engineSkippedRules.size(), 2U);
    EXPECT_EQ(first.engineSkippedRules[0].type, "footprint_link_issues");
}

TEST(ErcReportTest, NoFindingsGiveAnEmptyReport)
{
    const ErcReport report = MakeErcReport({}, {}, {});
    EXPECT_TRUE(report.findings.empty());
    EXPECT_TRUE(report.counts.empty());
    EXPECT_EQ(report.errors, 0);
    EXPECT_EQ(report.warnings, 0);
}

TEST(ErcJsonTest, TheFormNamesEveryPart)
{
    ErcFinding label = Finding("/", "label_dangling", ErcSeverity::k_Warning, 100);
    label.items = {ErcItem{ErcItemKind::k_Label, "", "", "SDA", "", 100, 200, "Label 'SDA'", "abc"}};
    const ErcReport report =
        MakeErcReport({label, SomeFindings().back()}, {"similar_labels"},
                      {{"footprint_link_issues", "needs the footprint libraries", "needs_footprints"}});
    const std::string json = ToErcJson(report);
    EXPECT_EQ(json.rfind(R"({
  "format": "perfboard-erc/1",
  "errors": 0,
  "warnings": 1,)",
                         0),
              0U)
        << json;
    for (const char* part : {R"("counts": [)", R"("excluded_counts": [)", R"("disabled_rules": [
    "similar_labels")",
                             R"("engine_skipped_rules": [)", R"("reason": "needs the footprint libraries")",
                             R"("reason_key": "needs_footprints")", R"("kind": "label")", R"("text": "SDA")",
                             R"("x_nm": 100)", R"("y_nm": 200)", R"("sheet": "/")",
                             R"("severity": "warning")", R"("exclusion_comment": "fed by the connector")"}) {
        EXPECT_NE(json.find(part), std::string::npos) << part;
    }
    EXPECT_EQ(json.back(), '\n');
}

TEST(ErcJsonTest, KindsAndSeveritiesHaveTheirWords)
{
    EXPECT_EQ(ToString(ErcSeverity::k_Error), "error");
    EXPECT_EQ(ToString(ErcSeverity::k_Warning), "warning");
    EXPECT_EQ(ToString(ErcItemKind::k_Pin), "pin");
    EXPECT_EQ(ToString(ErcItemKind::k_Symbol), "symbol");
    EXPECT_EQ(ToString(ErcItemKind::k_Field), "field");
    EXPECT_EQ(ToString(ErcItemKind::k_Label), "label");
    EXPECT_EQ(ToString(ErcItemKind::k_SheetPin), "sheet_pin");
    EXPECT_EQ(ToString(ErcItemKind::k_Sheet), "sheet");
    EXPECT_EQ(ToString(ErcItemKind::k_Other), "other");
}

} // namespace
