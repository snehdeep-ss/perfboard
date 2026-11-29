// AnalyzeMapping (M5-T18): the Analyze RPC's request into the kernel's ask (kernel::AnalysisAsk), and its
// answer into an AnalyzeResult. Pure functions: no KiCad, no session; the service (EngineServiceAnalyze.cpp)
// calls them.
//
// The request: the kinds built are RETURN_PATH, LOOP_AREA and TOO_THIN; any other kind is
// UNSUPPORTED_ANALYSIS (UNIMPLEMENTED, the hint names the built ones); no kind, NO_ANALYSIS;
// include_heatmaps, UNSUPPORTED_FIELD; a region with min above max, BAD_REGION; an empty items list,
// EMPTY_QUERY; an item with no reference, EMPTY_REF. A kind named twice is answered once. The currents map
// field by field onto analysis::NetCurrent (a message left out reads as a value of 0 with no source, which
// the calculator refuses: that net reads "not checked").
//
// The answer: one AnalysisReport per kind, in AnalysisKind's number order; each with the estimate's own words
// (analysis::EstimateWords) as fields; names for parts, nets and layers (as `hello` prints them); lengths in
// nm. No map and no time in it: the same answer gives the same bytes (B37).

#pragma once

#include "perfboard/engine/v2/perfboard_engine.pb.h"
#include "perfboard/kernel/Analysis.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/model/Copper.hpp"

#include <grpcpp/support/status_code_enum.h>
#include <span>
#include <string_view>
#include <variant>

namespace perfboard::api {

namespace error_code {
// Analyze (M5-T18): a kind not built (only RETURN_PATH, LOOP_AREA and TOO_THIN are).
inline constexpr std::string_view k_unsupportedAnalysis = "UNSUPPORTED_ANALYSIS";
// Analyze: no kind asked for.
inline constexpr std::string_view k_noAnalysis = "NO_ANALYSIS";
} // namespace error_code

// Why an Analyze request is refused before the board is read: its status and ErrorInfo.
struct AnalyzeRefusal
{
    grpc::StatusCode status = grpc::StatusCode::INVALID_ARGUMENT;
    kernel::ErrorInfo error;
};

[[nodiscard]] std::variant<kernel::AnalysisAsk, AnalyzeRefusal>
ToAnalysisAsk(const engine::v2::AnalyzeRequest& in);

// The answer as the API gives it. `board` and `copper`: the head's (the ones the answer was made from), for
// names; `ask`: the request's (the currents a too-thin check names).
[[nodiscard]] engine::v2::AnalyzeResult ToProto(const kernel::AnalysisAnswer& answer,
                                                const kernel::AnalysisAsk& ask, const model::Board& board,
                                                const model::Copper& copper);

// Each report's detail (for the service's ToProto and the tests).
[[nodiscard]] engine::v2::PowerLoopsReport ToProto(const analysis::ScopedPowerLoops& in,
                                                   const model::Board& board);
[[nodiscard]] engine::v2::ReturnPathReport ToProto(const analysis::ScopedReturnPath& in,
                                                   const model::Board& board, const model::Copper& copper);
[[nodiscard]] engine::v2::TooThinReport ToProto(const analysis::ScopedTooThin& in,
                                                std::span<const analysis::NetCurrent> currents,
                                                const model::Board& board, const model::Copper& copper);

} // namespace perfboard::api
