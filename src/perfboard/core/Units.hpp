// The unit types the engine stores geometry in (docs/CODING_STANDARD.md §2.2 and S-11).
//
//   Nm    whole nanometres, 64-bit. KiCad's own unit: 1 mm = 1,000,000 nm.
//   Ddeg  tenths of a degree, 32-bit. 90° = 900 ddeg.
//
// Floating-point millimetres and degrees appear only at the API edge, never in stored geometry.

#pragma once

#include "perfboard/core/Quantity.hpp"

#include <cstdint>

namespace perfboard::core {

struct NmTag
{
};
struct DdegTag
{
};

using Nm = Quantity<NmTag, std::int64_t>;
using Ddeg = Quantity<DdegTag, std::int32_t>;

inline constexpr std::int64_t k_nmPerMm = 1'000'000;
inline constexpr std::int32_t k_ddegPerDegree = 10;

} // namespace perfboard::core
