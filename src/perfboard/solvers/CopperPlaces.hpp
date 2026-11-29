// CopperPlaces (M7b-T6): the keys of RouteCopper's place index. The board is cut into square cells of 1 mm; a
// piece of copper or a box is listed under every cell it reaches, so "what is near here" asks only a few
// cells. The keys are only ever looked up, never walked in the index's own order (RouteCopper.hpp).

#pragma once

#include "perfboard/model/Geometry.hpp"
#include "perfboard/solvers/PathSearch.hpp"

#include <cstdint>
#include <vector>

namespace perfboard::solvers {

// The cells a box reaches.
[[nodiscard]] std::vector<std::uint64_t> BucketsOf(const model::Box& box);

// The cells a piece's copper reaches: column by column, the cells over the part of its line that lies in that
// column (widened by half the piece's width). For a long diagonal that is a strip, not its whole box. Every
// point of the copper lies in one of them.
[[nodiscard]] std::vector<std::uint64_t> BucketsOf(const SearchCopper& piece);

} // namespace perfboard::solvers
