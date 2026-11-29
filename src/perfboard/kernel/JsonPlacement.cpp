#include "perfboard/kernel/JsonPlacement.hpp"

#include "perfboard/kernel/JsonChecks.hpp"
#include "perfboard/kernel/JsonCodec.hpp"
#include "perfboard/kernel/JsonOps.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"

#include <cstddef>
#include <map>
#include <optional>
#include <string>

namespace perfboard::kernel {

namespace {

// Lists and maps are read at any length, as the proto reads them: the kernel checks the real limits
// (ResolveJob), so both readers answer a huge job alike. A line can't hold more items than bytes.
constexpr std::size_t k_anyCount = k_maxLineBytes;

using Json = nlohmann::json;

// Nothing for a missing edge or EDGE_UNSPECIFIED (as the proto's default: ResolveJob refuses it).
std::optional<model::BoardEdge> ParseEdge(const JsonReader& reader)
{
    const std::string name = reader.String("edge", k_maxNameBytes, "EDGE_UNSPECIFIED");
    if (name == "EDGE_UNSPECIFIED") {
        return std::nullopt;
    }
    if (name == "EDGE_LEFT") {
        return model::BoardEdge::k_Left;
    }
    if (name == "EDGE_RIGHT") {
        return model::BoardEdge::k_Right;
    }
    if (name == "EDGE_TOP") {
        return model::BoardEdge::k_Top;
    }
    if (name == "EDGE_BOTTOM") {
        return model::BoardEdge::k_Bottom;
    }
    reader.Child("edge").Fail("expected EDGE_LEFT, EDGE_RIGHT, EDGE_TOP, EDGE_BOTTOM or EDGE_UNSPECIFIED");
}

// Fields the proto has for later (M6: branches): more than one candidate or any strategy label is refused,
// never ignored; respect_regions is read and not used (regions are always respected).
void CheckLaterFields(const JsonReader& reader)
{
    if (reader.Integer<std::int32_t>("candidates_to_return", 0) > 1) {
        reader.Child("candidates_to_return").Fail("more than one candidate comes with branches (M6)");
    }
    if (!reader.Array("strategy_labels", k_anyCount).empty()) {
        reader.Child("strategy_labels").Fail("strategy labels come with branches (M6)");
    }
    static_cast<void>(reader.Bool("respect_regions", false));
}

// The proto's ScoreSpec: {"weights": {"wirelength": 2, ...}, "include_breakdown": true} (the report always
// has the terms, so include_breakdown is read and not used).
std::map<std::string, double> ParseWeights(const JsonReader& reader)
{
    reader.ExpectObject({"weights", "include_breakdown"});
    static_cast<void>(reader.Bool("include_breakdown", false));
    std::map<std::string, double> weights;
    if (!reader.Has("weights")) {
        return weights;
    }
    const JsonReader map = reader.Child("weights");
    for (const std::string& term : map.Keys(k_anyCount)) {
        weights[term] = map.Double(term);
    }
    return weights;
}

EdgeRuleRequest ParseEdgeRule(const JsonReader& reader)
{
    reader.ExpectObject({"item", "edge", "overhang_nm", "position_along", "rotation_ddeg"});
    EdgeRuleRequest rule;
    rule.item = ParseItemRef(reader.Child("item"));
    rule.edge = ParseEdge(reader);
    rule.overhangNm = core::Nm(reader.Integer<std::int64_t>("overhang_nm", 0));
    if (reader.Has("position_along")) {
        rule.along = reader.Double("position_along");
    }
    if (reader.Has("rotation_ddeg")) {
        rule.angle = core::Ddeg(reader.Integer<std::int32_t>("rotation_ddeg"));
    }
    return rule;
}

PartGapRequest ParsePartGap(const JsonReader& reader)
{
    reader.ExpectObject({"item", "gap_nm"});
    return {ParseItemRef(reader.Child("item")), core::Nm(reader.Integer<std::int64_t>("gap_nm", 0))};
}

std::vector<ItemRef> ParseRefs(const JsonReader& reader, const std::string_view key)
{
    std::vector<ItemRef> refs;
    for (const JsonReader& ref : reader.Array(key, k_anyCount)) {
        refs.push_back(ParseItemRef(ref));
    }
    return refs;
}

// gap_pairs only when not 0 (D1c-T5), so lines from jobs without gaps stay as before.
Json TermsToJson(const model::ScoreTerms& terms)
{
    Json out{{"hpwl_nm", terms.hpwlNm},
             {"overlap_nm2", terms.overlapNm2},
             {"overlap_pairs", terms.overlapPairs},
             {"parts_outside", terms.partsOutside},
             {"area_violations", terms.areaViolations},
             {"keepout_violations", terms.keepoutViolations},
             {"edge_distance_nm", terms.edgeDistanceNm},
             {"edge_violations", terms.edgeViolations},
             {"pair_distance_nm", terms.pairDistanceNm}};
    if (terms.gapPairs != 0) {
        out["gap_pairs"] = terms.gapPairs;
    }
    return out;
}

} // namespace

nlohmann::json PlacementScoreToJson(const PlacementScore& score)
{
    Json fixed = Json::array();
    for (const FixedPartCheck& part : score.fixed) {
        fixed.push_back({{"part", part.part}, {"reason", part.reason}, {"moved", part.isMoved}});
    }
    Json out = TermsToJson(score.terms);
    out["decoupling_pairs"] = score.decouplingPairs;
    out["fixed_moved"] = score.fixedMoved;
    out["fixed"] = std::move(fixed);
    return out;
}

namespace {

// The fields a placement job shares with a transaction: branch, expect_revision, dry_run, intent and (M5-T9)
// checks.
void ReadEditFields(const JsonReader& reader, PlacementRequest& request)
{
    request.branchId = ParseBranchId(reader);
    if (reader.Has("expect_revision")) {
        request.expectRevision = reader.Integer<std::uint64_t>("expect_revision");
    }
    request.isDryRun = reader.Bool("dry_run", false);
    request.intent = reader.String("intent", k_maxLineBytes);
    request.checks = ParseChecks(reader);
}

// L1-P1: the copper check in the proto's names (CopperCheck), without its time.
Json CopperCheckToJson(const CopperCheckReport& copper)
{
    return {{"outcome", CopperOutcomeName(copper.outcome)},
            {"legal_seeds", copper.legalSeeds},
            {"seeds_checked", copper.seedsChecked},
            {"capped", copper.isCapped},
            {"committed", copper.committed},
            {"findings", FindingsToJson(copper.findings)},
            {"findings_total", copper.findingsTotal},
            {"old_track_findings", FindingsToJson(copper.oldTrackFindings)},
            {"old_track_total", copper.oldTrackTotal},
            {"has_pours", copper.hasPours}};
}

// L1-P2: the rules each part breaks, in the proto's names (PartRuleBreak).
Json RuleBreaksToJson(const std::vector<PartRuleBreak>& breaks)
{
    Json out = Json::array();
    for (const PartRuleBreak& entry : breaks) {
        out.push_back({{"part", entry.part},
                       {"rule", PlacementRuleName(entry.rule)},
                       {"others", entry.others},
                       {"others_total", entry.othersTotal},
                       {"as_given", entry.isAsGiven},
                       {"fixed", entry.isFixed}});
    }
    return out;
}

// L1-P2: the board as given, in the proto's names (PlacementAsGiven).
Json AsGivenToJson(const solvers::AsGivenCounts& asGiven)
{
    const auto count = [&asGiven](const solvers::PlacementRule rule) {
        return asGiven.byRule.at(static_cast<std::size_t>(rule));
    };
    return {{"movable_breaking", asGiven.movableBreaking},
            {"too_close", asGiven.tooClose},
            {"overlap", count(solvers::PlacementRule::k_Overlap)},
            {"gap", count(solvers::PlacementRule::k_Gap)},
            {"off_board", count(solvers::PlacementRule::k_OffBoard)},
            {"area", count(solvers::PlacementRule::k_Area)},
            {"keepout", count(solvers::PlacementRule::k_Keepout)},
            {"edge", count(solvers::PlacementRule::k_Edge)}};
}

} // namespace

std::string_view PlacementRuleName(const solvers::PlacementRule rule) noexcept
{
    switch (rule) {
    case solvers::PlacementRule::k_Overlap:
        return "RULE_OVERLAP";
    case solvers::PlacementRule::k_Gap:
        return "RULE_GAP";
    case solvers::PlacementRule::k_OffBoard:
        return "RULE_OFF_BOARD";
    case solvers::PlacementRule::k_Area:
        return "RULE_AREA";
    case solvers::PlacementRule::k_Keepout:
        return "RULE_KEEPOUT";
    case solvers::PlacementRule::k_Edge:
        return "RULE_EDGE";
    }
    return "RULE_UNSPECIFIED";
}

std::string_view CopperOutcomeName(const CopperCheckReport::Outcome outcome) noexcept
{
    switch (outcome) {
    case CopperCheckReport::Outcome::k_NotRun:
        return "OUTCOME_NOT_RUN";
    case CopperCheckReport::Outcome::k_CleanFirst:
        return "OUTCOME_CLEAN_FIRST";
    case CopperCheckReport::Outcome::k_CleanLater:
        return "OUTCOME_CLEAN_LATER";
    case CopperCheckReport::Outcome::k_NoneClean:
        return "OUTCOME_NONE_CLEAN";
    }
    return "OUTCOME_UNSPECIFIED";
}

std::string_view NotLegalReasonName(const NotLegalReason reason) noexcept
{
    switch (reason) {
    case NotLegalReason::k_None:
        return "NOT_LEGAL_REASON_UNSPECIFIED";
    case NotLegalReason::k_Rules:
        return "NOT_LEGAL_REASON_RULES";
    case NotLegalReason::k_Copper:
        return "NOT_LEGAL_REASON_COPPER";
    }
    return "NOT_LEGAL_REASON_UNSPECIFIED";
}

PlacementRequest ParsePlacementRequest(const JsonReader& reader)
{
    reader.ExpectObject({"branch",
                         "expect_revision",
                         "dry_run",
                         "intent",
                         "checks",
                         "seed",
                         "seeds",
                         "threads",
                         "moves_per_seed",
                         "time_budget_ms",
                         "allow_flip",
                         "move_connectors",
                         "move_mounting_holes",
                         "move_test_points",
                         "movable",
                         "fixed",
                         "edge_rules",
                         "decoupling_pairs",
                         "gap_nm",
                         "part_gaps",
                         "score",
                         "candidates_to_return",
                         "strategy_labels",
                         "respect_regions",
                         "copper_check"});
    PlacementRequest request;
    ReadEditFields(reader, request);
    request.seed = reader.Integer<std::uint64_t>("seed", 1);
    request.seeds = reader.Integer<std::int32_t>("seeds", 0);
    request.threads = reader.Integer<std::int32_t>("threads", 0);
    request.movesPerSeed = reader.Integer<std::int64_t>("moves_per_seed", 0);
    request.timeBudgetMs = reader.Integer<std::int32_t>("time_budget_ms", 0);
    request.canFlip = reader.Bool("allow_flip", false);
    request.shouldMoveConnectors = reader.Bool("move_connectors", false);
    request.shouldMoveMountingHoles = reader.Bool("move_mounting_holes", false);
    request.shouldMoveTestPoints = reader.Bool("move_test_points", false);
    request.movable = ParseRefs(reader, "movable");
    request.fixed = ParseRefs(reader, "fixed");
    for (const JsonReader& pair : reader.Array("decoupling_pairs", k_anyCount)) {
        pair.ExpectObject({"cap_power", "ic_power", "cap_ground", "ic_ground"});
        request.decouplingPairs.push_back(
            {pair.String("cap_power", k_maxLineBytes), pair.String("ic_power", k_maxLineBytes),
             pair.String("cap_ground", k_maxLineBytes), pair.String("ic_ground", k_maxLineBytes)});
    }
    for (const JsonReader& rule : reader.Array("edge_rules", k_anyCount)) {
        request.edgeRules.push_back(ParseEdgeRule(rule));
    }
    request.gapNm = core::Nm(reader.Integer<std::int64_t>("gap_nm", 0));
    for (const JsonReader& own : reader.Array("part_gaps", k_anyCount)) {
        request.partGaps.push_back(ParsePartGap(own));
    }
    if (reader.Has("score")) {
        request.weights = ParseWeights(reader.Child("score"));
    }
    request.isCopperChecked = reader.Bool("copper_check", true);
    CheckLaterFields(reader);
    return request;
}

Json PlacementReportToJson(const PlacementReport& report)
{
    Json fixed = Json::array();
    for (const FixedPartInfo& part : report.fixed) {
        fixed.push_back({{"part", part.part}, {"reason", part.reason}});
    }
    Json seeds = Json::array();
    for (const SeedSummary& seed : report.seeds) {
        seeds.push_back({{"seed", seed.seed},
                         {"cost", seed.cost},
                         {"legal", seed.isLegal},
                         {"hpwl_nm", seed.terms.hpwlNm},
                         {"accepted", seed.accepted},
                         {"skipped", seed.isSkipped}});
        if (seed.isCopperChecked) { // L1-P1
            seeds.back()["copper_checked"] = true;
            seeds.back()["copper_findings"] = seed.copperFindings;
        }
    }
    Json out{{"legal", report.isLegal},
             {"repeatable", report.isRepeatable},
             {"parts", report.parts},
             {"movable", report.movable},
             {"moves_per_seed", report.movesPerSeed},
             {"winner", report.winner},
             {"before", TermsToJson(report.before)},
             {"after", TermsToJson(report.after)},
             {"cost_before", report.costBefore},
             {"cost_after", report.costAfter},
             {"illegal_parts", report.illegalParts},
             {"illegal_fixed_parts", report.illegalFixedParts},
             {"fixed", fixed},
             {"seeds", seeds},
             {"decoupling_pair_count", report.decouplingPairCount},
             {"decoupling_pairs_given", report.areDecouplingPairsGiven}};
    if (!report.gapOnlyParts.empty()) { // D1c-T5: only with a gap, so lines from jobs without stay as before
        out["gap_only_parts"] = report.gapOnlyParts;
    }
    if (report.copper.outcome != CopperCheckReport::Outcome::k_NotRun) { // L1-P1
        out["copper_check"] = CopperCheckToJson(report.copper);
    }
    if (report.notLegalReason != NotLegalReason::k_None) {
        out["not_legal_reason"] = NotLegalReasonName(report.notLegalReason);
    }
    if (!report.ruleBreaks.empty()) { // L1-P2
        out["rule_breaks"] = RuleBreaksToJson(report.ruleBreaks);
    }
    if (report.asGiven.movableBreaking != 0) {
        out["as_given"] = AsGivenToJson(report.asGiven);
    }
    return out;
}

Json PlacementTimingToJson(const PlacementReport& report)
{
    Json seeds = Json::array();
    for (const SeedSummary& seed : report.seeds) {
        seeds.push_back({{"ms", seed.seconds * 1000.0}, {"tries_per_s", seed.triesPerSecond}});
    }
    Json out{{"search_ms", report.searchSeconds * 1000.0}, {"threads", report.threads}, {"seeds", seeds}};
    if (report.copper.outcome != CopperCheckReport::Outcome::k_NotRun) { // L1-P1
        out["copper_check_ms"] = report.copper.checkMs;
    }
    return out;
}

} // namespace perfboard::kernel
