#include "perfboard/solvers/Random.hpp"

#include <limits>

namespace perfboard::solvers {

namespace {

std::uint64_t RotateLeft(const std::uint64_t x, const int k) noexcept
{
    return (x << k) | (x >> (64 - k));
}

} // namespace

std::uint64_t SplitMix64(std::uint64_t& state) noexcept
{
    state += 0x9E3779B97F4A7C15ULL;
    std::uint64_t z = state;
    z = (z ^ (z >> 30U)) * 0xBF58476D1CE4E5B9ULL;
    z = (z ^ (z >> 27U)) * 0x94D049BB133111EBULL;
    return z ^ (z >> 31U);
}

Random::Random(std::uint64_t seed) noexcept
{
    for (std::uint64_t& word : m_state) {
        word = SplitMix64(seed);
    }
}

std::uint64_t Random::Next() noexcept
{
    const std::uint64_t result = RotateLeft(m_state[1] * 5, 7) * 9;
    const std::uint64_t t = m_state[1] << 17U;
    m_state[2] ^= m_state[0];
    m_state[3] ^= m_state[1];
    m_state[1] ^= m_state[2];
    m_state[0] ^= m_state[3];
    m_state[2] ^= t;
    m_state[3] = RotateLeft(m_state[3], 45);
    return result;
}

std::uint64_t Random::Below(const std::uint64_t n) noexcept
{
    if (n == 0) {
        return 0;
    }
    // Draws that land in the last, incomplete run of n are thrown away, so every remainder is as likely.
    const std::uint64_t limit =
        std::numeric_limits<std::uint64_t>::max() - std::numeric_limits<std::uint64_t>::max() % n;
    std::uint64_t x = Next();
    while (x >= limit) {
        x = Next();
    }
    return x % n;
}

std::int64_t Random::Between(const std::int64_t low, const std::int64_t high) noexcept
{
    const std::uint64_t span = static_cast<std::uint64_t>(high) - static_cast<std::uint64_t>(low) + 1;
    return static_cast<std::int64_t>(static_cast<std::uint64_t>(low) + Below(span));
}

double Random::Unit() noexcept
{
    constexpr double k_twoToMinus53 = 1.0 / static_cast<double>(1ULL << 53U);
    return static_cast<double>(Next() >> 11U) * k_twoToMinus53;
}

} // namespace perfboard::solvers
