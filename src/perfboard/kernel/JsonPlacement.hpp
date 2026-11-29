// JsonPlacement (D1-T7, D1-T8): a placement job request from JSON, and its report to JSON, in the proto's
// names (PlacementJob, PlaceOnEdge, ScoreSpec), so protobuf's JSON parser reads the same lines
// (tests/unit/api/PlacementMappingTest.cpp). Used by JsonCodec. Internal to perfboard_kernel (it exposes
// nlohmann/json).
//
// A request: {"seed": 1, "seeds": 8, "threads": 0, "moves_per_seed": 0, "time_budget_ms": 0,
// "allow_flip": false, "move_connectors": false, "move_mounting_holes": false, "move_test_points": false,
// "movable": [ItemRef], "fixed": [ItemRef], "edge_rules": [{"item": ItemRef, "edge": "EDGE_BOTTOM",
// "overhang_nm": 0, "position_along": 0.5, "rotation_ddeg": 900}], "branch": {...}, "expect_revision": N,
// "dry_run": false, "intent": "...", "checks": {"scoped_drc": true} (M5-T9: the winner's edit checked, as an
// apply's), "score": {"weights": {"wirelength": 1, ...}}, "decoupling_pairs":
// [{"cap_power": "C7.2", "ic_power": "U1.2", "cap_ground": "C7.1", "ic_ground": "U1.1"}], "gap_nm": 0,
// "part_gaps": [{"item": ItemRef, "gap_nm": 0}], "copper_check": true (L1-P1; not in the proto: false is the
// engine before L1-P1, for tests)}; every field may be left out (the defaults above; no `edge`
// or EDGE_UNSPECIFIED: refused by ResolveJob; no `position_along`: anywhere along the side; no
// `rotation_ddeg`: as placed). `candidates_to_return` above 1 and `strategy_labels` (branches, M6) are
// refused; `respect_regions` is read and not used. A report writes the gap's numbers (`gap_pairs` in the
// terms, `gap_only_parts`) only when they are not 0 or empty (D1c-T5), so a job without gaps gives the
// lines it gave before. L1-P1: "copper_check" (the proto's CopperCheck, without its time),
// "not_legal_reason", and each seed's "copper_checked" and "copper_findings" only when the check ran; its
// time is the timing's "copper_check_ms". L1-P2: "rule_breaks" (the proto's PartRuleBreak) only when a part
// breaks a rule, and "as_given" (PlacementAsGiven) only when a movable part breaks one on the board as given.

#pragma once

#include "perfboard/kernel/JsonReader.hpp"
#include "perfboard/kernel/PlacementRequest.hpp"
#include "perfboard/kernel/PlacementScore.hpp"

#include <nlohmann/json.hpp>
#include <string_view>

namespace perfboard::kernel {

// L1-P1: the proto's names of the copper check's outcome and of a refusal's reason.
[[nodiscard]] std::string_view CopperOutcomeName(CopperCheckReport::Outcome outcome) noexcept;
[[nodiscard]] std::string_view NotLegalReasonName(NotLegalReason reason) noexcept;
// L1-P2: the proto's name of a rule a part breaks (PartRuleBreak.Rule).
[[nodiscard]] std::string_view PlacementRuleName(solvers::PlacementRule rule) noexcept;

// Throws core::EngineException (k_InvalidArgument) for bad input (see JsonReader).
[[nodiscard]] PlacementRequest ParsePlacementRequest(const JsonReader& reader);

// What the search found, without times (the same in every run of the same request).
[[nodiscard]] nlohmann::json PlacementReportToJson(const PlacementReport& report);
// The times: the whole search, the threads, and each seed's time and tries per second.
[[nodiscard]] nlohmann::json PlacementTimingToJson(const PlacementReport& report);
// A placement's score (D1-T17): the terms as a report gives them, "decoupling_pairs", "fixed_moved" and
// "fixed": [{"part", "reason", "moved"}].
[[nodiscard]] nlohmann::json PlacementScoreToJson(const PlacementScore& score);

} // namespace perfboard::kernel
