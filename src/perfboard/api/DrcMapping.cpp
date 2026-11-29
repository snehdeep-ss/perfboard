#include "perfboard/api/DrcMapping.hpp"

#include "perfboard/analysis/EstimatedOverlaps.hpp"
#include "perfboard/api/GrpcErrors.hpp"
#include "perfboard/api/ProtoMapping.hpp"

#include <algorithm>
#include <cstddef>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace perfboard::api {

namespace {

namespace pb = engine::v2;

constexpr double k_nm2PerMm2 = 1e12;
// M5-T9: an edit's answer keeps its size bounded (a placement job can move every part): its scoped report
// keeps this many findings of each type, its new, changed and resolved lists this many each; the counts stay
// exact.
constexpr std::int32_t k_editReportPerType = 5;
constexpr std::int32_t k_editListed = 100;
constexpr double k_nmPerMm = 1e6;

pb::NotCheckedReason ReasonOf(const kicad::NotCheckedReason reason)
{
    switch (reason) {
    case kicad::NotCheckedReason::k_FullDrcOnly:
        return pb::NOT_CHECKED_REASON_FULL_DRC_ONLY;
    case kicad::NotCheckedReason::k_PendingRefill:
        return pb::NOT_CHECKED_REASON_PENDING_REFILL;
    case kicad::NotCheckedReason::k_BoardEdgeMoved:
        return pb::NOT_CHECKED_REASON_BOARD_EDGE;
    case kicad::NotCheckedReason::k_FromToRule:
        return pb::NOT_CHECKED_REASON_FROM_TO_RULE;
    case kicad::NotCheckedReason::k_RulesUnreadable:
        return pb::NOT_CHECKED_REASON_RULES_UNREADABLE;
    case kicad::NotCheckedReason::k_NeedsSchematic:
        return pb::NOT_CHECKED_REASON_NEEDS_SCHEMATIC;
    case kicad::NotCheckedReason::k_NotShownYet: // M5-T11: full DRC only, with its own `why`
        return pb::NOT_CHECKED_REASON_FULL_DRC_ONLY;
    }
    return pb::NOT_CHECKED_REASON_UNSPECIFIED; // not reached: every reason is above
}

// `types` less the report's disabled rules (a type the board ignores, or the library checks when some part
// wasn't checked: they have their own fields), into checked_types.
void AddCheckedTypes(const std::vector<std::string>& types, pb::CheckReport& out)
{
    for (const std::string& type : types) {
        if (std::ranges::find(out.disabled_rules(), type) == out.disabled_rules().end()) {
            out.add_checked_types(type);
        }
    }
}

// A type not checked, with its reason as the enum and in words (NotCheckedWhy, DrcMapping.hpp).
void AddNotChecked(const std::string& type, const kicad::NotCheckedReason reason, pb::CheckReport& out)
{
    pb::TypeNotChecked& added = *out.add_types_not_checked();
    added.set_type(type);
    added.set_reason(ReasonOf(reason));
    added.set_why(std::string(NotCheckedWhy(reason)));
}

// The model's index of each part ID (the IDs come from the same session, so each is there).
std::vector<model::PartIndex> PartsOf(const std::vector<std::string>& ids, const model::Board& model)
{
    std::vector<model::PartIndex> parts;
    for (const std::string& id : ids) {
        if (const std::optional<model::PartIndex> part = model.FindPart(id)) {
            parts.push_back(*part);
        }
    }
    return parts;
}

// One estimated overlap as a finding (CheckReport.estimated_findings).
void FillEstimated(pb::Finding& finding, const analysis::EstimatedOverlap& overlap, const model::Board& model,
                   std::string id)
{
    const std::vector<std::string>& names = model.GetDesignConst().partNames;
    const std::string& first = names[overlap.first.value];
    const std::string& second = names[overlap.second.value];
    std::vector<std::string> estimated;
    for (const model::PartIndex part : {overlap.first, overlap.second}) {
        if (model.IsCourtyardEstimated(part)) {
            estimated.push_back(names[part.value]);
        }
    }
    const double areaMm2 = static_cast<double>(overlap.areaNm2) / k_nm2PerMm2;
    finding.set_id(std::move(id));
    finding.set_checker("model");
    finding.set_type("estimated_courtyards_overlap");
    finding.set_severity(pb::Finding::SEVERITY_WARNING);
    finding.set_message(
        std::format("the courtyards of {} and {} overlap by {:.3f} mm² (estimated, not a KiCad rule: {} no "
                    "courtyard of {}, "
                    "so KiCad's DRC doesn't check it)",
                    first, second, areaMm2,
                    estimated.size() == 2 ? first + " and " + second + " have" : estimated.front() + " has",
                    estimated.size() == 2 ? "their own" : "its own"));
    finding.add_items()->set_refdes(first);
    finding.add_items()->set_refdes(second);
    finding.add_nets("");
    finding.add_nets("");
    finding.mutable_location()->set_x_nm((overlap.shared.min.x.GetValue() + overlap.shared.max.x.GetValue()) /
                                         2);
    finding.mutable_location()->set_y_nm((overlap.shared.min.y.GetValue() + overlap.shared.max.y.GetValue()) /
                                         2);
    finding.set_layer(-1); // courtyards on the parts' side: not about one copper layer
    finding.set_value(areaMm2);
    finding.set_limit(0.0);
    finding.set_fix_hint(std::format("move them at least {:.3f} mm apart, or give the footprint a courtyard",
                                     static_cast<double>(std::min(overlap.shared.max.x - overlap.shared.min.x,
                                                                  overlap.shared.max.y - overlap.shared.min.y)
                                                             .GetValue()) /
                                         k_nmPerMm));
}

// The estimated overlaps of `scope` (every part if empty), at most `maxFindings` of them listed (0 = all).
void AddEstimatedOverlaps(const model::Board& model, const std::span<const model::PartIndex> scope,
                          const std::int32_t maxFindings, pb::CheckReport& out)
{
    const std::vector<analysis::EstimatedOverlap> overlaps = analysis::FindEstimatedOverlaps(model, scope);
    out.set_estimated_count(static_cast<std::int32_t>(overlaps.size()));
    for (std::size_t i = 0; i < overlaps.size(); ++i) {
        if (maxFindings > 0 && std::cmp_greater_equal(i, maxFindings)) {
            break;
        }
        FillEstimated(*out.add_estimated_findings(), overlaps[i], model, "est-" + std::to_string(i + 1));
    }
}

} // namespace

std::variant<std::optional<kernel::DrcScope>, kernel::ErrorInfo> ToDrcScope(const pb::RunDrcRequest& in)
{
    kernel::DrcScope scope;
    switch (in.scope_case()) {
    case pb::RunDrcRequest::kFull:
    case pb::RunDrcRequest::SCOPE_NOT_SET:
        return std::optional<kernel::DrcScope>();
    case pb::RunDrcRequest::kRegion: {
        const pb::Box2& region = in.region();
        if (region.min().x_nm() > region.max().x_nm() || region.min().y_nm() > region.max().y_nm()) {
            return MakeErrorInfo(error_code::k_badRegion, "the region's min is above its max",
                                 "give min as the smaller x and y, in nm");
        }
        scope.kind = kernel::DrcScope::Kind::k_Region;
        scope.region = {{core::Nm(region.min().x_nm()), core::Nm(region.min().y_nm())},
                        {core::Nm(region.max().x_nm()), core::Nm(region.max().y_nm())}};
        return std::optional<kernel::DrcScope>(std::move(scope));
    }
    case pb::RunDrcRequest::kItems:
        break;
    }
    if (in.items().items().empty()) {
        return MakeErrorInfo(error_code::k_emptyQuery, "the DRC's items scope names no item",
                             "name at least one part, or run a full DRC");
    }
    scope.kind = kernel::DrcScope::Kind::k_Items;
    for (const pb::ItemRef& ref : in.items().items()) {
        std::optional<kernel::ItemRef> item = ToKernel(ref);
        if (!item) {
            return MakeErrorInfo(error_code::k_emptyRef, "an item of the DRC's scope has no reference",
                                 "set refdes or uuid");
        }
        scope.items.push_back(std::move(*item));
    }
    return std::optional<kernel::DrcScope>(std::move(scope));
}

std::string_view NotCheckedWhy(const kicad::NotCheckedReason reason)
{
    switch (reason) {
    case kicad::NotCheckedReason::k_FullDrcOnly:
        return "a scoped check can't promise this type: only a full DRC checks it";
    case kicad::NotCheckedReason::k_PendingRefill:
        return "it is about copper pour fills: a full DRC checks it (after a refill, if parts moved)";
    case kicad::NotCheckedReason::k_BoardEdgeMoved:
        return "a part checked carries a board edge (Edge.Cuts or Margin), and the outline's findings reach "
               "items far from it: run a full DRC";
    case kicad::NotCheckedReason::k_FromToRule:
        return "a rule of the board's uses fromTo(), whose answer only a full DRC can give: run a full DRC";
    case kicad::NotCheckedReason::k_RulesUnreadable:
        return "the board's rules file didn't read, so which rules hold isn't known: fix the file, then run "
               "a "
               "full DRC";
    case kicad::NotCheckedReason::k_NeedsSchematic:
        return "it compares the board with its schematic, and perfboard has no schematic yet, so no DRC of "
               "ours "
               "looks for it";
    case kicad::NotCheckedReason::k_NotShownYet:
        return "the proof has not shown this type yet; a full DRC checks it";
    }
    return "not checked"; // not reached: every reason is above
}

pb::CheckReport ToFullReport(const kicad::BoardInspector::DrcResult& in, const DrcTypes& types,
                             const model::Board& model, const std::int32_t maxFindingsPerType,
                             const bool areFillsStale)
{
    pb::CheckReport out = ToProto(in, maxFindingsPerType, areFillsStale);
    out.set_scope(pb::CHECK_SCOPE_FULL);
    std::vector<std::string> checked;
    for (const std::string& type : types.allTypes) {
        if (std::ranges::find(out.disabled_rules(), type) != out.disabled_rules().end()) {
            continue; // the board ignores it, or the engine skipped it: disabled_rules says so, nothing else
        }
        if (std::ranges::find(types.schematicTypes, type) != types.schematicTypes.end()) {
            AddNotChecked(type, kicad::NotCheckedReason::k_NeedsSchematic, out);
        } else {
            checked.push_back(type);
        }
    }
    AddCheckedTypes(checked, out);
    AddEstimatedOverlaps(model, {}, maxFindingsPerType, out);
    return out;
}

pb::CheckReport ToScopedReport(const kernel::ScopedDrcAnswer& in, const pb::CheckScope scope,
                               const model::Board& model, const std::int32_t maxFindingsPerType,
                               const bool areFillsStale)
{
    pb::CheckReport out = ToProto(in.check.drc, maxFindingsPerType, areFillsStale);
    out.set_scope(scope);
    AddCheckedTypes(in.check.checkedTypes, out);
    for (const kicad::TypeNotChecked& type : in.check.typesNotChecked) {
        AddNotChecked(type.type, type.reason, out);
    }
    const std::vector<model::PartIndex> parts = PartsOf(in.scopePartIds, model);
    std::vector<std::string> names;
    names.reserve(parts.size());
    for (const model::PartIndex part : parts) {
        names.push_back(model.GetDesignConst().partNames[part.value]);
    }
    std::ranges::sort(names);
    for (std::string& name : names) {
        out.add_scope_parts(std::move(name));
    }
    out.set_pour_findings_not_checked(true);
    out.set_place_view_items(static_cast<std::int32_t>(in.check.placeScope.size()));
    out.set_near_findings_not_shown(static_cast<std::int32_t>(in.check.nearFindingsLeftOut));
    AddEstimatedOverlaps(model, parts, maxFindingsPerType, out);
    return out;
}

} // namespace perfboard::api

namespace perfboard::api {

namespace {

// Each finding into `real` (with ids "<prefix>-1", ...) or, when the board excludes it, into `excluded`
// (ids "<prefix>-excluded-1", ..., numbered by prefix: new and changed excluded ones share the list, not the
// numbers), the first k_editListed of each; returns how many were not excluded (all, whatever was kept).
std::int32_t AddEditFindings(const std::vector<kernel::Finding>& findings, const std::string& prefix,
                             const bool areFillsStale, google::protobuf::RepeatedPtrField<pb::Finding>& real,
                             google::protobuf::RepeatedPtrField<pb::Finding>& excluded)
{
    std::int32_t realCount = 0;
    std::int32_t excludedCount = 0;
    for (const kernel::Finding& finding : findings) {
        std::int32_t& count = finding.isExcluded ? excludedCount : realCount;
        ++count;
        if (count <= k_editListed) {
            *(finding.isExcluded ? excluded.Add() : real.Add()) =
                ToProto(finding, std::format("{}{}-{}", prefix, finding.isExcluded ? "-excluded" : "", count),
                        areFillsStale);
        }
    }
    return realCount;
}

} // namespace

void AddEditCheck(const kernel::ApplyResult& in, const bool wasAsked, const model::Board& model,
                  pb::ApplyResult& out)
{
    pb::EditCheckReport& report = *out.mutable_check();
    if (!in.check) {
        if (wasAsked && in.isCommitted) {
            report.set_why_not_checked(in.whyNotChecked);
        }
        return;
    }
    const kernel::EditCheck& check = *in.check;
    report.set_checked(true);
    kernel::ScopedDrcAnswer answer;
    answer.revision = check.revision;
    answer.check = check.scoped;
    answer.scopePartIds = check.movedPartIds;
    const bool areFillsStale = check.pours.IsStale();
    *report.mutable_report() =
        ToScopedReport(answer, pb::CHECK_SCOPE_EDIT, model, k_editReportPerType, areFillsStale);
    // M5-T10: the check's own revision and pours (with a refill in the same call, the ops', before the
    // refill).
    report.set_revision(check.revision);
    *report.mutable_report()->mutable_pours() = ToProto(check.pours);
    const kernel::EditFindings& found = check.findings;
    report.set_has_base(found.hasBase);
    report.set_base_revision(found.baseRevision);
    report.set_new_count(AddEditFindings(found.appeared, "drc-new", areFillsStale,
                                         *out.mutable_new_findings(),
                                         *report.mutable_new_excluded_findings()));
    report.set_changed_count(AddEditFindings(found.changed, "drc-changed", areFillsStale,
                                             *out.mutable_changed_findings(),
                                             *report.mutable_new_excluded_findings()));
    report.set_resolved_count(AddEditFindings(found.resolved, "drc-resolved", areFillsStale,
                                              *out.mutable_resolved_findings(),
                                              *report.mutable_resolved_excluded_findings()));
    for (const kernel::UnconnectedChange& change : found.unconnected) {
        pb::UnconnectedChange& added = *report.add_unconnected_changes();
        added.set_net(change.net);
        added.set_before(static_cast<std::int32_t>(change.before));
        added.set_after(static_cast<std::int32_t>(change.after));
    }
    report.set_not_known_before(static_cast<std::int32_t>(found.notKnownBefore));
    report.set_made_stale(static_cast<std::int32_t>(found.madeStale));
    report.set_stale_findings(static_cast<std::int32_t>(found.staleTotal));
}

} // namespace perfboard::api
