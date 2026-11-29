// Hash: FNV-1a, a small, fast 64-bit hash for "are these two byte strings the same?".
//
// Used for board fingerprints (perfboard/kicad/BoardFingerprint.hpp): equal text gives an equal
// hash, and a single changed byte changes it. It is NOT a security hash: anyone can make two inputs
// with the same hash on purpose. Constant-time is not a goal either.

#pragma once

#include <cstdint>
#include <string_view>

namespace perfboard::core {

inline constexpr std::uint64_t k_fnvOffsetBasis = 14695981039346656037ULL; // FNV-1a, 64-bit
inline constexpr std::uint64_t k_fnvPrime = 1099511628211ULL;

// One FNV-1a step: `hash` with one more byte mixed in (for hashing a sequence of fields without a buffer).
[[nodiscard]] constexpr std::uint64_t Fnv1a64Step(const std::uint64_t hash, const std::uint8_t byte) noexcept
{
    return (hash ^ byte) * k_fnvPrime;
}

// FNV-1a, 64-bit, of a byte string.
[[nodiscard]] constexpr std::uint64_t Fnv1a64(const std::string_view bytes) noexcept
{
    std::uint64_t hash = k_fnvOffsetBasis;
    for (const char byte : bytes) {
        hash = Fnv1a64Step(hash, static_cast<std::uint8_t>(byte));
    }
    return hash;
}

} // namespace perfboard::core
