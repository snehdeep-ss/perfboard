// AiViews: the compact JSON views the AI reads instead of KiCad's files (M3-T8/T9, ADR-0006). The format is
// written down in docs/design/ai-views.md; this code and that page change together.
//
// Rules: names, not IDs (a uuid, and the part's unique name, only when a refdes repeats on the board);
// millimetres rounded to 1 µm; degrees to 0.1°; short keys; default values left out; sorted by refdes in
// natural order (R2 before R10, core/NaturalOrder.hpp); capped, with "more": N. The same board state always
// gives the same bytes.
//
// Plain functions on plain data: no KiCad, no gRPC calls. The service checks the request first
// (EngineService::Query); these functions assume a request they support.

#pragma once

#include "perfboard/engine/v2/perfboard_engine.pb.h"
#include "perfboard/kicad/BoardViews.hpp"
#include "perfboard/model/Board.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::api {

inline constexpr std::int32_t k_defaultMaxItems = 200; // QueryRequest.max_items = 0
// An `items` query that finds at most this many parts lists each one's pins with their nets (D1-T16b), at
// most k_pinsPerPart of them per part (a big connector or BGA would not fit in an AI's answer).
inline constexpr std::size_t k_pinNetsUpTo = 5;
inline constexpr std::size_t k_pinsPerPart = 64;

// A view's text: QueryResponse.items_json and .summary.
struct ViewAnswer
{
    std::string itemsJson;
    std::string summary;
};

// The footprint view for an `items` or `region` query, from every footprint on the board (any order). An
// `items` query may also name nets, groups and regions (M4-T10): `board` (our model at the same head) says
// which parts they hold, and each pad's net when the query finds at most k_pinNetsUpTo parts.
[[nodiscard]] ViewAnswer ViewFootprints(const std::vector<kicad::FootprintView>& footprints,
                                        const model::Board& board, const engine::v2::QueryRequest& request);

// The regions view (M4-T10): the board's rule areas (keepouts and placement areas), groups and sheets.
[[nodiscard]] ViewAnswer ViewRegions(const model::Board& board, std::int32_t maxItems);

// The decoupling view (D1-T9, DecouplingView.cpp): the power, ground and unknown nets, the decoupling pairs
// and the capacitors left unpaired, each with its reason (analysis::FindNetRoles, analysis::FindDecoupling
// with `asOpened`, the same board as it was opened: Session::GetModelAsOpenedConst). Distances are where the
// parts stand now (`board`).
[[nodiscard]] ViewAnswer ViewDecoupling(const model::Board& board, const model::Board& asOpened,
                                        std::int32_t maxItems);

// The net view: its pads, and its unrouted connections with their count and length (M3-T9). Pads are named
// with the parts' unique names from `board`, our model at the same head (M4-T11).
[[nodiscard]] ViewAnswer ViewNet(const kicad::NetView& net, const model::Board& board, std::int32_t maxItems);

// The unrouted view: every unrouted connection, longest first, with the count and total length (M3-T9). Pads
// named as in the net view.
[[nodiscard]] ViewAnswer ViewUnrouted(const std::vector<kicad::UnroutedConnection>& connections,
                                      const model::Board& board, std::int32_t maxItems);

} // namespace perfboard::api
