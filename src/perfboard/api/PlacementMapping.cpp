#include "perfboard/api/PlacementMapping.hpp"

#include "perfboard/api/ProtoMapping.hpp"

#include <cstddef>
#include <cstdint>
#include <format>
#include <optional>
#include <string>
#include <utility>

namespace perfboard::api {

namespace {

namespace pb = engine::v2;

kernel::ErrorInfo EmptyRef(const std::string& where)
{
    return MakeErrorInfo(error_code::k_emptyRef, where + ": no reference set",
                         "set one of uuid, refdes, net, group or region");
}

// Each of `refs` into `out`; the first empty one is an error. `where` names the field ("fixed").
std::optional<kernel::ErrorInfo> RefsToKernel(const google::protobuf::RepeatedPtrField<pb::ItemRef>& refs,
                                              const std::string& where, std::vector<kernel::ItemRef>& out)
{
    for (int i = 0; i < refs.size(); ++i) {
        std::optional<kernel::ItemRef> ref = ToKernel(refs.Get(i));
        if (!ref) {
            return EmptyRef(std::format("{}[{}]", where, i));
        }
        out.push_back(*std::move(ref));
    }
    return std::nullopt;
}

// The rule's side: nothing for EDGE_UNSPECIFIED (ResolveJob refuses it), an error for an undefined number.
std::variant<std::optional<model::BoardEdge>, kernel::ErrorInfo> EdgeToKernel(const pb::Edge edge,
                                                                              const std::string& where)
{
    switch (edge) {
    case pb::EDGE_UNSPECIFIED:
        return std::optional<model::BoardEdge>{};
    case pb::EDGE_LEFT:
        return std::optional(model::BoardEdge::k_Left);
    case pb::EDGE_RIGHT:
        return std::optional(model::BoardEdge::k_Right);
    case pb::EDGE_TOP:
        return std::optional(model::BoardEdge::k_Top);
    case pb::EDGE_BOTTOM:
        return std::optional(model::BoardEdge::k_Bottom);
    default: // proto3 keeps numbers the enum doesn't define
        return MakeErrorInfo(error_code::k_badEnum,
                             std::format("{}.edge: {} is not an Edge value", where, static_cast<int>(edge)),
                             "use EDGE_LEFT, EDGE_RIGHT, EDGE_TOP or EDGE_BOTTOM");
    }
}

std::optional<kernel::ErrorInfo> EdgeRulesToKernel(const pb::PlacementJob& in,
                                                   std::vector<kernel::EdgeRuleRequest>& out)
{
    for (int i = 0; i < in.edge_rules_size(); ++i) {
        const pb::PlaceOnEdge& rule = in.edge_rules(i);
        const std::string where = std::format("edge_rules[{}]", i);
        std::optional<kernel::ItemRef> item = ToKernel(rule.item());
        if (!item) {
            return EmptyRef(where + ".item");
        }
        auto edge = EdgeToKernel(rule.edge(), where);
        if (auto* error = std::get_if<kernel::ErrorInfo>(&edge)) {
            return std::move(*error);
        }
        kernel::EdgeRuleRequest converted{*std::move(item), std::get<std::optional<model::BoardEdge>>(edge),
                                          std::nullopt, core::Nm(rule.overhang_nm()), std::nullopt};
        if (rule.has_position_along()) {
            converted.along = rule.position_along();
        }
        if (rule.has_rotation_ddeg()) {
            converted.angle = core::Ddeg(rule.rotation_ddeg());
        }
        out.push_back(std::move(converted));
    }
    return std::nullopt;
}

// The parts' own gaps (D1c-T5) into `out`; the first empty reference is an error.
std::optional<kernel::ErrorInfo> PartGapsToKernel(const pb::PlacementJob& in,
                                                  std::vector<kernel::PartGapRequest>& out)
{
    for (int i = 0; i < in.part_gaps_size(); ++i) {
        const pb::PartGap& own = in.part_gaps(i);
        std::optional<kernel::ItemRef> item = ToKernel(own.item());
        if (!item) {
            return EmptyRef(std::format("part_gaps[{}].item", i));
        }
        out.push_back({*std::move(item), core::Nm(own.gap_nm())});
    }
    return std::nullopt;
}

pb::ScoreTerms TermsToProto(const model::ScoreTerms& in)
{
    pb::ScoreTerms out;
    out.set_hpwl_nm(in.hpwlNm);
    out.set_overlap_nm2(in.overlapNm2);
    out.set_overlap_pairs(in.overlapPairs);
    out.set_parts_outside(in.partsOutside);
    out.set_area_violations(in.areaViolations);
    out.set_keepout_violations(in.keepoutViolations);
    out.set_edge_distance_nm(in.edgeDistanceNm);
    out.set_edge_violations(in.edgeViolations);
    out.set_pair_distance_nm(in.pairDistanceNm);
    out.set_gap_pairs(in.gapPairs);
    return out;
}

// The job's words for the AI, e.g. "placed 191 parts: wire 10556.8 -> 2130.9 mm, 7 of 8 seeds legal".
std::string Summary(const kernel::OptimizeResult& in)
{
    if (!in.report) {
        return "refused: " + in.apply.transactionError.value_or(kernel::ErrorInfo{}).code;
    }
    const kernel::PlacementReport& report = *in.report;
    std::int32_t legal = 0;
    for (const kernel::SeedSummary& seed : report.seeds) {
        legal += seed.isLegal ? 1 : 0;
    }
    std::string what = "nothing committed";
    if (in.apply.isCommitted) {
        what = std::format("placed {} parts", report.movable);
    } else if (in.apply.transactionError) {
        what = "not placed (" + in.apply.transactionError->code + ")";
    }
    return std::format("{}: wire {:.1f} -> {:.1f} mm, {} of {} seeds legal", what,
                       static_cast<double>(report.before.hpwlNm) / 1e6,
                       static_cast<double>(report.after.hpwlNm) / 1e6, legal, report.seeds.size());
}

} // namespace

std::variant<kernel::PlacementRequest, kernel::ErrorInfo> ToKernel(const engine::v2::PlacementJob& in)
{
    kernel::PlacementRequest out;
    out.branchId = in.branch().branch_id(); // session_id is checked by the service
    if (in.has_expect_revision()) {
        out.expectRevision = in.expect_revision();
    }
    out.isDryRun = in.dry_run();
    out.intent = in.intent();
    out.checks = {true, in.checks().scoped_drc(), in.checks().refill_zones(), in.checks().render_thumbnail()};
    out.seed = in.has_seed() ? in.seed() : 1;
    out.seeds = in.seeds();
    out.threads = in.threads();
    out.movesPerSeed = in.moves_per_seed();
    out.timeBudgetMs = in.time_budget_ms();
    out.canFlip = in.allow_flip();
    out.shouldMoveConnectors = in.move_connectors();
    out.shouldMoveMountingHoles = in.move_mounting_holes();
    out.shouldMoveTestPoints = in.move_test_points();
    if (auto error = RefsToKernel(in.movable(), "movable", out.movable)) {
        return *std::move(error);
    }
    if (auto error = RefsToKernel(in.fixed(), "fixed", out.fixed)) {
        return *std::move(error);
    }
    if (auto error = EdgeRulesToKernel(in, out.edgeRules)) {
        return *std::move(error);
    }
    out.gapNm = core::Nm(in.gap_nm());
    if (auto error = PartGapsToKernel(in, out.partGaps)) {
        return *std::move(error);
    }
    for (const auto& [term, weight] : in.score().weights()) {
        out.weights[term] = weight;
    }
    for (const pb::DecouplingPairSpec& pair : in.decoupling_pairs()) {
        out.decouplingPairs.push_back(
            {pair.cap_power(), pair.ic_power(), pair.cap_ground(), pair.ic_ground()});
    }
    return out;
}

engine::v2::CopperCheck ToProto(const kernel::CopperCheckReport& in)
{
    pb::CopperCheck out;
    switch (in.outcome) {
    case kernel::CopperCheckReport::Outcome::k_NotRun:
        out.set_outcome(pb::CopperCheck::OUTCOME_NOT_RUN);
        break;
    case kernel::CopperCheckReport::Outcome::k_CleanFirst:
        out.set_outcome(pb::CopperCheck::OUTCOME_CLEAN_FIRST);
        break;
    case kernel::CopperCheckReport::Outcome::k_CleanLater:
        out.set_outcome(pb::CopperCheck::OUTCOME_CLEAN_LATER);
        break;
    case kernel::CopperCheckReport::Outcome::k_NoneClean:
        out.set_outcome(pb::CopperCheck::OUTCOME_NONE_CLEAN);
        break;
    }
    out.set_legal_seeds(in.legalSeeds);
    out.set_seeds_checked(in.seedsChecked);
    out.set_capped(in.isCapped);
    out.set_committed(static_cast<std::int32_t>(in.committed));
    // The check moved the parts on a copy and never refilled there: every pour's fill waits for a refill
    // (its scoped DRC leaves findings with pours out, so none says so: B723).
    constexpr bool k_areFillsStale = true;
    std::int32_t count = 0;
    for (const kicad::BoardInspector::DrcViolation& finding : in.findings) {
        *out.add_findings() = ToProto(finding, std::format("copper-{}", ++count), k_areFillsStale);
    }
    out.set_findings_total(static_cast<std::int32_t>(in.findingsTotal));
    count = 0;
    for (const kicad::BoardInspector::DrcViolation& finding : in.oldTrackFindings) {
        *out.add_old_track_findings() =
            ToProto(finding, std::format("old-track-{}", ++count), k_areFillsStale);
    }
    out.set_old_track_total(static_cast<std::int32_t>(in.oldTrackTotal));
    out.set_has_pours(in.hasPours);
    out.set_check_ms(in.checkMs);
    return out;
}

engine::v2::PlacementReport::NotLegalReason ToProto(const kernel::NotLegalReason in)
{
    switch (in) {
    case kernel::NotLegalReason::k_None:
        return pb::PlacementReport::NOT_LEGAL_REASON_UNSPECIFIED;
    case kernel::NotLegalReason::k_Rules:
        return pb::PlacementReport::NOT_LEGAL_REASON_RULES;
    case kernel::NotLegalReason::k_Copper:
        return pb::PlacementReport::NOT_LEGAL_REASON_COPPER;
    }
    return pb::PlacementReport::NOT_LEGAL_REASON_UNSPECIFIED;
}

engine::v2::PartRuleBreak::Rule ToProto(const solvers::PlacementRule in)
{
    switch (in) {
    case solvers::PlacementRule::k_Overlap:
        return pb::PartRuleBreak::RULE_OVERLAP;
    case solvers::PlacementRule::k_Gap:
        return pb::PartRuleBreak::RULE_GAP;
    case solvers::PlacementRule::k_OffBoard:
        return pb::PartRuleBreak::RULE_OFF_BOARD;
    case solvers::PlacementRule::k_Area:
        return pb::PartRuleBreak::RULE_AREA;
    case solvers::PlacementRule::k_Keepout:
        return pb::PartRuleBreak::RULE_KEEPOUT;
    case solvers::PlacementRule::k_Edge:
        return pb::PartRuleBreak::RULE_EDGE;
    }
    return pb::PartRuleBreak::RULE_UNSPECIFIED;
}

engine::v2::PlacementAsGiven ToProto(const solvers::AsGivenCounts& in)
{
    const auto count = [&in](const solvers::PlacementRule rule) {
        return static_cast<std::int32_t>(in.byRule.at(static_cast<std::size_t>(rule)));
    };
    pb::PlacementAsGiven out;
    out.set_movable_breaking(static_cast<std::int32_t>(in.movableBreaking));
    out.set_too_close(static_cast<std::int32_t>(in.tooClose));
    out.set_overlap(count(solvers::PlacementRule::k_Overlap));
    out.set_gap(count(solvers::PlacementRule::k_Gap));
    out.set_off_board(count(solvers::PlacementRule::k_OffBoard));
    out.set_area(count(solvers::PlacementRule::k_Area));
    out.set_keepout(count(solvers::PlacementRule::k_Keepout));
    out.set_edge(count(solvers::PlacementRule::k_Edge));
    return out;
}

engine::v2::PlacementReport ToProto(const kernel::PlacementReport& in)
{
    pb::PlacementReport out;
    out.set_legal(in.isLegal);
    out.set_repeatable(in.isRepeatable);
    out.set_parts(static_cast<std::int32_t>(in.parts));
    out.set_movable(static_cast<std::int32_t>(in.movable));
    out.set_moves_per_seed(in.movesPerSeed);
    out.set_winner(static_cast<std::int32_t>(in.winner));
    *out.mutable_before() = TermsToProto(in.before);
    *out.mutable_after() = TermsToProto(in.after);
    out.set_cost_before(in.costBefore);
    out.set_cost_after(in.costAfter);
    for (const std::string& part : in.illegalParts) {
        out.add_illegal_parts(part);
    }
    for (const std::string& part : in.illegalFixedParts) {
        out.add_illegal_fixed_parts(part);
    }
    for (const std::string& part : in.gapOnlyParts) {
        out.add_gap_only_parts(part);
    }
    for (const kernel::FixedPartInfo& fixed : in.fixed) {
        pb::FixedPart* added = out.add_fixed();
        added->set_part(fixed.part);
        added->set_reason(fixed.reason);
    }
    for (const kernel::SeedSummary& seed : in.seeds) {
        pb::SeedResult* added = out.add_seeds();
        added->set_seed(seed.seed);
        added->set_cost(seed.cost);
        added->set_legal(seed.isLegal);
        added->set_hpwl_nm(seed.terms.hpwlNm);
        added->set_accepted(seed.accepted);
        added->set_skipped(seed.isSkipped);
        added->set_copper_checked(seed.isCopperChecked);
        added->set_copper_findings(static_cast<std::int32_t>(seed.copperFindings));
    }
    out.set_decoupling_pair_count(static_cast<std::int32_t>(in.decouplingPairCount));
    out.set_decoupling_pairs_given(in.areDecouplingPairsGiven);
    out.set_threads(in.threads);
    out.set_search_ms(in.searchSeconds * 1000.0);
    *out.mutable_copper_check() = ToProto(in.copper);
    out.set_not_legal_reason(ToProto(in.notLegalReason));
    for (const kernel::PartRuleBreak& entry : in.ruleBreaks) { // L1-P2
        pb::PartRuleBreak* added = out.add_rule_breaks();
        added->set_part(entry.part);
        added->set_rule(ToProto(entry.rule));
        for (const std::string& other : entry.others) {
            added->add_others(other);
        }
        added->set_others_total(static_cast<std::int32_t>(entry.othersTotal));
        added->set_as_given(entry.isAsGiven);
        added->set_fixed(entry.isFixed);
    }
    *out.mutable_as_given() = ToProto(in.asGiven);
    return out;
}

engine::v2::JobDone ToJobDone(const kernel::OptimizeResult& in)
{
    pb::JobDone out;
    *out.mutable_apply_result() = ToProto(in.apply);
    if (in.report) {
        *out.mutable_placement_report() = ToProto(*in.report);
    }
    out.set_summary(Summary(in));
    return out;
}

} // namespace perfboard::api
