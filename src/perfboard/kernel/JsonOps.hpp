// JsonOps: an Op to and from JSON, in the proto's names. Shared by JsonCodec (requests) and JournalJson
// (the journal keeps the applied ops). Internal to perfboard_kernel (it exposes nlohmann/json).

#pragma once

#include "perfboard/kernel/JsonReader.hpp"
#include "perfboard/kernel/Op.hpp"
#include "perfboard/kernel/Transaction.hpp"

#include <nlohmann/json.hpp>
#include <string>

namespace perfboard::kernel {

// Throws core::EngineException (k_InvalidArgument) for bad input (see JsonReader).
[[nodiscard]] Op ParseOp(const JsonReader& reader);
[[nodiscard]] nlohmann::json OpToJson(const Op& op);

[[nodiscard]] ItemRef ParseItemRef(const JsonReader& reader);
[[nodiscard]] nlohmann::json ItemRefToJson(const ItemRef& ref);

// The branch a request names (its optional "branch": {"session_id", "branch_id"}): the branch ID, empty if
// none. session_id is ignored: one session per process (the service checks it, M3-T5).
[[nodiscard]] std::string ParseBranchId(const JsonReader& request);

// The "checks" of an apply, an undo or a placement job (the proto's CheckPolicy); none: the defaults. The
// ratsnest is always updated: "ratsnest" is read for strictness only and stays true, as in api::ProtoMapping.
[[nodiscard]] CheckPolicy ParseChecks(const JsonReader& reader);

} // namespace perfboard::kernel
