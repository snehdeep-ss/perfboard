// JsonChecks (M5-T9): what an edit's check found, the pours' age and (M5-T10) a refill, as JSON for the
// command line's result lines (JsonCodec's ApplyResultLine), in the proto's names where it has them
// (EditCheckReport, PourAge, RefillReport).
// Internal to perfboard_kernel (it exposes nlohmann/json).
//
// "check": {"has_base", "base_revision", "revision" and "pours" (M5-T10: the revision checked and its pours'
// age), "new_findings", "changed_findings", "resolved_findings" (each finding: "type", "message", "items"
// [{"id", "refdes", "net"}], "x_nm", "y_nm", "layer", "severity", "excluded", "exclusion_comment"),
// "unconnected_changes" [{"net", "before", "after"}], "not_known_before", "made_stale", "stale_findings",
// "findings_by_type" (the scoped check's findings now, not excluded, by type), "excluded_by_type",
// "types_not_checked" [{"type", "reason"}], "board_edge_moved", "pour_findings_left_out"}. Its times are not
// in it: they go to the line's "timing".

#pragma once

#include "perfboard/kernel/SessionTypes.hpp"

#include <nlohmann/json.hpp>
#include <string_view>
#include <vector>

namespace perfboard::kernel {

// DRC findings as an edit's check gives them (L1-P1: the copper check's too).
[[nodiscard]] nlohmann::json FindingsToJson(const std::vector<Finding>& findings);

// {"has_pours", "stale", "filled_at_revision", "stale_since_revision"} (0 when fresh, as the proto).
[[nodiscard]] nlohmann::json PourAgeToJson(const PourAge& pours);

[[nodiscard]] nlohmann::json EditCheckToJson(const EditCheck& check);

// M5-T10: {"revision", "zones", "zone_layers", "zone_layers_changed", "pours_before" (as PourAgeToJson),
// "metrics_before" (the proto's DesignMetrics names)}, the proto's RefillReport without its time.
[[nodiscard]] nlohmann::json RefillToJson(const RefillReport& refill);

// The proto's NotCheckedReason name, e.g. "NOT_CHECKED_REASON_FULL_DRC_ONLY".
[[nodiscard]] std::string_view NotCheckedReasonName(kicad::NotCheckedReason reason) noexcept;

} // namespace perfboard::kernel
