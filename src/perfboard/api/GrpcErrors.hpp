// GrpcErrors: how call-level problems reach the caller (M3-Q4, ADR-0013). A refused transaction is a
// normal answer (ApplyResult.transaction_error, status OK). Problems with the call itself (bad message,
// unknown session, not allowed, engine bug) get a gRPC status code AND an ErrorInfo (a stable code and a
// hint) in the trailing metadata key "perfboard-error-bin", so the caller always learns what to do. This
// includes the RPCs not built yet: UNIMPLEMENTED with NOT_IMPLEMENTED (UnbuiltRpcs.hpp).

#pragma once

#include "perfboard/engine/v2/perfboard_engine.pb.h"
#include "perfboard/kernel/Transaction.hpp"

#include <grpcpp/grpcpp.h>
#include <optional>
#include <string>
#include <string_view>

namespace perfboard::api {

inline constexpr std::string_view k_errorMetadataKey = "perfboard-error-bin";

// Stable codes for call-level problems (the message says more, the hint says what to do).
namespace error_code {
inline constexpr std::string_view k_sessionOpen = "SESSION_OPEN";       // one session per process (M3-Q1)
inline constexpr std::string_view k_unknownSession = "UNKNOWN_SESSION"; // wrong or closed session ID
inline constexpr std::string_view k_unknownBranch = "UNKNOWN_BRANCH";   // M3 has one branch: "main"
inline constexpr std::string_view k_sessionBroken = "SESSION_BROKEN";   // KiCad failed: only close works
inline constexpr std::string_view k_boardOutsideRoot = "BOARD_OUTSIDE_ROOT";
inline constexpr std::string_view k_boardNotFound = "BOARD_NOT_FOUND";
inline constexpr std::string_view k_badBoardPath = "BAD_BOARD_PATH"; // not a .kicad_pcb file
inline constexpr std::string_view k_boardLoadFailed = "BOARD_LOAD_FAILED";
inline constexpr std::string_view k_unsupportedField = "UNSUPPORTED_FIELD"; // a field M3 can't honour (Q13)
inline constexpr std::string_view k_unsupportedSeed = "UNSUPPORTED_SEED";
inline constexpr std::string_view k_engineVersionMismatch = "ENGINE_VERSION_MISMATCH";
inline constexpr std::string_view k_serverStopping = "SERVER_STOPPING";
inline constexpr std::string_view k_journalTooBig = "JOURNAL_TOO_BIG"; // longer than the message limit
// RunDrc (M5-T8b): a scope it can't check yet (a track, via or net: M7) or at all (a group, a region name).
inline constexpr std::string_view k_unsupportedScope = "UNSUPPORTED_SCOPE";
inline constexpr std::string_view k_emptyScope = "EMPTY_SCOPE"; // RunDrc (M5-T8b): no part meets the region
inline constexpr std::string_view k_scopeTooBig =
    "SCOPE_TOO_BIG"; // RunDrc (M5-T8b): more parts than a scope takes
inline constexpr std::string_view k_rulesDisabled =
    "RULES_DISABLED"; // fail_on_disabled_rules was set, some rules aren't checked
inline constexpr std::string_view k_drcFailed = "DRC_FAILED";               // KiCad's DRC stopped part-way
inline constexpr std::string_view k_unsupportedQuery = "UNSUPPORTED_QUERY"; // a Query kind not built yet
inline constexpr std::string_view k_emptyQuery = "EMPTY_QUERY"; // no query kind, or no items named
inline constexpr std::string_view k_unknownNet = "UNKNOWN_NET"; // the net query's name isn't on the board
// B848: a net named as KiCad shows it, which two or more nets read as (none named exactly so).
inline constexpr std::string_view k_ambiguousNet = "AMBIGUOUS_NET";
inline constexpr std::string_view k_badRegion = "BAD_REGION";             // min is above max
inline constexpr std::string_view k_badMaxItems = "BAD_MAX_ITEMS";        // negative
inline constexpr std::string_view k_viewTooBig = "VIEW_TOO_BIG";          // the view over the message limit
inline constexpr std::string_view k_reportTooBig = "REPORT_TOO_BIG";      // findings over the message limit
inline constexpr std::string_view k_notImplemented = "NOT_IMPLEMENTED";   // an RPC not built yet (M4-T12)
inline constexpr std::string_view k_unsupportedView = "UNSUPPORTED_VIEW"; // Render: schematic or 3D (D1-T3)
inline constexpr std::string_view k_badWidth = "BAD_WIDTH";               // Render: width_px out of range
// Render: a layer the board lacks, or a picture too big.
inline constexpr std::string_view k_badRender = "BAD_RENDER";
// Render: KiCad couldn't draw (the board is unchanged, the session stays usable).
inline constexpr std::string_view k_renderFailed = "RENDER_FAILED";
inline constexpr std::string_view k_imageTooBig = "IMAGE_TOO_BIG"; // the picture is over the message limit
inline constexpr std::string_view k_noFormat = "NO_FORMAT";        // Export: no format asked for (D1-T17d)
// Export: the files over the message limit.
inline constexpr std::string_view k_exportTooBig = "EXPORT_TOO_BIG";
// Export: KiCad couldn't write or read back the files (the board is unchanged).
inline constexpr std::string_view k_exportFailed = "EXPORT_FAILED";
// Export: a kicad_target KiCad's downgrade doesn't know (L1-T3).
inline constexpr std::string_view k_unknownKicadTarget = "UNKNOWN_KICAD_TARGET";
// Calculate: the answer over the message limit (SK-T7). A calculation's own refusals carry the calc library's
// codes (SOURCE_MISSING, INVALID_INPUT, ...: docs/design/calculators.md).
inline constexpr std::string_view k_answerTooBig = "ANSWER_TOO_BIG";
inline constexpr std::string_view k_internal = "INTERNAL";
} // namespace error_code

// A failed status with `error` in the call's trailing metadata.
[[nodiscard]] grpc::Status ErrorStatus(grpc::ServerContext& context, grpc::StatusCode code,
                                       const kernel::ErrorInfo& error);
// The same with the proto's ErrorInfo, for the fields the kernel's lacks (Calculate's `input`, SK-T7).
[[nodiscard]] grpc::Status ErrorStatus(grpc::ServerContext& context, grpc::StatusCode code,
                                       const engine::v2::ErrorInfo& error);

// The ErrorInfo a server sent with a failed call, if any (for clients and tests).
[[nodiscard]] std::optional<engine::v2::ErrorInfo> ErrorInfoOf(const grpc::ClientContext& context);

} // namespace perfboard::api
