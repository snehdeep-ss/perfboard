// License: GPL-3.0-or-later (links KiCad).

#include "Hello.hpp"

#include "HelloReturnPath.hpp"
#include "HelloTooThin.hpp"
#include "perfboard/analysis/Decoupling.hpp"
#include "perfboard/analysis/EstimateWords.hpp"
#include "perfboard/analysis/NetRoles.hpp"
#include "perfboard/analysis/PowerLoops.hpp"
#include "perfboard/analysis/TooThin.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/CopperChecks.hpp"
#include "perfboard/kicad/CopperReader.hpp"
#include "perfboard/kicad/ModelBuilder.hpp"
#include "perfboard/kicad/RoutingReader.hpp"
#include "perfboard/model/Digest.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::engine_app {

namespace {

// The board model (M4): its size, build time, digest, and its checks against KiCad (pad positions, courtyard
// boxes, pad nets; smoke fails unless all are 0). Estimated courtyards also by where they come from (D1-T5).
nlohmann::json ModelJson(const perfboard::kicad::ModelBuildResult& built)
{
    const perfboard::model::Board& model = built.model;
    std::int64_t estimated = 0;
    std::int64_t fromFab = 0;
    std::int64_t offGrid = 0;
    const std::vector<std::uint8_t>& netHasZone = model.GetDesignConst().netHasZone;
    const auto netsWithZones = static_cast<std::int64_t>(std::ranges::count(netHasZone, std::uint8_t{1}));
    for (std::uint32_t p = 0; p < model.PartCount(); ++p) {
        estimated += model.IsCourtyardEstimated({p}) ? 1 : 0;
        fromFab += model.GetCourtyardSource({p}) == perfboard::model::CourtyardSource::k_FabLines ? 1 : 0;
        offGrid += model.IsAngleOffGrid({p}) ? 1 : 0;
    }
    return {{"parts", model.PartCount()},
            {"pads", model.PadCount()},
            {"nets", model.NetCount()},
            {"estimated_courtyards", estimated},
            {"estimated_from_fab_lines", fromFab},
            {"estimated_from_pads", estimated - fromFab},
            {"nets_with_zones", netsWithZones},
            {"has_outline", model.GetOutlineBox().has_value()},
            {"angles_off_grid", offGrid},
            {"pad_mismatches", built.padMismatches},
            {"courtyard_mismatches", built.courtyardMismatches},
            {"net_mismatches", built.netMismatches},
            {"digest", std::format("{:016x}", perfboard::model::Digest(model))},
            {"build_ms", built.buildMs}};
}

// Lengths in mm from whole nanometres (exact to the nm).
double ToMm(const perfboard::core::Nm length)
{
    return static_cast<double>(length.GetValue()) / 1e6;
}

nlohmann::json LoopJson(const perfboard::model::Board& board, const perfboard::analysis::MeasuredLoop& loop)
{
    const perfboard::model::Design& design = board.GetDesignConst();
    const std::uint32_t cap = loop.capacitor.cap.value;
    return {{"capacitor", design.partNames[cap]},
            {"capacitor_value", design.partValues[cap]},
            {"ic_pin", perfboard::analysis::PadText(board, loop.icPin)},
            {"ic_ground", perfboard::analysis::PadText(board, loop.icGround)},
            {"length_mm", ToMm(loop.length.totalNm)},
            {"to_pin_mm", ToMm(loop.length.toPinNm)},
            {"from_ground_mm", ToMm(loop.length.fromGroundNm)},
            {"pad_gap_mm", ToMm(loop.padGapNm)},
            {"area_no_plane_mm2", loop.areaNoPlaneMm2}};
}

// M5-T14: each switching regulator's hot loops, its switch nodes and the decoupling loops, measured from pad
// centres where the parts stand (analysis::PowerLoops), and the property test on this board (each capacitor
// moved 5 mm straight away from its pins: no loop may get shorter). For scripts/power-loops.sh.
nlohmann::json PowerLoopsJson(const perfboard::model::Board& board)
{
    namespace analysis = perfboard::analysis;
    const perfboard::model::Design& design = board.GetDesignConst();
    const std::vector<analysis::NetRoleInfo> roles = analysis::FindNetRoles(board);
    const analysis::DecouplingResult pairs = analysis::FindDecoupling(board, roles, &board);
    const analysis::PowerLoopsResult loops =
        analysis::MeasurePowerLoops(board, analysis::FindHotLoops(board), pairs.pairs);
    nlohmann::json hot = nlohmann::json::array();
    for (std::size_t k = 0; k < loops.hotSpecs.size(); ++k) {
        const analysis::HotLoopSpec& spec = loops.hotSpecs[k];
        nlohmann::json item = {{"ic", design.partNames[spec.ic.value]},
                               {"ic_value", design.partValues[spec.ic.value]},
                               {"switch_net", design.netNames[spec.switchNet.value]},
                               {"kind", std::string(analysis::SwitchKindName(spec.kind))},
                               {"switch_node_mm", ToMm(loops.switchNodeNm[k])},
                               {"candidates", spec.capacitors.size()},
                               {"why", spec.reason}};
        if (const std::optional<analysis::MeasuredLoop>& loop = loops.hot[k]) {
            item["loop"] = LoopJson(board, *loop);
        }
        hot.push_back(std::move(item));
    }
    nlohmann::json decoupling = nlohmann::json::array();
    for (const analysis::MeasuredLoop& loop : loops.decoupling) {
        decoupling.push_back(LoopJson(board, loop));
    }
    const analysis::MoveAwayCheck check = analysis::CheckMoveAway(board, loops);
    return {
        {"limits_brief", std::string(analysis::PowerLoopsWords().limitsBrief)},
        {"estimate",
         "from pad centres and straight lines where the parts stand, not a field solver: no tracks, vias, "
         "planes or stackup; area = half the length x the capacitor's pad gap, as if no plane were under "
         "the loop (docs/design/physics-estimates.md)"},
        {"found_by",
         "heuristic: pin names (SW, LX, PH; PVIN, PVDD, PMID, SYS, else VIN; PGND, PVSS, else GND, VSS; "
         "gate-drive pins mark a controller) and refdes letters (L, C); only a buck's and a buck-boost's "
         "hot loops are measured, a boost's, an inverting converter's and a controller's are named, not "
         "measured"},
        {"hot_loops", std::move(hot)},
        {"hot_loop_total_mm", ToMm(loops.hotTotalNm)},
        {"switch_node_total_mm", ToMm(loops.switchTotalNm)},
        {"decoupling_loops", std::move(decoupling)},
        {"decoupling_total_mm", ToMm(loops.decouplingTotalNm)},
        {"move_away_check",
         {{"distance_mm", ToMm(analysis::k_moveAwayNm)},
          {"moves", check.moves},
          {"exceptions", check.exceptions}}}};
}

nlohmann::json CountsJson(const perfboard::kicad::BoardInspector::ItemCounts& counts)
{
    return {
        {"footprints", counts.footprints},
        {"tracks", counts.tracks},
        {"vias", counts.vias},
        {"routed_length_nm", counts.routedLengthNm},
        {"zones", counts.zones},
        {"nets", counts.nets},
        {"copper_layers", counts.copperLayers},
        {"pours", counts.pours}, // M5-T15 (B254): what GetMetrics gives the harness
        {"filled_pours", counts.filledPours},
        {"parts_with_copper", counts.partsWithCopper},
    };
}

double MsSince(const std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

// M5-T15: the copper (model::Copper): what was read, its size, read time and digest, and its check against
// KiCad (smoke fails unless copper_mismatches is 0, M5 exit check 21), with the nets' spanning trees over
// KiCad's copper islands against KiCad's ratsnest (B56).
nlohmann::json CopperJson(BOARD& board, const perfboard::model::Board& model,
                          const perfboard::model::Copper& copper, const double readMs)
{
    namespace kicad = perfboard::kicad;
    const auto checkStart = std::chrono::steady_clock::now();
    const kicad::CopperCheck check = kicad::CheckCopper(board, model, copper);
    const double checkMs = MsSince(checkStart);
    std::size_t polygons = 0;
    for (const perfboard::model::CopperFill& fill : copper.GetFills()) {
        polygons += fill.polygonCount;
    }
    nlohmann::json layers = nlohmann::json::array();
    for (const perfboard::model::StackLayer& layer : copper.GetStackupConst().layers) {
        layers.push_back(
            {{"name", layer.name},
             {"copper_um", static_cast<double>(layer.copperThickness.GetValue()) / 1e3},
             {"dielectric_below_um", static_cast<double>(layer.dielectricBelow.GetValue()) / 1e3}});
    }
    return {{"segments", copper.GetSegments().size()},
            {"arcs", copper.GetArcs().size()},
            {"vias", copper.GetVias().size()},
            {"zones", copper.GetZones().size()},
            {"fills", copper.GetFills().size()},
            {"fill_polygons", polygons},
            {"fill_points", copper.FillPointCount()},
            {"stackup", layers},
            {"stackup_assumed", copper.GetStackupConst().isAssumed},
            {"stackup_why_assumed", copper.GetStackupConst().whyAssumed},
            {"bytes", copper.GetBytes()},
            {"read_ms", readMs},
            {"check_ms", checkMs},
            {"digest", std::format("{:016x}", perfboard::model::CopperDigest(copper))},
            {"copper_mismatches", check.Mismatches()},
            {"mismatches",
             {{"items", check.itemMismatches},
              {"lengths", check.lengthMismatches},
              {"sums", check.sumMismatches},
              {"arcs", check.arcMismatches},
              {"via_layers", check.viaLayerMismatches},
              {"fills", check.fillMismatches},
              {"stackup", check.stackupMismatches},
              {"nets", check.netMismatches}}},
            {"layer_pairs_checked", check.layerPairs},
            {"nets_checked", check.netsChecked},
            {"nets_with_islands", check.netsWithIslands},
            {"rings_beyond_first", check.ringsBeyondFirst},
            {"largest_arc_off_nm", check.largestArcOffNm},
            {"zones_renamed", check.zonesRenamed},
            {"routed_nets", check.routedNets},
            {"routed_nets_equal", check.routedNetsEqual},
            {"zone_nets", check.zoneNets},
            {"zone_nets_equal", check.zoneNetsEqual},
            {"zone_nets_shorter_in_kicad", check.zoneNetsShorterInKicad},
            {"nets_with_copper_not_held", check.netsWithOtherCopper},
            {"problems", check.problems}};
}

// The board model's block, (M5-T14) the power loops measured on it, (M5-T15) the copper, (M5-T16) the return
// paths over it and (M5-T17) the tracks too thin for the given currents.
void AddModelJson(nlohmann::json& out, BOARD& board, const perfboard::kicad::ModelBuildResult& built,
                  const std::vector<perfboard::analysis::NetCurrent>& currents,
                  const std::string& currentsFile)
{
    out["model"] = ModelJson(built);
    out["power_loops"] = PowerLoopsJson(built.model);
    const auto readStart = std::chrono::steady_clock::now();
    const perfboard::model::Copper copper = perfboard::kicad::ReadCopper(board, built.model);
    const double readMs = MsSince(readStart);
    out["copper"] = CopperJson(board, built.model, copper, readMs);
    out["return_path"] = ReturnPathJson(built.model, copper);
    // M5-T17: the pads' copper for the too-thin check's own-copper test, read only when currents are given
    // (kicad::ReadRouting asks the rules for every net: 58 ms on cm5, 2.3 s on Jetson).
    std::optional<perfboard::model::RoutingFacts> pads;
    if (!currents.empty()) {
        pads = perfboard::kicad::ReadRouting(board, built.model);
    }
    out["too_thin"] = TooThinJson(built.model, copper, currents, currentsFile, pads ? &*pads : nullptr);
}

// Every DRC finding with all its items (M5-T5), for scripts/drc-crosscheck.sh --items, in the one order of
// findings (kicad::IsDrcOrderBefore), so two runs print the same. Excluded ones too, marked, and (M5-T6) the
// parts not checked, with their library in "unchecked_library", as KiCad reports them.
// M5-T11: each item also with its place and description as kicad-cli's report gives them
// (BoardInspector::LookAtItem), so the cross-check can pair findings that name items KiCad makes at each
// load.
nlohmann::json DrcItemsJson(const perfboard::kicad::BoardInspector::DrcResult& drc,
                            const perfboard::kicad::BoardInspector& inspector)
{
    using Violation = perfboard::kicad::BoardInspector::DrcViolation;
    std::vector<const Violation*> sorted;
    sorted.reserve(drc.violations.size());
    for (const Violation& violation : drc.violations) {
        sorted.push_back(&violation);
    }
    std::ranges::sort(sorted, [](const Violation* a, const Violation* b) {
        return perfboard::kicad::IsDrcOrderBefore(*a, *b);
    });
    nlohmann::json list = nlohmann::json::array();
    for (const Violation* found : sorted) {
        const Violation& violation = *found;
        nlohmann::json items = nlohmann::json::array();
        for (const perfboard::kicad::BoardInspector::ViolationItem& item : violation.items) {
            nlohmann::json one = {{"id", item.id}, {"refdes", item.refdes}, {"net", item.net}};
            if (const auto look = inspector.LookAtItem(item.id)) {
                one["x_nm"] = look->xNm;
                one["y_nm"] = look->yNm;
                one["description"] = look->description;
            }
            items.push_back(std::move(one));
        }
        list.push_back({{"type", violation.type},
                        {"message", violation.message},
                        {"severity", violation.isError ? "error" : "warning"},
                        {"excluded", violation.isExcluded},
                        {"comment", violation.exclusionComment},
                        {"unchecked_library", violation.uncheckedLibrary},
                        {"x_nm", violation.xNm},
                        {"y_nm", violation.yNm},
                        {"layer", violation.layer},
                        {"items", std::move(items)}});
    }
    return list;
}

// M5-T6: parts the library checks couldn't compare (their library can't be used), by library: not findings,
// so not in errors, warnings or by_type either. (A function of its own since M5-T17, to keep RunHello short.)
nlohmann::json LibrariesNotCheckedJson(const perfboard::kicad::BoardInspector::DrcResult& drc)
{
    nlohmann::json notChecked = nlohmann::json::object();
    for (const perfboard::kicad::BoardInspector::LibraryNotChecked& library : drc.librariesNotChecked) {
        notChecked[library.library] = {{"parts", library.parts}, {"reason", library.reason}};
        if (!library.kicadMessage.empty()) { // for a person: it may name this machine's folders (B449)
            notChecked[library.library]["kicad_message"] = library.kicadMessage;
        }
    }
    return notChecked;
}

} // namespace

nlohmann::json RunHello(const std::string& boardPath, const HelloOptions& options)
{
    nlohmann::json out;
    out["board"] = boardPath;
    // Read first, so a wrong file stops the command before the board's load.
    const std::vector<perfboard::analysis::NetCurrent> currents =
        options.currentsFile.empty() ? std::vector<perfboard::analysis::NetCurrent>()
                                     : ReadCurrents(options.currentsFile);

    perfboard::kicad::BoardLoader loaded(boardPath);
    out["timing_ms"]["project_load"] = loaded.GetTimingsConst().projectLoadMs;
    out["timing_ms"]["board_load"] = loaded.GetTimingsConst().boardLoadMs;
    out["timing_ms"]["library_load"] = loaded.GetTimingsConst().libraryLoadMs; // M5-T6

    if (options.shouldRefill) { // M5-T10: in memory only; the file is never written
        perfboard::kicad::BoardEditor editor(loaded.GetBoard());
        const perfboard::kicad::RoutingResult refilled = editor.RefillAllZones();
        out["refill"] = {{"zones", refilled.zonesRefilled},
                         {"zone_layers", refilled.record.fillDigestsAfter.size()}};
        out["timing_ms"]["refill"] = refilled.durationMs;
    }

    perfboard::kicad::BoardInspector inspector(loaded.GetBoard());

    const auto countStart = std::chrono::steady_clock::now();
    const perfboard::kicad::BoardInspector::ItemCounts counts = inspector.CountItems();
    out["timing_ms"]["count_items"] = MsSince(countStart); // M5-T15: GetMetrics pays it at each ask
    out["counts"] = CountsJson(counts);

    const perfboard::kicad::BoardInspector::RatsnestResult ratsnest = inspector.ComputeRatsnest();
    out["unrouted_connections"] = ratsnest.unroutedConnections;
    out["timing_ms"]["ratsnest"] = ratsnest.durationMs;

    AddModelJson(out, loaded.GetBoard(), perfboard::kicad::BuildModel(loaded.GetBoard()), currents,
                 options.currentsFile);

    if (options.shouldRunDrc) {
        const perfboard::kicad::BoardInspector::DrcResult drc = inspector.RunFullDrc();
        out["timing_ms"]["drc_full"] = drc.durationMs;
        out["drc"]["errors"] = drc.errors;
        out["drc"]["warnings"] = drc.warnings;
        out["drc"]["by_type"] = drc.countByType;
        out["drc"]["excluded_by_type"] = drc.excludedByType; // M5-T5: not in errors, warnings or by_type
        out["drc"]["libraries_not_checked"] = LibrariesNotCheckedJson(drc);
        if (!drc.failure.empty()) {
            out["drc"]["exception"] = drc.failure;
        }
        if (options.shouldListDrcItems) {
            out["drc"]["violations"] = DrcItemsJson(drc, inspector);
            // M5-T13 (B630): every track's and via's copper island, so the cross-check can tell whether two
            // tracks named as the other end of one missing connection are joined copper.
            out["drc"]["copper_islands"] = inspector.CopperIslands();
        }
    }
    return out;
}

} // namespace perfboard::engine_app
