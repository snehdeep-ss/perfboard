// AnalyzeMapping's three reports (M5-T18): the power loops, the return paths and the tracks too thin, field
// by field from the analysis library's results, named as `hello` names them (parts by unique name, layers by
// KiCad's name), lengths in nm.

#include "perfboard/api/AnalyzeMapping.hpp"
#include "perfboard/core/Contracts.hpp"

#include <cstdint>
#include <format>
#include <optional>
#include <string>

namespace perfboard::api {

namespace {

namespace pb = engine::v2;

void SetPoint(const model::Point& in, pb::Vec2& out)
{
    out.set_x_nm(in.x.GetValue());
    out.set_y_nm(in.y.GetValue());
}

std::string LayerName(const model::Copper& copper, const std::int32_t layer)
{
    const std::optional<std::size_t> index = model::StackIndexOf(copper.GetStackupConst(), layer);
    return index ? copper.GetStackupConst().layers[*index].name : std::to_string(layer);
}

const std::string& NetName(const model::Board& board, const model::NetIndex net)
{
    return board.GetDesignConst().netNames[net.value];
}

void SetSource(const calc::Source& in, pb::Source& out)
{
    out.set_kind(in.kind);
    out.set_title(in.title);
    out.set_locator(in.locator);
    out.set_quote(in.quote);
}

void SetCited(const calc::CitedNumber& in, pb::CitedNumber& out)
{
    out.set_value(in.value);
    SetSource(in.source, *out.mutable_source());
}

void SetLoop(const model::Board& board, const analysis::MeasuredLoop& in, pb::PowerLoop& out)
{
    const model::Design& design = board.GetDesignConst();
    out.set_capacitor(design.partNames[in.capacitor.cap.value]);
    out.set_capacitor_value(design.partValues[in.capacitor.cap.value]);
    out.set_ic_pin(analysis::PadText(board, in.icPin));
    out.set_ic_ground(analysis::PadText(board, in.icGround));
    out.set_length_nm(in.length.totalNm.GetValue());
    out.set_to_pin_nm(in.length.toPinNm.GetValue());
    out.set_from_ground_nm(in.length.fromGroundNm.GetValue());
    out.set_pad_gap_nm(in.padGapNm.GetValue());
    out.set_area_no_plane_mm2(in.areaNoPlaneMm2);
}

void SetGap(const model::Board& board, const model::Copper& copper, const analysis::GapCrossing& in,
            pb::PlaneGap& out)
{
    out.set_net(NetName(board, in.net));
    out.set_layer(LayerName(copper, in.layer));
    for (const std::int32_t layer : in.referenceLayers) {
        out.add_reference_layers(LayerName(copper, layer));
    }
    out.set_kind(std::string(analysis::GapKindName(in.kind)));
    SetPoint(in.start, *out.mutable_start());
    SetPoint(in.end, *out.mutable_end());
    SetPoint(in.middle, *out.mutable_middle());
    out.set_length_nm(in.lengthNm.GetValue());
    if (in.reachLeftNm) {
        out.set_reach_left_nm(in.reachLeftNm->GetValue());
    }
    if (in.reachRightNm) {
        out.set_reach_right_nm(in.reachRightNm->GetValue());
    }
    if (in.wayRoundNm) {
        out.set_way_round_nm(in.wayRoundNm->GetValue());
    }
    out.set_height_nm(in.heightNm.GetValue());
    out.set_band_nm(in.bandNm.GetValue());
    for (const model::NetIndex net : in.planeNets) {
        out.add_plane_nets(NetName(board, net));
    }
    if (in.farPlane) {
        pb::FarPlane& far = *out.mutable_far_plane();
        far.set_layer(LayerName(copper, in.farPlane->layer));
        far.set_net(NetName(board, in.farPlane->net));
        far.set_height_nm(in.farPlane->heightNm.GetValue());
    }
    out.set_likely_fast(in.likelyFast.value_or(""));
    out.set_why(in.reason);
}

void SetChange(const model::Board& board, const model::Copper& copper, const analysis::LayerChange& in,
               pb::ReturnLayerChange& out)
{
    out.set_net(NetName(board, in.net));
    SetPoint(in.at, *out.mutable_at());
    out.set_from_layer(LayerName(copper, in.fromLayer));
    out.set_to_layer(LayerName(copper, in.toLayer));
    out.set_from_reference(LayerName(copper, in.fromReference));
    out.set_from_plane_net(NetName(board, in.fromPlaneNet));
    out.set_to_reference(LayerName(copper, in.toReference));
    out.set_to_plane_net(NetName(board, in.toPlaneNet));
    if (in.nearestReturnNm) {
        out.set_nearest_return_nm(in.nearestReturnNm->GetValue());
    }
    out.set_likely_fast(in.likelyFast.value_or(""));
    out.set_why(in.reason);
}

// "12 gaps and 29 layer changes on nets no name calls fast are counted, not listed ..."; "" when none. It
// says how to see them with what the API has (B811): a caller can't mark a net as fast (B806), only name it.
std::string SlowSummary(const analysis::ScopedReturnPath& in)
{
    if (in.slowGapsNotListed == 0 && in.slowChangesNotListed == 0) {
        return {};
    }
    return std::format(
        "{} gaps and {} layer changes on nets no name calls fast are counted, not listed (a gap "
        "matters only for fast edges; the fast guess reads net and class names only, so a fast net with a "
        "plain name is among these; ask with list_slow_findings, or name the nets in an items scope: then "
        "they are listed in full)",
        in.slowGapsNotListed, in.slowChangesNotListed);
}

void SetSpan(const analysis::TrackPiece& in, pb::TrackSpan& out)
{
    SetPoint(in.start, *out.mutable_start());
    SetPoint(in.end, *out.mutable_end());
    out.set_width_nm(in.width.GetValue());
    out.set_length_nm(in.lengthNm.GetValue());
    out.set_arc(in.isArc);
}

void SetCheck(const model::Board& board, const model::Copper& copper, const analysis::NetCurrent& given,
              const analysis::LayerWidthCheck& in, pb::TrackWidthCheck& out)
{
    out.set_net(NetName(board, in.net));
    out.set_layer(LayerName(copper, in.layer));
    out.set_outer(in.isOuter);
    out.set_verdict(std::string(analysis::WidthVerdictName(in.verdict)));
    SetCited(given.currentMa, *out.mutable_current_ma());
    SetCited(given.temperatureRiseC, *out.mutable_temperature_rise_c());
    out.mutable_copper_thickness()->set_value_nm(in.copperThickness.GetValue());
    SetSource(in.copperSource, *out.mutable_copper_thickness()->mutable_source());
    out.set_copper_outside_fit(in.isCopperOutsideFit);
    SetSpan(in.narrowest, *out.mutable_narrowest());
    out.set_tracks(static_cast<std::int32_t>(in.pieces));
    out.set_track_length_nm(in.trackLengthNm.GetValue());
    out.set_zero_length_tracks(static_cast<std::int32_t>(in.zeroLengthPieces));
    if (in.neededWidth) {
        out.set_needed_width_nm(in.neededWidth->GetValue());
    }
    out.set_needed_width_formula(in.widthFormula);
    SetSource(in.widthSource, *out.mutable_needed_width_source());
    if (in.riseAtNarrowestC) {
        out.set_rise_at_narrowest_c(*in.riseAtNarrowestC);
    }
    out.set_rise_far_outside_fit(in.isRiseFarOutsideFit);
    for (const analysis::TrackPiece& piece : in.thinPieces) {
        SetSpan(piece, *out.add_thin_tracks());
    }
    out.set_thin_length_nm(in.thinLengthNm.GetValue());
    out.set_covered_thin_tracks(static_cast<std::int32_t>(in.coveredThinPieces));
    out.set_pour_on_layer(in.hasPourOnLayer);
    out.set_why(in.why);
}

void SetSwitchNode(const model::Board& board, const model::Copper& copper,
                   const analysis::SwitchNodeTracks& in, pb::SwitchNodeRoute& out)
{
    out.set_ic(board.GetDesignConst().partNames[in.ic.value]);
    out.set_net(NetName(board, in.net));
    out.set_straight_nm(in.straightNm.GetValue());
    out.set_routed_nm(in.trackLengthNm.GetValue());
    out.set_tracks(static_cast<std::int32_t>(in.pieces));
    out.set_vias(static_cast<std::int32_t>(in.vias));
    if (in.narrowestWidth) {
        out.set_narrowest_width_nm(in.narrowestWidth->GetValue());
    }
    for (const std::int32_t layer : in.pourLayers) {
        out.add_pour_layers(LayerName(copper, layer));
    }
}

} // namespace

pb::PowerLoopsReport ToProto(const analysis::ScopedPowerLoops& in, const model::Board& board)
{
    const analysis::PowerLoopsResult& loops = in.loops;
    const model::Design& design = board.GetDesignConst();
    pb::PowerLoopsReport out;
    for (std::size_t k = 0; k < loops.hotSpecs.size(); ++k) {
        const analysis::HotLoopSpec& spec = loops.hotSpecs[k];
        pb::HotLoop& hot = *out.add_hot_loops();
        hot.set_ic(design.partNames[spec.ic.value]);
        hot.set_ic_value(design.partValues[spec.ic.value]);
        hot.set_switch_net(NetName(board, spec.switchNet));
        hot.set_kind(std::string(analysis::SwitchKindName(spec.kind)));
        hot.set_switch_node_nm(loops.switchNodeNm[k].GetValue());
        hot.set_candidates(static_cast<std::int32_t>(spec.capacitors.size()));
        if (const std::optional<analysis::MeasuredLoop>& loop = loops.hot[k]) {
            SetLoop(board, *loop, *hot.mutable_loop());
        }
        hot.set_why(spec.reason);
    }
    for (const analysis::MeasuredLoop& loop : loops.decoupling) {
        SetLoop(board, loop, *out.add_decoupling_loops());
    }
    out.set_hot_loop_total_nm(loops.hotTotalNm.GetValue());
    out.set_switch_node_total_nm(loops.switchTotalNm.GetValue());
    out.set_decoupling_total_nm(loops.decouplingTotalNm.GetValue());
    return out;
}

pb::ReturnPathReport ToProto(const analysis::ScopedReturnPath& in, const model::Board& board,
                             const model::Copper& copper)
{
    const analysis::ReturnPathResult& result = in.result;
    pb::ReturnPathReport out;
    std::int32_t likelyFastGaps = 0;
    for (const analysis::GapCrossing& gap : result.gaps) {
        SetGap(board, copper, gap, *out.add_gaps());
        likelyFastGaps += gap.likelyFast ? 1 : 0;
    }
    std::int32_t likelyFastChanges = 0;
    for (const analysis::LayerChange& change : result.layerChanges) {
        SetChange(board, copper, change, *out.add_layer_changes());
        likelyFastChanges += change.likelyFast ? 1 : 0;
    }
    // The likely fast are always listed, so counting the listed ones counts them all.
    out.set_gap_count(static_cast<std::int32_t>(in.gapsInScope));
    out.set_likely_fast_gaps(likelyFastGaps);
    out.set_gaps_with_far_plane(static_cast<std::int32_t>(in.gapsWithFarPlane));
    out.set_layer_change_count(static_cast<std::int32_t>(in.changesInScope));
    out.set_likely_fast_changes(likelyFastChanges);
    out.set_slow_gaps_not_listed(static_cast<std::int32_t>(in.slowGapsNotListed));
    out.set_slow_changes_not_listed(static_cast<std::int32_t>(in.slowChangesNotListed));
    out.set_slow_summary(SlowSummary(in));
    out.set_signal_pieces(static_cast<std::int32_t>(result.signalPieces));
    out.set_pieces_with_no_plane(static_cast<std::int32_t>(result.piecesWithNoPlane));
    out.set_signal_vias_changing(static_cast<std::int32_t>(result.signalViasChanging));
    out.set_vias_with_no_plane_near(static_cast<std::int32_t>(result.viasWithNoPlaneNear));
    for (const std::string& net : result.unknownNets) {
        out.add_unknown_nets(net);
    }
    out.set_has_tracks(result.hasTracks);
    out.set_plane_zones_unfilled(static_cast<std::int32_t>(result.planeZonesUnfilled));
    return out;
}

pb::TooThinReport ToProto(const analysis::ScopedTooThin& in,
                          const std::span<const analysis::NetCurrent> currents, const model::Board& board,
                          const model::Copper& copper)
{
    const analysis::TooThinResult& result = in.result;
    pb::TooThinReport out;
    for (const analysis::LayerWidthCheck& check : result.checks) {
        // A check is made only for a given current, so its index is the request's (a bug if not).
        PB_ASSERT_ALWAYS(check.given < currents.size(),
                         "a too-thin check's current is not among those given");
        SetCheck(board, copper, currents[check.given], check, *out.add_checks());
    }
    out.set_too_thin_count(static_cast<std::int32_t>(result.tooThinCount));
    out.set_covered_count(static_cast<std::int32_t>(result.coveredCount));
    out.set_wide_enough_count(static_cast<std::int32_t>(result.wideEnoughCount));
    out.set_not_checked_count(static_cast<std::int32_t>(result.notCheckedCount));
    for (const model::NetIndex net : result.netsWithNoCurrent) {
        out.add_nets_with_no_current(NetName(board, net));
    }
    for (const std::string& name : result.givenNotOnBoard) {
        out.add_given_not_on_board(name);
    }
    for (const model::NetIndex net : result.givenWithNoTracks) {
        out.add_given_with_no_tracks(NetName(board, net));
    }
    for (const std::string& name : result.givenTwice) {
        out.add_given_twice(name);
    }
    out.set_tracks_with_no_net(static_cast<std::int32_t>(result.tracksWithNoNet));
    out.set_fills_used_for_cover(result.areFillsUsedForCover);
    out.set_pads_used_for_cover(result.arePadsUsedForCover);
    for (const calc::Source& source : result.methodSources) {
        SetSource(source, *out.add_method_sources());
    }
    for (const std::string& warning : result.warnings) {
        out.add_method_warnings(warning);
    }
    for (const analysis::SwitchNodeTracks& node : in.switchNodes) {
        SetSwitchNode(board, copper, node, *out.add_switch_nodes());
    }
    return out;
}

} // namespace perfboard::api
