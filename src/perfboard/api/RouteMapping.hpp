// RouteMapping (D1-T14): a route job's protobuf messages ↔ the kernel's plain types. Pure functions: no
// KiCad, no gRPC (as ProtoMapping.hpp, whose rules it follows).
//
// A RouteJob maps field for field onto kernel::RouteRequest, as the command line's `route` line reads it; the
// Session checks the numbers (INVALID_JOB) and the branch and revision, as for the command line. The fields
// kept for later answer UNSUPPORTED_FIELD with their milestone (CheckRouteLaterFields, which the service
// calls before mapping): `nets`, `classes` and `allowed_layers` (M7, the user's answer to D1-T14 Q3),
// `candidates_to_return` above 1 (M6).

#pragma once

#include "perfboard/engine/v2/perfboard_engine.pb.h"
#include "perfboard/kernel/RouteRequest.hpp"
#include "perfboard/kernel/Transaction.hpp"

#include <optional>

namespace perfboard::api {

[[nodiscard]] std::optional<kernel::ErrorInfo> CheckRouteLaterFields(const engine::v2::RouteJob& in);

[[nodiscard]] kernel::RouteRequest ToKernel(const engine::v2::RouteJob& in);

[[nodiscard]] engine::v2::RouteReport ToProto(const kernel::RouteReport& in,
                                              const kernel::RouteTiming& timing);

// M7b-T9: Loom's counts as the report carries them (LoomStats' Loom 2.0 fields; the cross-check's
// differences counted, not listed).
[[nodiscard]] engine::v2::LoomCounts ToProto(const kernel::LoomStats& in);

// The job's last event: the ApplyResult (the ROUTE entry's revision, or the refusal), the report if
// Freerouting gave a session or Loom drew (with Loom's counts, M7b-T9), and a one-line summary for the AI.
[[nodiscard]] engine::v2::JobDone ToJobDone(const kernel::RouteResult& in);

} // namespace perfboard::api
