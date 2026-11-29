// License: GPL-3.0-or-later (part of perfboard-engine, which links KiCad).

#include "HelloTooThin.hpp"

#include "perfboard/analysis/EstimateWords.hpp"
#include "perfboard/analysis/PowerLoops.hpp"
#include "perfboard/core/EngineException.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <format>
#include <fstream>
#include <optional>
#include <string>
#include <string_view>

namespace perfboard::engine_app {

namespace {

namespace analysis = perfboard::analysis;

constexpr std::size_t k_shown = 20; // longest list `hello` prints; the counts stay whole

// Each literal piece ends at a word's end, so the text reads whole.
constexpr std::string_view k_estimate =
    "an estimate from the copper's geometry and the given currents, not a measurement: the needed width is "
    "calc::CalculateTrackWidth's (Brooks and Adam's fit of IPC-2152's charts, the MCP tool "
    "calc_track_width's own function), the copper thickness the stackup's; the narrowest track of each "
    "given net on each layer is set against it; a rise is a figure of the fit for a long track, not a "
    "temperature the copper reaches (docs/design/physics-estimates.md)";
constexpr std::string_view k_heuristics =
    "heuristic, our own: a pour of the net on the layer is said as maybe harmless (it carries current "
    "too); a thin track whose centre line lies inside a pad or a fill of its own net on its layer (sampled "
    "every 0.1 mm; fills only when not stale) is not judged; a rise by the fit over 3 times the allowed one "
    "is read as far too thin, not as a temperature; copper outside 0.5 to 3 oz is said, not refused";
constexpr std::string_view k_switchNodeLeavesOut =
    "tracks only: the net's pours, its vias' barrels and the pads are left out";

nlohmann::json CantKnow()
{
    nlohmann::json list = nlohmann::json::array();
    list.push_back(
        "the current: given by the caller, never known from the board; a net with no current reads not "
        "checked");
    list.push_back(
        "inner layers heat differently: only 2 oz has a sourced fit, other weights read not checked");
    list.push_back(
        "the copper weight: the stackup's as drawn (or KiCad's default when assumed); a fab's plating on "
        "outer layers is not known");
    list.push_back("a pour or a second track in parallel carries current too: a pour on the layer is said, a "
                   "parallel track is not seen");
    list.push_back(
        "a short neck heats less than a long thin track (Brooks and Adam, Table 5-1, p. 31: a shorter "
        "track ran cooler): each finding gives the length of its thin tracks");
    list.push_back("vias and pads: their current is not checked");
    list.push_back(
        "a switched or pulsed current heats by its RMS value, not its average: the given current should "
        "be that");
    list.push_back("the fit's range of width, current and rise has no source yet");
    list.push_back("the heat around the track: the rise is above the board around the track; the ambient "
                   "temperature is not known; a switch node lies between the charger and the inductor, which "
                   "heat that copper too");
    list.push_back("a thin track's own copper: only its centre line is sampled (every 0.1 mm) against its "
                   "net's pads and fills, not its edges; a gap under 0.1 mm can fall between two samples");
    return list;
}

using perfboard::analysis::ToMm;

nlohmann::json PointJson(const perfboard::model::Point& point)
{
    return nlohmann::json::array({ToMm(point.x), ToMm(point.y)});
}

std::string LayerName(const perfboard::model::Copper& copper, const std::int32_t layer)
{
    const std::optional<std::size_t> index = perfboard::model::StackIndexOf(copper.GetStackupConst(), layer);
    return index ? copper.GetStackupConst().layers[*index].name : std::to_string(layer);
}

nlohmann::json SourceJson(const perfboard::calc::Source& source)
{
    return {
        {"kind", source.kind}, {"title", source.title}, {"locator", source.locator}, {"quote", source.quote}};
}

nlohmann::json CitedJson(const perfboard::calc::CitedNumber& cited)
{
    return {{"value", cited.value}, {"source", SourceJson(cited.source)}};
}

perfboard::calc::CitedNumber ReadCited(const nlohmann::json& cited)
{
    const nlohmann::json& source = cited.at("source");
    return {cited.at("value").get<double>(),
            {source.at("kind").get<std::string>(), source.at("title").get<std::string>(),
             source.at("locator").get<std::string>(), source.value("quote", std::string())}};
}

nlohmann::json PieceJson(const analysis::TrackPiece& piece)
{
    return {{"from_mm", PointJson(piece.start)},
            {"to_mm", PointJson(piece.end)},
            {"width_mm", ToMm(piece.width)},
            {"length_mm", ToMm(piece.lengthNm)},
            {"arc", piece.isArc}};
}

nlohmann::json CheckJson(const perfboard::model::Board& model, const perfboard::model::Copper& copper,
                         const std::vector<analysis::NetCurrent>& currents,
                         const analysis::LayerWidthCheck& check)
{
    const analysis::NetCurrent& given = currents[check.given];
    nlohmann::json thin = nlohmann::json::array();
    for (std::size_t k = 0; k < std::min(k_shown, check.thinPieces.size()); ++k) {
        thin.push_back(PieceJson(check.thinPieces[k]));
    }
    const auto optionalNm = [](const std::optional<perfboard::core::Nm>& length) {
        return length ? nlohmann::json(length->GetValue()) : nlohmann::json(nullptr);
    };
    return {{"net", model.GetDesignConst().netNames[check.net.value]},
            {"layer", LayerName(copper, check.layer)},
            {"outer", check.isOuter},
            {"verdict", std::string(analysis::WidthVerdictName(check.verdict))},
            {"current_ma", CitedJson(given.currentMa)},
            {"temperature_rise_c", CitedJson(given.temperatureRiseC)},
            {"copper_um",
             {{"value", static_cast<double>(check.copperThickness.GetValue()) / 1e3},
              {"source", SourceJson(check.copperSource)}}},
            {"copper_outside_fit", check.isCopperOutsideFit},
            {"narrowest", PieceJson(check.narrowest)},
            {"tracks", check.pieces},
            {"track_length_mm", ToMm(check.trackLengthNm)},
            {"needed_width_nm", optionalNm(check.neededWidth)},
            {"needed_width_mm",
             check.neededWidth ? nlohmann::json(ToMm(*check.neededWidth)) : nlohmann::json(nullptr)},
            {"needed_width_formula", check.widthFormula},
            {"needed_width_source", SourceJson(check.widthSource)},
            {"rise_far_outside_fit", check.isRiseFarOutsideFit},
            {"covered_thin_tracks", check.coveredThinPieces},
            {"zero_length_tracks", check.zeroLengthPieces},
            {"rise_at_narrowest_c",
             check.riseAtNarrowestC ? nlohmann::json(*check.riseAtNarrowestC) : nlohmann::json(nullptr)},
            {"thin_tracks_count", check.thinPieces.size()},
            {"thin_tracks", std::move(thin)},
            {"thin_length_mm", ToMm(check.thinLengthNm)},
            {"pour_on_layer", check.hasPourOnLayer},
            {"why", check.why}};
}

nlohmann::json SwitchNodesJson(const perfboard::model::Board& model, const perfboard::model::Copper& copper)
{
    const analysis::PowerLoopsResult loops =
        analysis::MeasurePowerLoops(model, analysis::FindHotLoops(model), {});
    const perfboard::model::Design& design = model.GetDesignConst();
    nlohmann::json nodes = nlohmann::json::array();
    for (const analysis::SwitchNodeTracks& node : analysis::MeasureSwitchNodeTracks(copper, loops)) {
        nlohmann::json pours = nlohmann::json::array();
        for (const std::int32_t layer : node.pourLayers) {
            pours.push_back(LayerName(copper, layer));
        }
        nodes.push_back({{"ic", design.partNames[node.ic.value]},
                         {"net", design.netNames[node.net.value]},
                         {"straight_mm", ToMm(node.straightNm)},
                         {"routed_mm", ToMm(node.trackLengthNm)},
                         {"tracks", node.pieces},
                         {"vias", node.vias},
                         {"narrowest_mm", node.narrowestWidth ? nlohmann::json(ToMm(*node.narrowestWidth))
                                                              : nlohmann::json(nullptr)},
                         {"pour_layers", std::move(pours)},
                         {"leaves_out", k_switchNodeLeavesOut}});
    }
    return nodes;
}

nlohmann::json NetNames(const perfboard::model::Board& model,
                        const std::vector<perfboard::model::NetIndex>& nets, const std::size_t shown)
{
    nlohmann::json names = nlohmann::json::array();
    for (std::size_t k = 0; k < std::min(shown, nets.size()); ++k) {
        names.push_back(model.GetDesignConst().netNames[nets[k].value]);
    }
    return names;
}

} // namespace

std::vector<analysis::NetCurrent> ReadCurrents(const std::string& path)
{
    std::ifstream file(path);
    if (!file) {
        throw perfboard::core::EngineException(perfboard::core::ErrorCode::k_IoError,
                                               "can't read the currents file " + path);
    }
    try {
        const nlohmann::json root = nlohmann::json::parse(file);
        std::vector<analysis::NetCurrent> currents;
        for (const nlohmann::json& net : root.at("nets")) {
            currents.push_back({net.at("net").get<std::string>(), ReadCited(net.at("current_ma")),
                                ReadCited(net.at("temperature_rise_c"))});
        }
        return currents;
    } catch (const nlohmann::json::exception& error) {
        throw perfboard::core::EngineException(
            perfboard::core::ErrorCode::k_InvalidArgument,
            std::format("the currents file {} is not {{\"nets\": [{{\"net\", \"current_ma\", "
                        "\"temperature_rise_c\"}}]}} with each number as {{\"value\", \"source\"}}: {}",
                        path, error.what()));
    }
}

nlohmann::json TooThinJson(const perfboard::model::Board& model, const perfboard::model::Copper& copper,
                           const std::vector<analysis::NetCurrent>& currents, const std::string& currentsFile,
                           const perfboard::model::RoutingFacts* pads)
{
    const auto start = std::chrono::steady_clock::now();
    const analysis::TooThinResult result = analysis::FindTooThinTracks(model, copper, currents, pads);
    nlohmann::json switchNodes = SwitchNodesJson(model, copper);
    const double ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    nlohmann::json checks = nlohmann::json::array();
    for (const analysis::LayerWidthCheck& check : result.checks) {
        checks.push_back(CheckJson(model, copper, currents, check));
    }
    nlohmann::json method = nlohmann::json::array();
    for (const perfboard::calc::Source& source : result.methodSources) {
        method.push_back(SourceJson(source));
    }
    nlohmann::json givenWithNoTracks =
        NetNames(model, result.givenWithNoTracks, result.givenWithNoTracks.size());
    return {{"limits_brief", std::string(analysis::TooThinWords().limitsBrief)},
            {"estimate", k_estimate},
            {"heuristics", k_heuristics},
            {"cant_know", CantKnow()},
            {"currents_file", currentsFile.empty() ? nlohmann::json(nullptr) : nlohmann::json(currentsFile)},
            {"nets_given", currents.size()},
            {"too_thin_count", result.tooThinCount},
            {"covered_count", result.coveredCount},
            {"fills_used_for_cover", result.areFillsUsedForCover},
            {"pads_used_for_cover", result.arePadsUsedForCover},
            {"wide_enough_count", result.wideEnoughCount},
            {"not_checked_count", result.notCheckedCount},
            {"checks", std::move(checks)},
            {"nets_with_no_current_count", result.netsWithNoCurrent.size()},
            {"nets_with_no_current", NetNames(model, result.netsWithNoCurrent, k_shown)},
            {"given_not_on_board", result.givenNotOnBoard},
            {"given_with_no_tracks", std::move(givenWithNoTracks)},
            {"given_twice", result.givenTwice},
            {"tracks_with_no_net", result.tracksWithNoNet},
            {"stackup_assumed", result.isStackupAssumed},
            {"stackup_why_assumed", result.whyStackupAssumed},
            {"method", std::move(method)},
            {"method_warnings", result.warnings},
            {"switch_nodes", std::move(switchNodes)},
            {"ms", ms}};
}

} // namespace perfboard::engine_app
