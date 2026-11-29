// JsonRoute (D1-T13): a route job request from JSON and its report to JSON (used by JsonCodec), and what the
// journal file keeps of a route, to JSON and back: the router's run and a routing step's summary
// (Journal.hpp; used by JournalJson.cpp). Internal to perfboard_kernel (it exposes nlohmann/json).
//
// A request uses the proto's RouteJob names (as D1-T14 and M7-T5 extend it): {"branch": {...},
// "expect_revision": N, "intent": "...", "max_passes": 0, "time_budget_ms": 0, "clear_existing": false,
// "allow_rip_up": false, "router": "loom" | "freerouting", "allowed_layers": [0, 2], "loom_fallback": true};
// every field may be left out (0: Freerouting's own pass budget, no time budget; Loom, the default since
// M7b-T16; every layer the board allows each net; Loom's fallback as k_isLoomFallbackOnByDefault says: off).
// RouteJob's other fields (nets, classes, candidates) are unknown fields here.
//
// A Loom route's journal entry keeps its track list (M7-T5): each track as {"kind": "segment" | "arc" |
// "via", "net": "...", "layer": "F.Cu", "start": [x, y], "end": [x, y], "width": nm}, an arc with "mid": [x,
// y], a via with "end_layer", "drill" and "free" (and its "end" left out: it is the start). Layers by name,
// so a renumbering in KiCad can't move a track (kicad::CopperLayerName).

#pragma once

#include "perfboard/kernel/JsonReader.hpp"
#include "perfboard/kernel/RouteRequest.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/SpecctraRouter.hpp"
#include "perfboard/kicad/TrackData.hpp"

#include <nlohmann/json.hpp>
#include <string_view>
#include <vector>

namespace perfboard::kernel {

// Throws core::EngineException (k_InvalidArgument) for bad input (see JsonReader).
[[nodiscard]] RouteRequest ParseRouteRequest(const JsonReader& reader);
// What the route did, without times (the same in every run of the same request on the same board).
[[nodiscard]] nlohmann::json RouteReportToJson(const RouteReport& report);
[[nodiscard]] nlohmann::json RouteTimingToJson(const RouteTiming& timing);
// What Loom did, connection by connection (M7-T11): deterministic, not in the journal.
[[nodiscard]] nlohmann::json LoomStatsToJson(const LoomStats& stats);

[[nodiscard]] nlohmann::json RouterToJson(const kicad::RouterRun& run);
// Throws core::EngineException (k_InvalidArgument) for bad input (see JsonReader).
[[nodiscard]] kicad::RouterRun ParseRouter(const JsonReader& reader);

[[nodiscard]] nlohmann::json RoutingToJson(const kicad::RoutingSummary& summary);
[[nodiscard]] kicad::RoutingSummary ParseRouting(const JsonReader& reader);

// A Loom route's track list (M7-T5). Its text (`TracksToJson(tracks).dump()`) is what
// RouterRun::outputSha256 hashes for Loom. ParseTracks throws core::EngineException (k_InvalidArgument) for
// bad input; it checks the shape only (the board's own checks are BoardEditor::ImportTracks').
[[nodiscard]] nlohmann::json TracksToJson(const std::vector<kicad::TrackData>& tracks);
[[nodiscard]] std::vector<kicad::TrackData> ParseTracks(const JsonReader& reader, std::string_view key);

} // namespace perfboard::kernel
