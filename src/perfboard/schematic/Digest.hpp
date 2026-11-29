// Digest: one 64-bit number for a whole design, to check a replayed journal step against the one first made
// (ADR-0030, point 5). Equal designs give equal numbers in every process; any change to any field changes it
// (barring a hash collision: FNV-1a, not a security hash).

#pragma once

#include "perfboard/schematic/Design.hpp"

#include <cstdint>

namespace perfboard::schematic {

// FNV-1a (core/Hash.hpp) over every field, each length-prefixed, in the design's canonical order
// (SortDesign): the order its lists were given in does not change the number.
[[nodiscard]] std::uint64_t Digest(const Design& design);

} // namespace perfboard::schematic
