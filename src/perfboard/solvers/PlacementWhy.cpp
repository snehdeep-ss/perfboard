#include "perfboard/solvers/PlacementWhy.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/model/Score.hpp"

#include <algorithm>
#include <utility>

namespace perfboard::solvers {

namespace {

using Rules = std::array<bool, k_placementRuleCount>;

constexpr std::size_t At(const PlacementRule rule) noexcept
{
    return static_cast<std::size_t>(rule);
}

Rules RulesOf(const model::Scorer::PartBreaks& breaks) noexcept
{
    Rules rules{};
    rules[At(PlacementRule::k_Overlap)] = !breaks.overlaps.empty();
    rules[At(PlacementRule::k_Gap)] = !breaks.gaps.empty();
    rules[At(PlacementRule::k_OffBoard)] = breaks.isOutside;
    rules[At(PlacementRule::k_Area)] = !breaks.areas.empty();
    rules[At(PlacementRule::k_Keepout)] = !breaks.keepouts.empty();
    rules[At(PlacementRule::k_Edge)] = breaks.isEdgeMissed;
    return rules;
}

// The rules `part` breaks as `scorer` keeps it (none if it is legal).
Rules RulesOf(model::Scorer& scorer, const model::PartIndex part)
{
    return scorer.IsPartLegal(part) ? Rules{} : RulesOf(scorer.ExplainPart(part));
}

std::vector<std::uint32_t> IndicesOf(const std::vector<model::PartIndex>& parts)
{
    std::vector<std::uint32_t> indices;
    indices.reserve(parts.size());
    for (const model::PartIndex part : parts) {
        indices.push_back(part.value);
    }
    return indices;
}

// `breaks` (of `part`, in the placement) as one RuleBreak per rule, in PlacementRule order, onto `out`.
void AddBreaks(std::vector<RuleBreak>& out, const model::PartIndex part,
               const model::Scorer::PartBreaks& breaks, const Rules& asGiven)
{
    const Rules now = RulesOf(breaks);
    for (std::size_t r = 0; r < k_placementRuleCount; ++r) {
        if (!now.at(r)) {
            continue;
        }
        const auto rule = static_cast<PlacementRule>(r);
        RuleBreak entry{part, rule, {}, asGiven.at(r)};
        switch (rule) {
        case PlacementRule::k_Overlap:
            entry.others = IndicesOf(breaks.overlaps);
            break;
        case PlacementRule::k_Gap:
            entry.others = IndicesOf(breaks.gaps);
            break;
        case PlacementRule::k_Area:
            entry.others = breaks.areas;
            break;
        case PlacementRule::k_Keepout:
            entry.others = breaks.keepouts;
            break;
        case PlacementRule::k_OffBoard:
        case PlacementRule::k_Edge:
            break;
        }
        out.push_back(std::move(entry));
    }
}

} // namespace

PlacementWhy ExplainPlacement(const model::Board& board, const PlacementJob& job, const FixedParts& fixed,
                              const Placement& placement, const std::span<const model::PartIndex> parts)
{
    PB_PRECONDITION(placement.poses.size() == board.PartCount() &&
                        placement.sides.size() == board.PartCount(),
                    "ExplainPlacement: one pose and one side per part");
    const std::vector<core::Nm> gapsNm = PartGaps(job, board.PartCount());
    PlacementWhy why;
    std::vector<Rules> asGiven(parts.size());
    {
        const Placement start = AsPlaced(board);
        model::Scorer given(board, job.edgeRules, {}, gapsNm);
        static_cast<void>(given.ScoreCandidate(start.poses, start.sides));
        for (const std::uint32_t p : fixed.GetMovable()) {
            const Rules rules = RulesOf(given, {p});
            if (std::ranges::none_of(rules, [](const bool isBroken) { return isBroken; })) {
                continue;
            }
            ++why.asGiven.movableBreaking;
            if (rules[At(PlacementRule::k_Overlap)] || rules[At(PlacementRule::k_Gap)]) {
                ++why.asGiven.tooClose;
            }
            for (std::size_t r = 0; r < k_placementRuleCount; ++r) {
                why.asGiven.byRule.at(r) += rules.at(r) ? 1 : 0;
            }
        }
        for (std::size_t i = 0; i < parts.size(); ++i) {
            asGiven[i] = RulesOf(given, parts[i]);
        }
    }
    model::Scorer placed(board, job.edgeRules, {}, gapsNm);
    static_cast<void>(placed.ScoreCandidate(placement.poses, placement.sides));
    for (std::size_t i = 0; i < parts.size(); ++i) {
        if (!placed.IsPartLegal(parts[i])) {
            AddBreaks(why.breaks, parts[i], placed.ExplainPart(parts[i]), asGiven[i]);
        }
    }
    return why;
}

} // namespace perfboard::solvers
