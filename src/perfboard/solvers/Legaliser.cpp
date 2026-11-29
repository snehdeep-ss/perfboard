#include "perfboard/solvers/Legaliser.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/model/Pose.hpp"
#include "perfboard/solvers/Annealer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <optional>
#include <utility>

namespace perfboard::solvers {

namespace {

constexpr std::int64_t k_fineRings = 20; // rings k_gridNm apart: up to 1 mm
constexpr double k_ringGrowth = 1.25;    // then each ring a quarter further out
constexpr int k_turns = 4;

// 16 directions, every 22.5°, as fixed numbers (cos, sin), so the spots don't depend on the maths library.
constexpr std::array<std::pair<double, double>, 16> k_directions{{
    {1.0, 0.0},
    {0.9238795325112867, 0.3826834323650898},
    {0.7071067811865476, 0.7071067811865476},
    {0.3826834323650898, 0.9238795325112867},
    {0.0, 1.0},
    {-0.3826834323650898, 0.9238795325112867},
    {-0.7071067811865476, 0.7071067811865476},
    {-0.9238795325112867, 0.3826834323650898},
    {-1.0, 0.0},
    {-0.9238795325112867, -0.3826834323650898},
    {-0.7071067811865476, -0.7071067811865476},
    {-0.3826834323650898, -0.9238795325112867},
    {0.0, -1.0},
    {0.3826834323650898, -0.9238795325112867},
    {0.7071067811865476, -0.7071067811865476},
    {0.9238795325112867, -0.3826834323650898},
}};

} // namespace

Legaliser::Legaliser(const model::Board& board, const PlacementJob& job, const FixedParts& fixed)
    : m_job(&job), m_fixed(&fixed), m_radiiNm{0}
{
    const model::Box area = SearchArea(board);
    const double sizeNm =
        std::max(1.0, std::hypot(static_cast<double>((area.max.x - area.min.x).GetValue()),
                                 static_cast<double>((area.max.y - area.min.y).GetValue())));
    for (std::int64_t k = 1; k <= k_fineRings; ++k) {
        m_radiiNm.push_back(k * k_gridNm.GetValue());
    }
    auto radiusNm = static_cast<double>(m_radiiNm.back());
    while (radiusNm < sizeNm) {
        radiusNm *= k_ringGrowth;
        m_radiiNm.push_back(std::llround(radiusNm));
    }
}

bool Legaliser::Place(model::Scorer& scorer, Placement& placement, const model::PartIndex part) noexcept
{
    const model::SearchPose from = placement.poses[part.value];
    const bool isBottom = placement.sides[part.value] != 0;
    const bool isRuled = scorer.FindEdgeRulePtrConst(part) != nullptr;
    for (const std::int64_t radiusNm : m_radiiNm) {
        std::optional<model::SearchPose> best;
        double bestCost = 0.0;
        const std::size_t directions = radiusNm == 0 ? 1 : k_directions.size();
        for (std::size_t d = 0; d < directions; ++d) {
            const auto [cosine, sine] = k_directions.at(d);
            const auto r = static_cast<double>(radiusNm);
            const core::Nm x(SnapToGrid(from.anchor.x.GetValue() + std::llround(r * cosine)));
            const core::Nm y(SnapToGrid(from.anchor.y.GetValue() + std::llround(r * sine)));
            for (int turn = 0; turn < (isRuled ? 1 : k_turns); ++turn) {
                model::SearchPose pose{{x, y}, model::NormalizeDdeg(from.angle + core::Ddeg(900 * turn))};
                if (isRuled) {
                    pose = scorer.SnapToEdge(part, pose, isBottom);
                }
                const model::Scorer::MovePreview preview = scorer.PreviewMove(part, pose, isBottom);
                const double cost = model::Combine(preview.change, m_job->weights);
                if (preview.isPartLegal && (!best || cost < bestCost)) {
                    best = pose;
                    bestCost = cost;
                }
            }
        }
        if (best) {
            static_cast<void>(scorer.ApplyMove(part, *best, isBottom));
            placement.poses[part.value] = {best->anchor, model::NormalizeDdeg(best->angle)};
            return true;
        }
    }
    return false;
}

LegaliseResult Legaliser::Run(model::Scorer& scorer, Placement& placement)
{
    PB_PRECONDITION(placement.poses.size() == placement.sides.size(),
                    "Legaliser::Run: one pose and one side per part");
    LegaliseResult result;
    for (std::int32_t pass = 0; pass < k_maxLegalisePasses; ++pass) {
        ++result.passes;
        std::int64_t moved = 0;
        for (const std::uint32_t p : m_fixed->GetMovable()) {
            if (!scorer.IsPartLegal({p}) && Place(scorer, placement, {p})) {
                ++moved;
            }
        }
        result.moves += moved;
        if (moved == 0) {
            break;
        }
    }
    for (std::uint32_t p = 0; p < placement.poses.size(); ++p) {
        if (!scorer.IsPartLegal({p})) {
            (m_fixed->IsFixed({p}) ? result.illegalFixedParts : result.illegalParts).push_back({p});
        }
    }
    result.isLegal = result.illegalParts.empty();
    return result;
}

} // namespace perfboard::solvers
