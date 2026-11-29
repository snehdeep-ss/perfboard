// License: GPL-3.0-or-later (part of perfboard-engine, which links KiCad).

#include "HelloReturnPath.hpp"

#include "perfboard/analysis/EstimateWords.hpp"
#include "perfboard/analysis/NetRoles.hpp"
#include "perfboard/analysis/ReturnPath.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <vector>

namespace perfboard::engine_app {

namespace {

double ToMm(const perfboard::core::Nm length)
{
    return static_cast<double>(length.GetValue()) / 1e6;
}

// A point in mm, as [x, y].
nlohmann::json PointJson(const perfboard::model::Point& point)
{
    return nlohmann::json::array({ToMm(point.x), ToMm(point.y)});
}

nlohmann::json OptionalMm(const std::optional<perfboard::core::Nm>& length)
{
    return length ? nlohmann::json(ToMm(*length)) : nlohmann::json(nullptr);
}

std::string LayerName(const perfboard::model::Copper& copper, const std::int32_t layer)
{
    const std::optional<std::size_t> index = perfboard::model::StackIndexOf(copper.GetStackupConst(), layer);
    return index ? copper.GetStackupConst().layers[*index].name : std::to_string(layer);
}

nlohmann::json GapJson(const perfboard::model::Board& model, const perfboard::model::Copper& copper,
                       const perfboard::analysis::GapCrossing& gap)
{
    const std::vector<std::string>& nets = model.GetDesignConst().netNames;
    nlohmann::json planes = nlohmann::json::array();
    for (const perfboard::model::NetIndex net : gap.planeNets) {
        planes.push_back(nets[net.value]);
    }
    nlohmann::json references = nlohmann::json::array();
    for (const std::int32_t layer : gap.referenceLayers) {
        references.push_back(LayerName(copper, layer));
    }
    return {{"net", nets[gap.net.value]},
            {"layer", LayerName(copper, gap.layer)},
            {"references", references},
            {"kind", std::string(perfboard::analysis::GapKindName(gap.kind))},
            {"start_mm", PointJson(gap.start)},
            {"end_mm", PointJson(gap.end)},
            {"middle_mm", PointJson(gap.middle)},
            {"length_mm", ToMm(gap.lengthNm)},
            {"reach_mm", nlohmann::json::array({OptionalMm(gap.reachLeftNm), OptionalMm(gap.reachRightNm)})},
            {"way_round_mm", OptionalMm(gap.wayRoundNm)},
            {"far_plane", gap.farPlane ? nlohmann::json{{"layer", LayerName(copper, gap.farPlane->layer)},
                                                        {"net", nets[gap.farPlane->net.value]},
                                                        {"height_mm", ToMm(gap.farPlane->heightNm)}}
                                       : nlohmann::json(nullptr)},
            {"height_mm", ToMm(gap.heightNm)},
            {"band_mm", ToMm(gap.bandNm)},
            {"plane_nets", planes},
            {"likely_fast", gap.likelyFast.value_or("")},
            {"why", gap.reason}};
}

nlohmann::json ChangeJson(const perfboard::model::Board& model, const perfboard::model::Copper& copper,
                          const perfboard::analysis::LayerChange& change)
{
    const std::vector<std::string>& nets = model.GetDesignConst().netNames;
    return {{"net", nets[change.net.value]},
            {"at_mm", PointJson(change.at)},
            {"from", LayerName(copper, change.fromLayer)},
            {"to", LayerName(copper, change.toLayer)},
            {"planes",
             nlohmann::json::array({LayerName(copper, change.fromReference), nets[change.fromPlaneNet.value],
                                    LayerName(copper, change.toReference), nets[change.toPlaneNet.value]})},
            {"nearest_return_mm", OptionalMm(change.nearestReturnNm)},
            {"likely_fast", change.likelyFast.value_or("")},
            {"why", change.reason}};
}

// The counts and the words that go with them (the lists apart).
nlohmann::json SummaryJson(const perfboard::analysis::ReturnPathResult& result)
{
    namespace analysis = perfboard::analysis;
    const auto likelyFastGaps = std::ranges::count_if(
        result.gaps, [](const analysis::GapCrossing& gap) { return gap.likelyFast.has_value(); });
    const auto withFarPlane = std::ranges::count_if(
        result.gaps, [](const analysis::GapCrossing& gap) { return gap.farPlane.has_value(); });
    const auto likelyFastChanges =
        std::ranges::count_if(result.layerChanges, [](const analysis::LayerChange& change) {
            return change.likelyFast.has_value();
        });
    const std::string unfilled =
        result.planeZonesUnfilled == 0
            ? std::string("every ground and power pour has a fill")
            : std::format(
                  "{} ground or power pours have no fill: no plane is seen under them, so where they lie "
                  "the board can't be judged (refill the pours first)",
                  result.planeZonesUnfilled);
    return {
        {"limits_brief", std::string(analysis::ReturnPathWords().limitsBrief)},
        {"estimate",
         "from the copper's geometry, not a field solver; which nets are fast is not known (likely_fast: a "
         "guess from names). A gap matters only for fast edges: on slow nets (I2C, a thermistor line) it is "
         "usually harmless. The 90 % band and the capacitor's 5.08 mm are our own heuristics. Only the "
         "neighbour layer is taken as a track's reference: a plane two layers away is named (far_plane) when "
         "it "
         "lies under a gap, but not judged, so such a finding may be harmless. "
         "docs/design/physics-estimates.md"},
        {"gap_count", result.gaps.size()},
        {"gaps_with_far_plane", withFarPlane},
        {"likely_fast_gaps", likelyFastGaps},
        {"layer_change_count", result.layerChanges.size()},
        {"likely_fast_changes", likelyFastChanges},
        {"signal_pieces", result.signalPieces},
        {"pieces_with_no_plane", result.piecesWithNoPlane},
        {"signal_vias_changing", result.signalViasChanging},
        {"vias_with_no_plane_near", result.viasWithNoPlaneNear},
        {"unknown_nets", result.unknownNets},
        {"has_tracks", result.hasTracks},
        {"stackup_assumed", result.isStackupAssumed},
        {"fills_stale", result.areFillsStale},
        {"plane_zones_unfilled", result.planeZonesUnfilled},
        {"plane_zones_unfilled_means", unfilled}};
}

} // namespace

nlohmann::json ReturnPathJson(const perfboard::model::Board& model, const perfboard::model::Copper& copper)
{
    namespace analysis = perfboard::analysis;
    constexpr std::size_t k_shown = 20;
    const auto start = std::chrono::steady_clock::now();
    const analysis::ReturnPathResult result =
        analysis::FindReturnPathProblems(model, copper, analysis::FindNetRoles(model));
    const double ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    nlohmann::json out = SummaryJson(result);
    out["gaps"] = nlohmann::json::array();
    for (std::size_t k = 0; k < std::min(k_shown, result.gaps.size()); ++k) {
        out["gaps"].push_back(GapJson(model, copper, result.gaps[k]));
    }
    out["layer_changes"] = nlohmann::json::array();
    for (std::size_t k = 0; k < std::min(k_shown, result.layerChanges.size()); ++k) {
        out["layer_changes"].push_back(ChangeJson(model, copper, result.layerChanges[k]));
    }
    out["ms"] = ms;
    return out;
}

} // namespace perfboard::engine_app
