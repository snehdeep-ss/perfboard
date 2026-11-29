#include "perfboard/schematic/ErcJson.hpp"

#include <nlohmann/json.hpp>
#include <string>
#include <vector>

namespace perfboard::schematic {

namespace {

using Json = nlohmann::ordered_json; // keys in the order written: a fixed order

// The form's name and version; a new version only if a key changes meaning.
constexpr const char* k_format = "perfboard-erc/1";

Json ItemJson(const ErcItem& item)
{
    Json out;
    out["kind"] = ToString(item.kind);
    out["ref"] = item.ref;
    out["pin"] = item.pin;
    out["text"] = item.text;
    out["sheet_name"] = item.sheetName;
    out["x_nm"] = item.xNm;
    out["y_nm"] = item.yNm;
    out["description"] = item.description;
    out["uuid"] = item.uuid;
    return out;
}

Json FindingsJson(const std::vector<ErcFinding>& findings, const bool isExcludedList)
{
    Json out = Json::array();
    for (const ErcFinding& finding : findings) {
        Json one;
        one["type"] = finding.type;
        one["severity"] = ToString(finding.severity);
        one["message"] = finding.message;
        one["sheet"] = finding.sheetPath;
        one["sheet_uuid_path"] = finding.sheetUuidPath;
        one["x_nm"] = finding.xNm;
        one["y_nm"] = finding.yNm;
        Json items = Json::array();
        for (const ErcItem& item : finding.items) {
            items.push_back(ItemJson(item));
        }
        one["items"] = std::move(items);
        if (isExcludedList) {
            one["exclusion_comment"] = finding.exclusionComment;
        }
        out.push_back(std::move(one));
    }
    return out;
}

Json CountsJson(const std::vector<ErcCount>& counts)
{
    Json out = Json::array();
    for (const ErcCount& count : counts) {
        Json one;
        one["type"] = count.type;
        one["errors"] = count.errors;
        one["warnings"] = count.warnings;
        out.push_back(std::move(one));
    }
    return out;
}

Json ErcJsonObject(const ErcReport& report)
{
    Json out;
    out["format"] = k_format;
    out["errors"] = report.errors;
    out["warnings"] = report.warnings;
    out["counts"] = CountsJson(report.counts);
    out["excluded_counts"] = CountsJson(report.excludedCounts);
    out["disabled_rules"] = report.disabledRules;
    Json skipped = Json::array();
    for (const ErcSkippedCheck& check : report.engineSkippedRules) {
        Json one;
        one["type"] = check.type;
        one["reason"] = check.reason;
        one["reason_key"] = check.reasonKey;
        skipped.push_back(std::move(one));
    }
    out["engine_skipped_rules"] = std::move(skipped);
    out["findings"] = FindingsJson(report.findings, false);
    out["excluded_findings"] = FindingsJson(report.excludedFindings, true);
    return out;
}

} // namespace

// KiCad's texts are UTF-8 (wxString::utf8_string); `replace` keeps a bad byte from throwing.
std::string ToErcJson(const ErcReport& report)
{
    return ErcJsonObject(report).dump(2, ' ', false, Json::error_handler_t::replace) + "\n";
}

std::string ToErcJsonLine(const ErcReport& report)
{
    return ErcJsonObject(report).dump(-1, ' ', false, Json::error_handler_t::replace);
}

} // namespace perfboard::schematic
