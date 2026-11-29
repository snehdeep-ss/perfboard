// PlacementMapping (D1-T8): a placement job's protobuf messages ↔ the kernel's plain types. Pure functions:
// no KiCad, no gRPC (as ProtoMapping.hpp, whose rules it follows).
//
// Into the kernel, a PlacementJob is checked only for what proto3 allows but the kernel can't take: an
// ItemRef with no kind (EMPTY_REF) and an edge number the Edge enum doesn't define (BAD_ENUM). Everything
// else (unknown parts, numbers out of range, an edge rule naming no side, unknown score terms) is left to
// kernel::ResolveJob, exactly as for the command line's `optimize_placement` line, so both readers turn the
// same request into the same kernel::PlacementRequest (tests/unit/api/PlacementMappingTest.cpp checks every
// request file). The fields kept for branches (`candidates_to_return` above 1, `strategy_labels`: M6) are
// refused by the service before mapping (UNSUPPORTED_FIELD); `respect_regions` is not read (regions are
// always respected). The proto's optional `seed` unset means 1, as a missing "seed" in JSON.

#pragma once

#include "perfboard/engine/v2/perfboard_engine.pb.h"
#include "perfboard/kernel/PlacementRequest.hpp"
#include "perfboard/kernel/Transaction.hpp"

#include <variant>

namespace perfboard::api {

// The request, or the first problem found (in field order).
[[nodiscard]] std::variant<kernel::PlacementRequest, kernel::ErrorInfo>
ToKernel(const engine::v2::PlacementJob& in);

[[nodiscard]] engine::v2::PlacementReport ToProto(const kernel::PlacementReport& in);
// L1-P1: the copper check (its findings with the ids "copper-1", ... and "old-track-1", ...) and a refusal's
// reason.
[[nodiscard]] engine::v2::CopperCheck ToProto(const kernel::CopperCheckReport& in);
[[nodiscard]] engine::v2::PlacementReport::NotLegalReason ToProto(kernel::NotLegalReason in);
// L1-P2: a rule a part breaks, and the board as given.
[[nodiscard]] engine::v2::PartRuleBreak::Rule ToProto(solvers::PlacementRule in);
[[nodiscard]] engine::v2::PlacementAsGiven ToProto(const solvers::AsGivenCounts& in);

// The job's last event: the ApplyResult (the winner's revision, or the refusal), the report if the search
// ran, and a one-line summary for the AI.
[[nodiscard]] engine::v2::JobDone ToJobDone(const kernel::OptimizeResult& in);

} // namespace perfboard::api
