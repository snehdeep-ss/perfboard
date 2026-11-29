// License: GPL-3.0-or-later (links KiCad).

#include "BenchReports.hpp"

#include <cstdint>
#include <format>

namespace perfboard::bench {

namespace {

nlohmann::json ToJson(const SoakPart& part)
{
    nlohmann::json samples = nlohmann::json::array();
    std::int64_t fromBytes = 0;
    for (const HeapSample& sample : part.samples) {
        samples.push_back({{"pair", sample.pair}, {"heap_bytes", sample.heapBytes}});
        if (sample.pair == k_soakGrowthFromPair) {
            fromBytes = sample.heapBytes;
        }
    }
    const HeapSample& last = part.samples.back(); // RunSoak always takes the last one
    const std::int64_t growth = last.heapBytes - fromBytes;
    return {{"problems", part.problems},
            {"heap_growth_bytes", growth},
            {"heap_growth_bytes_per_pair",
             static_cast<double>(growth) / static_cast<double>(last.pair - k_soakGrowthFromPair)},
            {"samples", samples}};
}

nlohmann::json ToJson(const perfboard::model::ScoreTerms& terms)
{
    return {{"hpwl_mm", static_cast<double>(terms.hpwlNm) / 1e6},
            {"overlap_mm2", static_cast<double>(terms.overlapNm2) / 1e12},
            {"overlap_pairs", terms.overlapPairs},
            {"parts_outside", terms.partsOutside},
            {"area_violations", terms.areaViolations},
            {"keepout_violations", terms.keepoutViolations},
            {"edge_distance_mm", static_cast<double>(terms.edgeDistanceNm) / 1e6},
            {"edge_violations", terms.edgeViolations},
            {"pair_distance_mm", static_cast<double>(terms.pairDistanceNm) / 1e6},
            {"gap_pairs", terms.gapPairs}};
}

nlohmann::json ToJson(const SeedReport& seed)
{
    const perfboard::solvers::SeedOutcome& outcome = seed.outcome;
    const double perSecond = outcome.anneal.seconds > 0.0
                                 ? static_cast<double>(outcome.anneal.tries) / outcome.anneal.seconds
                                 : 0.0;
    return {{"seed", outcome.seed},
            {"tries", outcome.anneal.tries},
            {"accepted", outcome.anneal.accepted},
            {"tries_per_s", perSecond},
            {"anneal_s", outcome.anneal.seconds},
            {"legalise_s", outcome.legaliseSeconds},
            {"repeatable", outcome.anneal.isRepeatable},
            {"annealed", ToJson(outcome.annealed)},
            {"legalised", ToJson(outcome.terms)},
            {"cost", outcome.cost},
            {"legal", outcome.legal.isLegal},
            {"legalise_moves", outcome.legal.moves},
            {"legalise_passes", outcome.legal.passes},
            {"illegal_parts", seed.illegalParts},
            {"illegal_fixed_parts", seed.illegalFixedParts},
            {"placement_digest", std::format("{:016x}", seed.placementDigest)}};
}

} // namespace

nlohmann::json ToRenderReport(const BenchOptions& options, const RenderBenchResult& render)
{
    nlohmann::json images = nlohmann::json::array();
    for (const RenderBenchImage& image : render.images) {
        images.push_back({{"name", image.name},
                          {"width_px", image.widthPx},
                          {"height_px", image.heightPx},
                          {"dpi", image.dpi},
                          {"bytes", image.bytes},
                          {"bytes_digest", std::format("{:016x}", image.bytesDigest)},
                          {"repeatable", image.isRepeatable},
                          {"median_ms", image.medianMs},
                          {"findings_marked", image.findingsMarked},
                          {"decoupling_pairs", image.decouplingPairs},
                          {"fixed_parts", image.fixedParts}});
    }
    return {{"board", options.boardPath},
            {"build_type", PERFBOARD_BUILD_TYPE},
            {"repeats", k_renderRepeats},
            {"images", images},
            {"fingerprint_unchanged", render.isFingerprintUnchanged},
            {"board_folder_unchanged", render.isBoardFolderUnchanged},
            {"scratch_empty", render.isScratchEmpty}};
}

nlohmann::json ToGlobalRouteReport(const BenchOptions& options, const GlobalRouteBenchResult& route)
{
    return {{"board", options.boardPath},
            {"build_type", PERFBOARD_BUILD_TYPE},
            {"global_route",
             {{"connections", route.connections},
              {"grid",
               {{"columns", route.columns},
                {"rows", route.rows},
                {"layers", route.layers},
                {"cell_mm", route.cellMm}}},
              {"read_ms", route.readMs},
              {"run_ms", route.runMs},
              {"median_ms", route.medianMs},
              {"rounds", route.rounds},
              {"unrouted", route.unrouted},
              {"overflow", route.overflow},
              {"vias", route.vias},
              {"grown_paths", route.grownPaths},
              {"same_plan", route.isSamePlan}}}};
}

nlohmann::json ToModelReport(const BenchOptions& options, const ModelBenchResult& model)
{
    return {{"board", options.boardPath},
            {"build_type", PERFBOARD_BUILD_TYPE},
            {"model",
             {{"parts", model.parts},
              {"pads", model.pads},
              {"nets", model.nets},
              {"build_ms", model.buildMs},
              {"search_bytes", model.searchBytes},
              {"total_bytes", model.totalBytes},
              {"scorer_bytes", model.scorerBytes},
              {"outline_rings", model.outlineRings},
              {"outline_edges", model.outlineEdges},
              {"as_placed",
               {{"hpwl_nm", model.asPlaced.hpwlNm},
                {"overlap_nm2", model.asPlaced.overlapNm2},
                {"overlap_pairs", model.asPlaced.overlapPairs},
                {"parts_outside", model.asPlaced.partsOutside},
                {"area_violations", model.asPlaced.areaViolations},
                {"keepout_violations", model.asPlaced.keepoutViolations}}},
              {"one_part_scores_per_s", model.onePartScoresPerSecond},
              {"accepted_moves_per_s", model.acceptedMovesPerSecond},
              {"whole_candidates_per_s", model.wholeCandidatesPerSecond},
              {"scores_digest", std::format("{:016x}", model.scoresDigest)}}}};
}

nlohmann::json ToSearchReport(const BenchOptions& options, const SearchBenchResult& search)
{
    nlohmann::json fixed = nlohmann::json::array();
    for (const FixedPartReport& part : search.fixed) {
        fixed.push_back({{"name", part.name}, {"lib_id", part.libId}, {"reason", part.reason}});
    }
    nlohmann::json seeds = nlohmann::json::array();
    std::int64_t tries = 0;
    for (const SeedReport& seed : search.seeds) {
        seeds.push_back(ToJson(seed));
        tries += seed.outcome.anneal.tries;
    }
    return {{"board", options.boardPath},
            {"build_type", PERFBOARD_BUILD_TYPE},
            {"search",
             {{"parts", search.parts},
              {"movable", search.movable},
              {"threads", search.threads},
              {"scrambled", options.search.isScrambled},
              {"gap_um", options.search.gapUm},
              {"decoupling_pairs", search.decouplingPairs},
              {"start", ToJson(search.start)},
              {"winner", search.winner},
              {"winner_digest", std::format("{:016x}", search.seeds.at(search.winner).placementDigest)},
              {"legal", search.isLegal},
              {"wall_s", search.wallSeconds},
              {"tries_per_s_all_threads",
               search.wallSeconds > 0.0 ? static_cast<double>(tries) / search.wallSeconds : 0.0},
              {"fixed", fixed},
              {"seeds", seeds}}}};
}

nlohmann::json ToSoakReport(const BenchOptions& options, const SoakResult& soak)
{
    nlohmann::json out;
    out["board"] = options.boardPath;
    out["build_type"] = PERFBOARD_BUILD_TYPE;
    out["soak_pairs"] = soak.pairs;
    out["growth_measured_from_pair"] = k_soakGrowthFromPair;
    out["editor"] = ToJson(soak.editor);
    out["session"] = ToJson(soak.session);
    return out;
}

} // namespace perfboard::bench
