// PourStubs (L1-V2, internal to the solvers; PourJoins.hpp's point 2): a power or ground join's stub as legs
// on the 45-degree grid. A stub starts at a pad's centre point: a first leg along one of 8 directions (0
// east, then each 45 degrees clockwise: KiCad's y points down), then at most one second leg turned 45 degrees
// left or right. Legs grow in steps of k_pourStubStepNm (a diagonal step: k_pourDiagonalStepNm along each
// axis). Whole numbers only.

#pragma once

#include "perfboard/core/Units.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/model/Geometry.hpp"
#include "perfboard/solvers/PathSearch.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace perfboard::solvers {

// Each direction's step, in nm along x and y.
inline constexpr std::array<std::array<std::int64_t, 2>, 8> k_stubSteps = {{{50'000, 0},
                                                                            {35'355, 35'355},
                                                                            {0, 50'000},
                                                                            {-35'355, 35'355},
                                                                            {-50'000, 0},
                                                                            {-35'355, -35'355},
                                                                            {0, -50'000},
                                                                            {35'355, -35'355}}};

// A stub's shape: its first leg's direction and steps, then its turn (-1 left, +1 right, 0 none) and steps.
struct StubShape
{
    std::uint32_t dir = 0;
    std::int32_t first = 0;
    std::int32_t turn = 0;
    std::int32_t second = 0;
};

// The stubs of `steps` steps for the first-leg directions `dirs` (in their order), in PourJoins.hpp's order
// of ties: the straight one, then the left turns, then the right turns, each the longer first leg first.
[[nodiscard]] std::vector<StubShape> StubShapesOf(std::int32_t steps, std::span<const std::uint32_t> dirs);

// The stub's tracks of `net` on `layer`, `neckNm` wide, from `at` (the pad's centre point), in order.
[[nodiscard]] std::vector<SearchCopper>
StubTracks(model::NetIndex net, model::Point at, const StubShape& shape, std::size_t layer, core::Nm neckNm);

} // namespace perfboard::solvers
