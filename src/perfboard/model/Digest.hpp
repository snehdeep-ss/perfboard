// Digest: one number for everything in a model::Board (search columns, exact poses, design data), in a fixed
// order, each field length-prefixed: the same board gives the same digest in every process (on little-endian
// machines, which is all we build for), and any changed field changes it. 64-bit FNV-1a (core/Hash.hpp): for
// "are these the same?", not a security hash.

#pragma once

#include "perfboard/model/Board.hpp"
#include "perfboard/model/Copper.hpp"

#include <cstdint>

namespace perfboard::model {

[[nodiscard]] std::uint64_t Digest(const Board& board) noexcept;

// M5-T15: the same for the copper (Copper.hpp): the stackup, every segment, arc (with its polyline), via,
// zone, fill, polygon and ring point, in the copper's own order. A number of its own: Digest(Board) never
// covers the copper, so the board's digest, which tests and checks pin, stays as it was, and a route or a
// refill (which change copper only) leaves it alone.
[[nodiscard]] std::uint64_t CopperDigest(const Copper& copper) noexcept;

} // namespace perfboard::model
