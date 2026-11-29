// PourStubs (L1-V2): PourStubs.hpp says what.

#include "perfboard/solvers/PourStubs.hpp"

#include "perfboard/solvers/PourJoins.hpp"

#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

namespace perfboard::solvers {

namespace {

static_assert(k_stubSteps[0][0] == k_pourStubStepNm && k_stubSteps[1][0] == k_pourDiagonalStepNm,
              "PourStubs: the steps are PourJoins.hpp's");

model::Point Walk(const model::Point from, const std::uint32_t dir, const std::int32_t steps) noexcept
{
    return {from.x + core::Nm(k_stubSteps.at(dir)[0] * steps),
            from.y + core::Nm(k_stubSteps.at(dir)[1] * steps)};
}

} // namespace

std::vector<StubShape> StubShapesOf(const std::int32_t steps, const std::span<const std::uint32_t> dirs)
{
    std::vector<StubShape> shapes;
    for (const std::uint32_t dir : dirs) {
        shapes.push_back({dir, steps, 0, 0});
        for (const std::int32_t turn : {-1, 1}) {
            for (std::int32_t first = steps - 1; first >= 1; --first) {
                shapes.push_back({dir, first, turn, steps - first});
            }
        }
    }
    return shapes;
}

std::vector<SearchCopper> StubTracks(const model::NetIndex net, const model::Point at, const StubShape& shape,
                                     const std::size_t layer, const core::Nm neckNm)
{
    std::vector<SearchCopper> tracks;
    const auto add = [&](const model::Point a, const model::Point b) {
        tracks.push_back({CopperKind::k_Track, net, layer, a, b, neckNm, core::Nm(0), false, false});
    };
    const model::Point bend = Walk(at, shape.dir, shape.first);
    add(at, bend);
    if (shape.turn != 0) {
        const auto second = static_cast<std::uint32_t>((shape.dir + (shape.turn < 0 ? 7U : 1U)) % 8U);
        add(bend, Walk(bend, second, shape.second));
    }
    return tracks;
}

} // namespace perfboard::solvers
