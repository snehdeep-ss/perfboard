// JsonRoute (D1-T13): JsonRoute.hpp says what. About 440 lines, over STRUCTURE.md's ~400: each JSON form here
// (the route job, its report and times, Loom's counts, the journal's router run and track list) is read and
// written side by side, so a key can't change on one side only; splitting them would part a reader from its
// writer.

#include "perfboard/kernel/JsonRoute.hpp"

#include "perfboard/kernel/JsonCodec.hpp"
#include "perfboard/kernel/JsonOps.hpp"
#include "perfboard/kicad/LoomCrossCheck.hpp"
#include "perfboard/kicad/TrackData.hpp"

#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace perfboard::kernel {

namespace {

using Json = nlohmann::json;

constexpr std::size_t k_maxItems = k_maxLineBytes; // counts are bounded by the line anyway

// 16 hex digits, as JsonReader::Hex64 reads them back.
std::string HexText(const std::uint64_t value)
{
    return std::format("{:016x}", value);
}

// What a route did with the board's own tracks (D1-T14). An entry written before (D1-T13) has no field: its
// import replaced every unlocked track, as a rip-up's does, so it replays exactly as one.
kicad::ExistingTracks ParseExisting(const JsonReader& reader)
{
    if (!reader.Has("existing")) {
        return kicad::ExistingTracks::k_RipUp;
    }
    const std::string name = reader.String("existing", k_maxLineBytes);
    for (const kicad::ExistingTracks existing :
         {kicad::ExistingTracks::k_Keep, kicad::ExistingTracks::k_RipUp, kicad::ExistingTracks::k_Clear}) {
        if (name == kicad::ExistingTracksName(existing)) {
            return existing;
        }
    }
    reader.Child("existing").Fail("expected keep, rip_up or clear");
}

// A list of KiCad layer numbers (a route job's allowed layers); empty when the key is left out.
std::vector<std::int32_t> ParseLayerNumbers(const JsonReader& reader, const std::string_view key)
{
    std::vector<std::int32_t> layers;
    constexpr std::size_t k_maxLayers = 128; // KiCad has 128 layer numbers
    for (const JsonReader& layer : reader.Array(key, k_maxLayers)) {
        layers.push_back(layer.AsInteger<std::int32_t>());
    }
    return layers;
}

Json PointToJson(const kicad::PointNm& point)
{
    return Json::array({point.x.GetValue(), point.y.GetValue()});
}

kicad::PointNm ParsePoint(const JsonReader& reader, const std::string_view key)
{
    const std::vector<JsonReader> xy = reader.Array(key, 2);
    if (xy.size() != 2) {
        reader.Child(key).Fail("expected [x, y] in nanometres");
    }
    return {core::Nm{xy[0].AsInteger<std::int64_t>()}, core::Nm{xy[1].AsInteger<std::int64_t>()}};
}

std::int32_t LayerOfName(const JsonReader& name)
{
    const std::optional<std::int32_t> layer = kicad::CopperLayerNumber(name.AsString(k_maxLineBytes));
    if (!layer) {
        name.Fail("expected a copper layer's name: F.Cu, In1.Cu to In30.Cu, B.Cu");
    }
    return *layer;
}

std::int32_t ParseLayerName(const JsonReader& reader, const std::string_view key)
{
    return LayerOfName(reader.Child(key));
}

// The journal keeps a Loom run's layers by name, as it keeps its tracks' (the job asks by number).
Json LayerNamesToJson(const std::vector<std::int32_t>& layers)
{
    Json names = Json::array();
    for (const std::int32_t layer : layers) {
        names.push_back(kicad::CopperLayerName(layer));
    }
    return names;
}

std::vector<std::int32_t> ParseLayerNames(const JsonReader& reader, const std::string_view key)
{
    std::vector<std::int32_t> layers;
    for (const JsonReader& name : reader.Array(key, kicad::k_lastInnerCopper + 2)) {
        layers.push_back(LayerOfName(name));
    }
    return layers;
}

const char* KindName(const kicad::TrackKind kind)
{
    switch (kind) {
    case kicad::TrackKind::k_Arc:
        return "arc";
    case kicad::TrackKind::k_Via:
        return "via";
    case kicad::TrackKind::k_Segment:
        break;
    }
    return "segment";
}

Json TrackToJson(const kicad::TrackData& track)
{
    Json json = {{"kind", KindName(track.kind)},
                 {"net", track.net},
                 {"layer", kicad::CopperLayerName(track.layer)},
                 {"start", PointToJson(track.start)},
                 {"width", track.width.GetValue()}};
    if (track.kind == kicad::TrackKind::k_Via) {
        json["end_layer"] = kicad::CopperLayerName(track.endLayer);
        json["drill"] = track.drill.GetValue();
        json["free"] = track.isFree;
        return json;
    }
    json["end"] = PointToJson(track.end);
    if (track.kind == kicad::TrackKind::k_Arc) {
        json["mid"] = PointToJson(track.mid);
    }
    return json;
}

kicad::TrackData ParseTrack(const JsonReader& reader)
{
    reader.ExpectObject(
        {"kind", "net", "layer", "end_layer", "start", "mid", "end", "width", "drill", "free"});
    kicad::TrackData track;
    const std::string kind = reader.String("kind", k_maxLineBytes);
    track.net = reader.String("net", k_maxLineBytes);
    track.layer = ParseLayerName(reader, "layer");
    track.endLayer = track.layer;
    track.start = ParsePoint(reader, "start");
    track.width = core::Nm{reader.Integer<std::int64_t>("width")};
    if (kind == "via") {
        reader.ExpectObject({"kind", "net", "layer", "end_layer", "start", "width", "drill", "free"});
        track.kind = kicad::TrackKind::k_Via;
        track.endLayer = ParseLayerName(reader, "end_layer");
        track.end = track.start;
        track.drill = core::Nm{reader.Integer<std::int64_t>("drill")};
        track.isFree = reader.Bool("free", false);
        return track;
    }
    track.end = ParsePoint(reader, "end");
    if (kind == "arc") {
        reader.ExpectObject({"kind", "net", "layer", "start", "mid", "end", "width"});
        track.kind = kicad::TrackKind::k_Arc;
        track.mid = ParsePoint(reader, "mid");
        return track;
    }
    if (kind != "segment") {
        reader.Child("kind").Fail("expected segment, arc or via");
    }
    reader.ExpectObject({"kind", "net", "layer", "start", "end", "width"});
    return track;
}

} // namespace

Json TracksToJson(const std::vector<kicad::TrackData>& tracks)
{
    Json json = Json::array();
    for (const kicad::TrackData& track : tracks) {
        json.push_back(TrackToJson(track));
    }
    return json;
}

std::string TracksText(const std::vector<kicad::TrackData>& tracks)
{
    return TracksToJson(tracks).dump();
}

std::vector<kicad::TrackData> ParseTracks(const JsonReader& reader, const std::string_view key)
{
    std::vector<kicad::TrackData> tracks;
    for (const JsonReader& track : reader.Array(key, k_maxItems)) {
        tracks.push_back(ParseTrack(track));
    }
    return tracks;
}

RouteRequest ParseRouteRequest(const JsonReader& reader)
{
    reader.ExpectObject({"branch", "expect_revision", "intent", "max_passes", "time_budget_ms",
                         "clear_existing", "allow_rip_up", "router", "allowed_layers", "loom_fallback"});
    RouteRequest request;
    request.branchId = ParseBranchId(reader);
    if (reader.Has("expect_revision")) {
        request.expectRevision = reader.Integer<std::uint64_t>("expect_revision");
    }
    request.intent = reader.String("intent", k_maxLineBytes);
    request.maxPasses = reader.Integer<std::int32_t>("max_passes", 0);
    request.timeBudgetMs = reader.Integer<std::int32_t>("time_budget_ms", 0);
    request.clearExisting = reader.Bool("clear_existing", false);
    request.allowRipUp = reader.Bool("allow_rip_up", false);
    if (reader.Has("router")) { // which names are known is the Session's check (INVALID_JOB with a hint)
        request.router = reader.String("router", k_maxLineBytes);
    }
    request.allowedLayers = ParseLayerNumbers(reader, "allowed_layers");
    if (reader.Has("loom_fallback")) { // left out: unset, so the engine's default (IsLoomFallbackOn)
        request.loomFallback = reader.Bool("loom_fallback", false); // there: the fallback value is never used
    }
    return request;
}

Json RouteReportToJson(const RouteReport& report)
{
    return {{"router", RouterToJson(report.run)},
            {"created_items", report.createdItems},
            {"removed_items", report.removedItems},
            {"session_items_skipped", report.sessionItemsSkipped},
            {"connections", report.connections},
            {"unrouted_before", report.unroutedBefore},
            {"unrouted_after", report.unroutedAfter},
            {"completion", Completion(report)},
            {"routed_length_nm", report.routedLength.GetValue()},
            {"via_count", report.vias},
            {"stacked_vias", report.stackedVias}};
}

Json RouteTimingToJson(const RouteTiming& timing)
{
    return {{"export_ms", timing.exportMs},
            {"router_ms", timing.routerMs},
            {"import_ms", timing.importMs},
            {"refill_ms", timing.refillMs},
            {"plan_ms", timing.planMs},
            {"retry_ms", timing.retryMs},
            {"rip_up_ms", timing.ripUpMs},
            {"search_ms", timing.searchMs},
            {"slowest_walkaround_call_ms", timing.slowestWalkaroundCallMs},
            {"slowest_shove_call_ms", timing.slowestShoveCallMs},
            {"first_pass_ms", timing.firstPassMs},
            {"thermal_check_ms", timing.thermalCheckMs},
            {"pour_check_ms", timing.pourCheckMs},
            {"thermal_repair_ms", timing.thermalRepairMs}};
}

namespace {

const char* PieceKindName(const kicad::TrackKind kind) noexcept
{
    switch (kind) {
    case kicad::TrackKind::k_Segment:
        return "track";
    case kicad::TrackKind::k_Arc:
        return "arc";
    case kicad::TrackKind::k_Via:
        return "via";
    }
    return "track";
}

// M7b-T7: KiCad's router's check of a finished Loom route: the pieces checked, the differences, and each one
// with what it hit (as the trace writes a collision, LoomDraw.cpp).
Json CrossCheckToJson(const kicad::CrossCheck& check)
{
    if (!check.error.empty()) {
        return {{"error", check.error}};
    }
    Json list = Json::array();
    for (const kicad::CrossCheckDifference& difference : check.differences) {
        const kicad::TrackData& piece = difference.piece;
        Json hits = Json::array();
        for (const kicad::PieceHit& hit : difference.hits) {
            Json one = {{"kind", kicad::HitKindName(hit.kind)},
                        {"name", hit.name},
                        {"net", hit.net},
                        {"drawn", hit.isDrawn},
                        {"x_nm", hit.at.x.GetValue()},
                        {"y_nm", hit.at.y.GetValue()},
                        {"clearance_nm", hit.clearanceNm}};
            if (hit.shortNm) {
                one["short_nm"] = *hit.shortNm;
            }
            hits.push_back(std::move(one));
        }
        list.push_back({{"piece", PieceKindName(piece.kind)},
                        {"net", piece.net},
                        {"layer", kicad::CopperLayerName(piece.layer)},
                        {"ax_nm", piece.start.x.GetValue()},
                        {"ay_nm", piece.start.y.GetValue()},
                        {"bx_nm", piece.end.x.GetValue()},
                        {"by_nm", piece.end.y.GetValue()},
                        {"hits", std::move(hits)}});
    }
    return {{"pieces", check.pieces},
            {"differences", static_cast<std::int64_t>(check.differences.size())},
            {"list", std::move(list)}};
}

} // namespace

Json LoomStatsToJson(const LoomStats& stats)
{
    Json line = {{"planned", stats.planned},
                 {"plan_rounds", stats.planRounds},
                 {"plan_overflow", stats.planOverflow},
                 {"drawn_planned", stats.drawnPlanned},
                 {"drawn_free", stats.drawnFree},
                 {"joined", stats.joined},
                 {"drawn_retry", stats.drawnRetry},
                 {"drawn_rip_up", stats.drawnRipUp},
                 {"failed", stats.failed},
                 {"not_tried", stats.notTried},
                 {"rip_up_tries", stats.ripUpTries},
                 {"rip_up_passes", stats.ripUpPasses},
                 {"rip_up_cut_short", stats.isRipUpCutShort},
                 {"searches", stats.searches},
                 {"search_refused", stats.searchRefused},
                 {"search_kept", stats.searchKept},
                 {"paths_written", stats.pathsWritten},
                 {"paths_fell_back", stats.pathsFellBack},
                 {"stacked_vias_dropped", stats.stackedViasDropped},
                 {"vias_cleaned", stats.viasCleaned},
                 {"own_check_refused", stats.ownCheckRefused},
                 {"refused_by_walls", stats.refusedByWalls},
                 {"refused_by_copper", stats.refusedByCopper},
                 {"refused_by_own_via", stats.refusedByOwnVia},
                 {"no_access", stats.noAccess},
                 {"thermal_starved", stats.thermalStarved},
                 {"thermal_left", stats.thermalLeft},
                 {"thermal_rounds", stats.thermalRounds},
                 {"thermal_redrawn", stats.thermalRedrawn},
                 {"thermal_redrawn_left", stats.thermalRedrawnLeft},
                 {"fallback_tries", stats.fallbackTries},
                 {"drawn_fallback", stats.drawnFallback},
                 {"pour_walled_in", stats.pourWalledIn},
                 {"pour_no_site", stats.pourNoSite},
                 {"pour_joined", stats.pourJoined},
                 {"pour_vias", stats.pourVias},
                 {"pour_thin_stubs", stats.pourThinStubs},
                 {"pour_unjoined", stats.pourUnjoined},
                 {"pour_vias_kept_unjoined", stats.pourViasKeptUnjoined},
                 {"pour_dropped", stats.pourDropped},
                 {"pour_trimmed", stats.pourTrimmed},
                 {"pour_vias_unchecked", stats.pourViasUnchecked},
                 {"pour_plan_failed", stats.pourPlanFailed},
                 {"vias", stats.vias},
                 {"passed_waypoints", stats.passedWaypoints}};
    if (stats.walkaroundLimitsFired >= 0) { // counted only when asked (SessionOptions::isCountingTimeLimits)
        line["limits_fired"] = {{"walkaround", stats.walkaroundLimitsFired},
                                {"shove", stats.shoveLimitsFired}};
    }
    if (stats.crossCheck) { // checked only when asked (SessionOptions::isCrossCheckingLoom)
        line["cross_check"] = CrossCheckToJson(*stats.crossCheck);
    }
    return line;
}

Json RouterToJson(const kicad::RouterRun& run)
{
    if (run.router == k_loomName) { // Loom has no binary, DSN or session: its track list's hash instead
        Json loom = {{"name", run.router},
                     {"version", run.version},
                     {"tracks_sha256", run.outputSha256},
                     {"existing", kicad::ExistingTracksName(run.existing)},
                     {"allowed_layers", LayerNamesToJson(run.allowedLayers)},
                     {"rules_left_to_drc", run.rulesLeftToDrc},
                     {"nets_not_tried", run.netsNotTried},
                     {"may_have_hit_time_limit", run.mayHaveHitTimeLimit}};
        if (run.loomFallback) { // every Loom route since M7b-T8 says it
            loom["loom_fallback"] = *run.loomFallback;
        }
        return loom;
    }
    return {{"name", run.router},
            {"version", run.version},
            {"binary_sha256", run.binarySha256},
            {"arguments", run.arguments},
            {"dsn_edits", run.dsnEdits},
            {"dsn_sha256", run.dsnSha256},
            {"session_sha256", run.outputSha256},
            {"existing", kicad::ExistingTracksName(run.existing)}};
}

kicad::RouterRun ParseRouter(const JsonReader& reader)
{
    if (reader.Has("name") && reader.String("name", k_maxLineBytes) == k_loomName) {
        // Loom 0.1's entries (M7-T5, T6) have no rules_left_to_drc and nets_not_tried; those before 0.4
        // (M7-T12b) no may_have_hit_time_limit; those before M7b-T8's second commit no loom_fallback.
        reader.ExpectObject({"name", "version", "tracks_sha256", "existing", "allowed_layers",
                             "rules_left_to_drc", "nets_not_tried", "may_have_hit_time_limit",
                             "loom_fallback"});
        kicad::RouterRun run;
        run.router = k_loomName;
        run.version = reader.String("version", k_maxLineBytes);
        run.outputSha256 = reader.Hex("tracks_sha256", 64);
        run.existing = ParseExisting(reader);
        run.allowedLayers = ParseLayerNames(reader, "allowed_layers");
        if (reader.Has("rules_left_to_drc")) {
            run.rulesLeftToDrc = reader.Strings("rules_left_to_drc", k_maxItems, k_maxLineBytes);
        }
        if (reader.Has("nets_not_tried")) {
            run.netsNotTried = reader.Strings("nets_not_tried", k_maxItems, k_maxLineBytes);
        }
        run.mayHaveHitTimeLimit = reader.Bool("may_have_hit_time_limit", false);
        if (reader.Has("loom_fallback")) { // left out (an older entry): not known, never today's default
            run.loomFallback = reader.Bool("loom_fallback", false); // there: the fallback value is never used
        }
        return run;
    }
    reader.ExpectObject({"name", "version", "binary_sha256", "arguments", "dsn_edits", "dsn_sha256",
                         "session_sha256", "existing"});
    kicad::RouterRun run; // Loom's fields stay empty
    run.router = reader.String("name", k_maxLineBytes);
    run.version = reader.String("version", k_maxLineBytes);
    run.binarySha256 = reader.Hex("binary_sha256", 64);
    run.arguments = reader.Strings("arguments", k_maxItems, k_maxLineBytes);
    run.dsnEdits = reader.Strings("dsn_edits", k_maxItems, k_maxLineBytes);
    run.dsnSha256 = reader.Hex("dsn_sha256", 64);
    run.outputSha256 = reader.Hex("session_sha256", 64);
    run.existing = ParseExisting(reader);
    return run;
}

// A routing step as the journal file keeps it: its summary only (Journal.hpp, RoutingStep).
Json RoutingToJson(const kicad::RoutingSummary& summary)
{
    Json fills = Json::array();
    for (const kicad::ZoneLayerDigest& fill : summary.fillDigestsAfter) {
        fills.push_back({{"zone_id", fill.zoneId},
                         {"layer", fill.layer},
                         {"hash_a", HexText(fill.hashA)},
                         {"hash_b", HexText(fill.hashB)}});
    }
    return {{"created_ids", summary.createdIds},
            {"removed_ids", summary.removedIds},
            {"texts_sha256", summary.textsSha256},
            {"fills_after", fills}};
}

kicad::RoutingSummary ParseRouting(const JsonReader& reader)
{
    reader.ExpectObject({"created_ids", "removed_ids", "texts_sha256", "fills_after"});
    kicad::RoutingSummary summary{reader.Strings("created_ids", k_maxItems, k_maxLineBytes),
                                  reader.Strings("removed_ids", k_maxItems, k_maxLineBytes),
                                  reader.Hex("texts_sha256", 64),
                                  {}};
    for (const JsonReader& fill : reader.Array("fills_after", k_maxItems)) {
        fill.ExpectObject({"zone_id", "layer", "hash_a", "hash_b"});
        summary.fillDigestsAfter.push_back({fill.String("zone_id", k_maxLineBytes),
                                            fill.Integer<std::int32_t>("layer"), fill.Hex64("hash_a"),
                                            fill.Hex64("hash_b")});
    }
    return summary;
}

} // namespace perfboard::kernel
