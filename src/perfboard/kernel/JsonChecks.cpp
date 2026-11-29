#include "perfboard/kernel/JsonChecks.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace perfboard::kernel {

namespace {

using Json = nlohmann::json;

Json FindingToJson(const Finding& finding)
{
    Json items = Json::array();
    for (const kicad::BoardInspector::ViolationItem& item : finding.items) {
        items.push_back({{"id", item.id}, {"refdes", item.refdes}, {"net", item.net}});
    }
    return {{"type", finding.type},
            {"message", finding.message},
            {"items", items},
            {"x_nm", finding.xNm},
            {"y_nm", finding.yNm},
            {"layer", finding.layer},
            {"severity", finding.isError ? "SEVERITY_ERROR" : "SEVERITY_WARNING"},
            {"excluded", finding.isExcluded},
            {"exclusion_comment", finding.exclusionComment}};
}

} // namespace

Json FindingsToJson(const std::vector<Finding>& findings)
{
    Json list = Json::array();
    for (const Finding& finding : findings) {
        list.push_back(FindingToJson(finding));
    }
    return list;
}

std::string_view NotCheckedReasonName(const kicad::NotCheckedReason reason) noexcept
{
    switch (reason) {
    case kicad::NotCheckedReason::k_FullDrcOnly:
        return "NOT_CHECKED_REASON_FULL_DRC_ONLY";
    case kicad::NotCheckedReason::k_PendingRefill:
        return "NOT_CHECKED_REASON_PENDING_REFILL";
    case kicad::NotCheckedReason::k_BoardEdgeMoved:
        return "NOT_CHECKED_REASON_BOARD_EDGE";
    case kicad::NotCheckedReason::k_FromToRule:
        return "NOT_CHECKED_REASON_FROM_TO_RULE";
    case kicad::NotCheckedReason::k_RulesUnreadable:
        return "NOT_CHECKED_REASON_RULES_UNREADABLE";
    case kicad::NotCheckedReason::k_NeedsSchematic:
        return "NOT_CHECKED_REASON_NEEDS_SCHEMATIC";
    case kicad::NotCheckedReason::k_NotShownYet: // M5-T11: given as full DRC only, as the API does
        return "NOT_CHECKED_REASON_FULL_DRC_ONLY";
    }
    return "NOT_CHECKED_REASON_UNSPECIFIED";
}

Json PourAgeToJson(const PourAge& pours)
{
    return {{"has_pours", pours.hasPours},
            {"stale", pours.IsStale()},
            {"filled_at_revision", pours.filledAtRevision},
            {"stale_since_revision", pours.hasPours ? pours.staleSince.value_or(0) : std::uint64_t{0}}};
}

Json RefillToJson(const RefillReport& refill)
{
    return {{"revision", refill.revision},
            {"zones", refill.zones},
            {"zone_layers", refill.zoneLayers},
            {"zone_layers_changed", refill.zoneLayersChanged},
            {"pours_before", PourAgeToJson(refill.poursBefore)},
            {"metrics_before",
             {{"unrouted_connections", refill.metricsBefore.unconnected},
              {"ratsnest_length_nm", refill.metricsBefore.ratsnestLength.GetValue()},
              {"routed_length_nm", refill.metricsBefore.routedLength.GetValue()},
              {"via_count", refill.metricsBefore.vias}}}};
}

Json EditCheckToJson(const EditCheck& check)
{
    const EditFindings& found = check.findings;
    Json unconnected = Json::array();
    for (const UnconnectedChange& change : found.unconnected) {
        unconnected.push_back({{"net", change.net}, {"before", change.before}, {"after", change.after}});
    }
    Json notChecked = Json::array();
    for (const kicad::TypeNotChecked& type : check.scoped.typesNotChecked) {
        notChecked.push_back({{"type", type.type}, {"reason", NotCheckedReasonName(type.reason)}});
    }
    return {{"has_base", found.hasBase},
            {"base_revision", found.baseRevision},
            {"revision", check.revision}, // M5-T10: the revision checked (the ops', with a refill after them)
            {"pours", PourAgeToJson(check.pours)},
            {"new_findings", FindingsToJson(found.appeared)},
            {"changed_findings", FindingsToJson(found.changed)},
            {"resolved_findings", FindingsToJson(found.resolved)},
            {"unconnected_changes", unconnected},
            {"not_known_before", found.notKnownBefore},
            {"made_stale", found.madeStale},
            {"stale_findings", found.staleTotal},
            {"findings_by_type", check.scoped.drc.countByType},
            {"excluded_by_type", check.scoped.drc.excludedByType},
            {"types_not_checked", notChecked},
            {"board_edge_moved", check.scoped.isBoardEdgeMoved},
            {"pour_findings_left_out", check.scoped.pourFindingsLeftOut}};
}

} // namespace perfboard::kernel
