// Random (D1-T6): the search's own random numbers, the same in every process and with every standard library.
// SplitMix64 turns one seed into a state (and makes the seeds of a job's runs, T7); xoshiro256** (Blackman
// and Vigna, 2018) makes the numbers; the draws on top are our own, never the standard library's
// distributions, which differ between libraries (M4-T7's review). No allocation, no clock.

#pragma once

#include <array>
#include <cstdint>

namespace perfboard::solvers {

// The next SplitMix64 number from `state` (which moves on).
[[nodiscard]] std::uint64_t SplitMix64(std::uint64_t& state) noexcept;

class Random
{
public:
    // The state: four SplitMix64 numbers from `seed`.
    explicit Random(std::uint64_t seed) noexcept;

    [[nodiscard]] std::uint64_t Next() noexcept;
    // A whole number in [0, n), each as likely (n > 0; 0 gives 0).
    [[nodiscard]] std::uint64_t Below(std::uint64_t n) noexcept;
    // A whole number in [low, high], each as likely (low <= high).
    [[nodiscard]] std::int64_t Between(std::int64_t low, std::int64_t high) noexcept;
    // A number in [0, 1), from 53 random bits.
    [[nodiscard]] double Unit() noexcept;

private:
    std::array<std::uint64_t, 4> m_state{};
};

} // namespace perfboard::solvers
