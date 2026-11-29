// ModelOrder (internal, M7-T4): the board's footprints and pads in the order our model holds them.
// ModelBuilder builds the model in this order, and DetailRouter finds a model pad's KiCad pad by it, so the
// two always agree. Footprints by ID; each footprint's pads by pad number in natural order (2 before 10),
// then by ID.
//
// Internal: hands out KiCad pointers, so only this library's own .cpp files may include it.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <vector>

class BOARD;
class FOOTPRINT;
class PAD;

namespace perfboard::kicad {

// Non-const: the design reader hands them to KiCad's expression context, which takes non-const items.
[[nodiscard]] std::vector<FOOTPRINT*> SortedFootprints(BOARD& board);

[[nodiscard]] std::vector<const PAD*> SortedPads(const FOOTPRINT& footprint);

// Every pad of the board: element i is the model's pad i (model::PadIndex{i}).
[[nodiscard]] std::vector<const PAD*> PadsInModelOrder(BOARD& board);

} // namespace perfboard::kicad
