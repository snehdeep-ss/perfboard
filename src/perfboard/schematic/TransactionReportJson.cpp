// The reports of schematic requests as JSON lines (see TransactionJson.hpp). Split from TransactionJson.cpp
// by meaning (BACKLOG B884 and B899, M8b2-T8): that file reads, this one writes.

#include "perfboard/schematic/TransactionJson.hpp"

#include <nlohmann/json.hpp>
#include <string>
#include <string_view>
#include <utility>

namespace perfboard::schematic {

namespace {

using Json = nlohmann::json;

Json ErrorJson(const SchErrorInfo& error)
{
    return Json{{"code", error.code}, {"message", error.message}, {"hint", error.hint}};
}

std::string_view StatusWord(const SchOpResult::Status status)
{
    switch (status) {
    case SchOpResult::Status::k_Ok:
        return "ok";
    case SchOpResult::Status::k_Rejected:
        return "rejected";
    case SchOpResult::Status::k_Skipped:
        return "skipped";
    }
    return "skipped";
}

Json OpJson(const SchOpResult& result)
{
    Json op{{"op_id", result.opId}, {"status", StatusWord(result.status)}};
    if (!result.reference.empty()) {
        op["reference"] = result.reference;
    }
    if (result.error) {
        op["error"] = ErrorJson(*result.error);
    }
    if (!result.notes.empty()) {
        op["notes"] = result.notes;
    }
    if (!result.netsLeftShort.empty()) {
        op["nets_left_short"] = result.netsLeftShort;
    }
    return op;
}

} // namespace

std::string ToJsonLine(const std::size_t number, const UndoReport& report)
{
    Json line{{"request", number},
              {"undo_to", report.undoTo},
              {"done", report.isDone},
              {"revision", report.revision}};
    if (report.refusal) {
        line["refusal"] = ErrorJson(*report.refusal);
    }
    return line.dump(-1, ' ', false, Json::error_handler_t::replace);
}

std::string ToJsonLine(const std::size_t number, const TransactionReport& report)
{
    Json line{{"transaction", number}, {"accepted", report.isAccepted}, {"revision", report.revision}};
    Json ops = Json::array();
    for (const SchOpResult& result : report.results) {
        ops.push_back(OpJson(result));
    }
    line["ops"] = std::move(ops);
    if (report.refusal) {
        line["refusal"] = ErrorJson(*report.refusal);
    }
    if (!report.findings.empty()) {
        Json findings = Json::array();
        for (const NetlistFinding& finding : report.findings) {
            findings.push_back(Json{{"kind", ToString(finding.kind)}, {"text", finding.ToText()}});
        }
        line["findings"] = std::move(findings);
    }
    if (!report.pwrFlags.empty()) {
        Json flags = Json::array();
        for (const PwrFlagNote& flag : report.pwrFlags) {
            flags.push_back(Json{{"net", flag.net},
                                 {"pin", flag.pin.ToText()},
                                 {"reference", flag.reference},
                                 {"why", flag.why}});
        }
        line["pwr_flags"] = std::move(flags);
    }
    if (!report.pageNotes.empty()) {
        Json notes = Json::array();
        for (const PageNote& note : report.pageNotes) {
            notes.push_back(Json{{"kind", ToString(note.kind)}, {"text", note.text}});
        }
        line["page_notes"] = std::move(notes);
    }
    if (report.overlapPairs) {
        line["overlaps"] = *report.overlapPairs;
    }
    // Invalid UTF-8 from a caller's text is replaced, never thrown on: the report must always print.
    return line.dump(-1, ' ', false, Json::error_handler_t::replace);
}

} // namespace perfboard::schematic
