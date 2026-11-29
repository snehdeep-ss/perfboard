#include "perfboard/kernel/PlacementScore.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/kernel/PlacementRequest.hpp"
#include "perfboard/solvers/FixedParts.hpp"

namespace perfboard::kernel {

PlacementScore ScorePlacement(const model::Board& now, const model::Board& asOpened)
{
    PB_PRECONDITION(now.PartCount() == asOpened.PartCount(), "ScorePlacement: two different boards");
    PlacementScore score;
    const std::vector<model::PadPair> pairs = DetectedPadPairs(now, &asOpened);
    score.decouplingPairs = static_cast<std::int64_t>(pairs.size() / 2); // each pair: power and ground
    score.terms = model::Scorer(now, {}, pairs).GetTermsConst();

    const solvers::FixedParts fixed(asOpened, solvers::PlacementJob{});
    const std::vector<std::string>& names = asOpened.GetDesignConst().partNames;
    for (std::uint32_t p = 0; p < asOpened.PartCount(); ++p) {
        const model::PartIndex part{p};
        if (!fixed.IsFixed(part)) {
            continue;
        }
        const bool isMoved =
            now.GetPose(part) != asOpened.GetPose(part) || now.IsBottom(part) != asOpened.IsBottom(part);
        score.fixed.push_back({names[p], std::string(solvers::ReasonText(fixed.GetReason(part))), isMoved});
        score.fixedMoved += isMoved ? 1 : 0;
    }
    return score;
}

} // namespace perfboard::kernel
