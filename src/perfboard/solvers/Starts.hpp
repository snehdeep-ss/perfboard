// Starts (D1-T7): placements a search can start from, for demos, benches and tests. Each keeps every part's
// angle and side, and moves only the parts it is given (in the order given); every other part stays as
// placed.
//
// - Heap: the parts in rows to the left of the search area (PlacementJob.hpp's SearchArea), as an engineer
//   gets them from the schematic: the tallest first, each row filled from left to right up to the area's
//   width, rows from the area's top down, k_heapGapNm between courtyards and k_heapGapNm * 5 from the area.
//   The demo's "before" picture (One-Air-Max: every part the job moves, the connectors too).
// - Scramble: each part somewhere random inside the search area (grid-snapped), from a seed.
// The parts must be the board's (checked in debug builds).

#pragma once

#include "perfboard/model/Board.hpp"
#include "perfboard/solvers/PlacementJob.hpp"

#include <cstdint>
#include <span>

namespace perfboard::solvers {

inline constexpr core::Nm k_heapGapNm{1'000'000}; // 1 mm

[[nodiscard]] Placement Heap(const model::Board& board, std::span<const std::uint32_t> parts);

[[nodiscard]] Placement Scramble(const model::Board& board, std::span<const std::uint32_t> parts,
                                 std::uint64_t seed);

} // namespace perfboard::solvers
