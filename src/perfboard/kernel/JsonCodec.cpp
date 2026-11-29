#include "perfboard/kernel/JsonCodec.hpp"

#include "perfboard/kernel/JsonChecks.hpp"
#include "perfboard/kernel/JsonOps.hpp"
#include "perfboard/kernel/JsonPlacement.hpp"
#include "perfboard/kernel/JsonReader.hpp"
#include "perfboard/kernel/JsonRoute.hpp"

#include <format>
#include <nlohmann/json.hpp>
#include <string>
#include <utility>

namespace perfboard::kernel {

namespace {

using Json = nlohmann::json;

Transaction ParseTransaction(const JsonReader& reader)
{
    reader.ExpectObject({"branch", "expect_revision", "allow_partial", "dry_run", "checks", "ops", "intent"});
    Transaction transaction;
    transaction.branchId = ParseBranchId(reader);
    if (reader.Has("expect_revision")) {
        transaction.expectRevision = reader.Integer<std::uint64_t>("expect_revision");
    }
    transaction.isAtomic = !reader.Bool("allow_partial", false); // unset: all-or-nothing (M3-T3)
    transaction.isDryRun = reader.Bool("dry_run", false);
    transaction.checks = ParseChecks(reader);
    for (const JsonReader& op : reader.Array("ops", k_maxLineBytes)) {
        transaction.ops.push_back(ParseOp(op));
    }
    transaction.intent = reader.String("intent", k_maxLineBytes);
    return transaction;
}

Request ParseRequest(const JsonReader& reader)
{
    reader.ExpectObject(
        {"apply", "undo", "fingerprint", "journal", "footprints", "optimize_placement", "route", "drc"});
    const std::string kind = reader.OnlyOneOf(
        {"apply", "undo", "fingerprint", "journal", "footprints", "optimize_placement", "route", "drc"});
    const JsonReader body = reader.Child(kind);
    if (kind == "apply") {
        return ParseTransaction(body);
    }
    if (kind == "optimize_placement") {
        return ParsePlacementRequest(body);
    }
    if (kind == "route") {
        return ParseRouteRequest(body);
    }
    if (kind == "undo") {
        body.ExpectObject({"to_revision", "intent", "checks"});
        return UndoRequest{body.Integer<std::uint64_t>("to_revision"), body.String("intent", k_maxLineBytes),
                           ParseChecks(body)};
    }
    body.ExpectObject({}); // the other requests take no fields
    if (kind == "drc") {
        return DrcRequest{};
    }
    if (kind == "fingerprint") {
        return FingerprintRequest{};
    }
    if (kind == "journal") {
        return JournalRequest{};
    }
    return FootprintsRequest{};
}

Json ErrorInfoToJson(const ErrorInfo& error)
{
    Json involved = Json::array();
    for (const ItemRef& ref : error.involved) {
        involved.push_back(ItemRefToJson(ref));
    }
    return {{"code", error.code}, {"message", error.message}, {"involved", involved}, {"hint", error.hint}};
}

std::string_view StatusName(const OpResult::Status status)
{
    switch (status) {
    case OpResult::Status::k_Ok:
        return "STATUS_OK";
    case OpResult::Status::k_Rejected:
        return "STATUS_REJECTED";
    case OpResult::Status::k_Skipped:
        return "STATUS_SKIPPED";
    }
    return "STATUS_UNSPECIFIED";
}

Json MetricsToJson(const std::int64_t unconnected, const core::Nm ratsnestLength)
{
    // The proto's DesignMetrics names.
    return {{"unrouted_connections", unconnected}, {"ratsnest_length_nm", ratsnestLength.GetValue()}};
}

// A board's metrics (the proto's DesignMetrics names), routed copper included (D1-T14).
Json MetricsToJson(const kicad::BoardMetrics& metrics)
{
    Json out = MetricsToJson(metrics.unconnected, metrics.ratsnestLength);
    out["routed_length_nm"] = metrics.routedLength.GetValue();
    out["via_count"] = metrics.vias;
    return out;
}

// An ApplyResult's fields (proto names), without its time.
Json ApplyResultBody(const ApplyResult& result)
{
    Json results = Json::array();
    for (const OpResult& op : result.results) {
        Json item{{"op_id", op.opId}, {"status", StatusName(op.status)}};
        if (op.error) {
            item["error"] = ErrorInfoToJson(*op.error);
        }
        results.push_back(std::move(item));
    }
    Json body{
        {"new_revision", result.newRevision},
        {"committed", result.isCommitted},
        {"results", results},
        {"diff", {{"modified", result.modifiedRefdes}}},
        {"metrics", MetricsToJson(result.metrics)},
        {"metrics_delta", MetricsToJson(result.metricsDelta.unconnected, result.metricsDelta.ratsnestLength)},
        {"stale_zone_ids", result.staleZoneIds},
        {"nets_not_restored", result.netsNotRestored},
        {"routing_mismatches", result.routingMismatches}};
    if (result.transactionError) {
        body["transaction_error"] = ErrorInfoToJson(*result.transactionError);
    }
    body["pours"] = PourAgeToJson(result.pours);
    if (result.check) {
        body["check"] = EditCheckToJson(*result.check);
    }
    if (!result.whyNotChecked.empty()) { // M5-T9: asked for a check, none came
        body["why_not_checked"] = result.whyNotChecked;
    }
    if (result.refill) { // M5-T10
        body["refill"] = RefillToJson(*result.refill);
    }
    return body;
}

} // namespace

ParsedRequest ParseRequestLine(const std::string_view line)
{
    if (line.size() > k_maxLineBytes) {
        return {std::nullopt, "the line is longer than 1 MB"};
    }
    std::string problem;
    const std::optional<Json> json = ParseStrictJson(line, problem);
    if (!json) {
        return {std::nullopt, problem};
    }
    try {
        return {ParseRequest(JsonReader(*json, "")), ""};
    } catch (const core::EngineException& error) {
        return {std::nullopt, error.what()};
    }
}

std::string DrcLine(const kicad::BoardInspector::DrcResult& result)
{
    const Json line{{"drc",
                     {{"errors", result.errors},
                      {"warnings", result.warnings},
                      {"count_by_type", result.countByType},
                      {"excluded_by_type", result.excludedByType},
                      {"failure", result.failure}}},
                    {"timing", {{"ms", result.durationMs}}}};
    return DumpLine(line);
}

std::string ApplyResultLine(const std::string_view kind, const ApplyResult& result)
{
    Json timing{{"ms", result.durationMs}};
    if (result.check) { // M5-T9: part of "ms"
        timing["check_ms"] = result.check->checkMs;
    }
    if (result.refill) { // M5-T10: part of "ms"
        timing["refill_ms"] = result.refill->refillMs;
    }
    const Json line{{std::string(kind), ApplyResultBody(result)}, {"timing", timing}};
    return DumpLine(line);
}

std::string OptimizeResultLine(const OptimizeResult& result)
{
    Json body = ApplyResultBody(result.apply);
    Json timing{{"ms", result.apply.durationMs}};
    if (result.report) {
        body["report"] = PlacementReportToJson(*result.report);
        timing["search"] = PlacementTimingToJson(*result.report);
    }
    const Json line{{"optimize_placement", body}, {"timing", timing}};
    return DumpLine(line);
}

std::string RouteResultLine(const RouteResult& result)
{
    Json body = ApplyResultBody(result.apply);
    Json timing = RouteTimingToJson(result.timing);
    timing["ms"] = result.apply.durationMs;
    if (result.report) {
        body["report"] = RouteReportToJson(*result.report);
    }
    if (result.loom) {
        body["loom"] = LoomStatsToJson(*result.loom);
    }
    const Json line{{"route", body}, {"timing", timing}};
    return DumpLine(line);
}

std::string PlacementScoreLine(const PlacementScore& score)
{
    return DumpLine(Json{{"placement", PlacementScoreToJson(score)}});
}

std::string FingerprintLine(const kicad::BoardFingerprint& fingerprint)
{
    const Json line{
        {"fingerprint",
         {{"hash", std::format("{:016x}", fingerprint.hash)}, {"text_bytes", fingerprint.textBytes}}}};
    return DumpLine(line);
}

std::string FootprintsLine(const std::vector<kicad::FootprintInfo>& footprints)
{
    Json list = Json::array();
    for (const kicad::FootprintInfo& footprint : footprints) {
        const kicad::FootprintPlacement& at = footprint.placement;
        list.push_back({{"uuid", footprint.id},
                        {"refdes", footprint.refdes},
                        {"position", {{"x_nm", at.anchor.x.GetValue()}, {"y_nm", at.anchor.y.GetValue()}}},
                        {"rotation_ddeg", at.angle.GetValue()},
                        {"side", at.isOnBottom ? "SIDE_BOTTOM" : "SIDE_TOP"},
                        {"locked", at.isLocked}});
    }
    const Json line{{"footprints", list}};
    return DumpLine(line);
}

std::string ErrorLine(const std::string_view code, const std::string_view message)
{
    const Json line{{"error", {{"code", code}, {"message", message}}}};
    return DumpLine(line);
}

} // namespace perfboard::kernel
