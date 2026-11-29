// The router's working parts shared by WireRouter.cpp (a net's joins), WireRouterOwnMap.cpp (the net's own
// points) and WireRouterSearch.cpp (one search). Not API: only those three files include it.
#pragma once

#include "perfboard/schematic/WireRouter.hpp"

#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace perfboard::schematic {

// The ways as bits, one per Direction.
inline constexpr std::uint8_t k_allWays = 0x0F;

[[nodiscard]] constexpr std::uint8_t WayBit(const Direction way) noexcept
{
    return static_cast<std::uint8_t>(1U << static_cast<std::uint32_t>(way));
}

[[nodiscard]] constexpr Direction Opposite(const Direction way) noexcept
{
    return static_cast<Direction>((static_cast<std::uint32_t>(way) + 2U) % 4U);
}

// A net while it is being routed: what its joins drew so far, which terminals are used, and which pieces are
// joined (a small union-find, no recursion).
struct WireRouter::NetState
{
    const NetToRoute* net = nullptr;
    // Each drawn wire with the piece whose join drew it.
    std::vector<std::pair<std::int32_t, WireNm>> drawn;
    // [piece][terminal]: 1 once a wire starts or ends there.
    std::vector<std::vector<std::uint8_t>> usedTerminals;
    // [piece]: the union-find's parent.
    std::vector<std::int32_t> groupParent;
};

// ---- Shared by the search and the own map (WireRouterSearch.cpp, WireRouterOwnMap.cpp) ----

inline constexpr std::int32_t k_routerWays = 4;

[[nodiscard]] inline std::size_t RouterAt(const std::int32_t index) noexcept
{
    return static_cast<std::size_t>(index);
}

// A net id on a point that is neither "no net" nor the net being routed.
[[nodiscard]] inline bool IsOtherNet(const std::int32_t net, const std::int32_t netId) noexcept
{
    return net != k_gridNoNet && net != netId;
}

} // namespace perfboard::schematic
