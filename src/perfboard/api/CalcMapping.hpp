// CalcMapping (SK-T7): the Calculate RPC on the calc library (ADR-0018, docs/design/calculators.md). A
// CalculateRequest's typed calculation maps field by field onto the library's request (the library works in
// the proto's units, so nothing is converted), the answer onto a CalculateResponse, a refusal onto an
// ErrorInfo. Here too are the checks only the RPC can make, before any calculator runs: the request's form
// (exactly one typed calculation; the old form, `kind` and a map of `inputs`, carries no sources and is
// refused) and the run's calc_id. Pure functions: no KiCad, no session, no board.

#pragma once

#include "perfboard/engine/v2/perfboard_engine.pb.h"

#include <grpcpp/support/status_code_enum.h>
#include <string>
#include <string_view>
#include <variant>

namespace perfboard::api {

// Why a calculation gives no answer: the call's gRPC status and its ErrorInfo (code, message, hint and the
// `input` it is about, by its path in the request).
struct CalcRefusal
{
    grpc::StatusCode status = grpc::StatusCode::INVALID_ARGUMENT;
    engine::v2::ErrorInfo error;
};

// The answer to `request`, or why there is none (NOT_IMPLEMENTED and UNSUPPORTED_CASE answer UNIMPLEMENTED,
// every other code INVALID_ARGUMENT). Deterministic: equal requests give equal replies, calc_id included.
[[nodiscard]] std::variant<engine::v2::CalculateResponse, CalcRefusal>
RunCalculation(const engine::v2::CalculateRequest& request);

// "sha256:" and the SHA-256, in hex, of `methodVersion`, a zero byte and the typed calculation's bytes
// (protobuf's deterministic serialisation). Opaque: another build may lay out the bytes differently.
[[nodiscard]] std::string CalcId(std::string_view methodVersion,
                                 const google::protobuf::Message& calculation);

} // namespace perfboard::api
