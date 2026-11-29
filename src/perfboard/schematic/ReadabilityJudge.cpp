// The judge of the readability score (Readability.hpp; the rule is T2.2's "the bar, or the engineer's own").

#include "perfboard/schematic/Readability.hpp"

#include <format>

namespace perfboard::schematic {

namespace {

constexpr std::int64_t k_barScale = 10'000; // the bar is in ten-thousandths

struct Ratio
{
    std::int64_t top = 0;
    std::int64_t bottom = 0; // 0: the number has no value
};

// R1 to R5 as top / bottom; R4 has no value without groups.
Ratio RatioOf(const ReadabilityCounts& counts, const std::size_t index) noexcept
{
    switch (index) {
    case 0:
        return {counts.labels, counts.signalNets};
    case 1:
        return {counts.crossings, counts.signalNets};
    case 2:
        return {counts.pieceWire, counts.halfPerimeter};
    case 3:
        return counts.hasGroups ? Ratio{counts.smallInGroup, counts.smallWithGroup} : Ratio{};
    default:
        return {counts.wiredSignalPins, counts.signalPins};
    }
}

bool IsHigherBetter(const std::size_t index) noexcept
{
    return index >= 3;
}

// a.top / a.bottom is at least as good as b.top / b.bottom, by cross-multiplying (both bottoms above 0).
bool IsNoWorse(const Ratio a, const Ratio b, const bool isHigherBetter) noexcept
{
    const std::int64_t left = a.top * b.bottom;
    const std::int64_t right = b.top * a.bottom;
    return isHigherBetter ? left >= right : left <= right;
}

} // namespace

std::string_view ToString(const Verdict verdict) noexcept
{
    switch (verdict) {
    case Verdict::k_MeetsBar:
        return "meets_bar";
    case Verdict::k_NoWorseThanEngineer:
        return "no_worse_than_engineer";
    case Verdict::k_Misses:
        return "misses";
    case Verdict::k_NotJudged:
        break;
    }
    return "not_judged";
}

std::array<Verdict, k_scoreCount> JudgeBar(const ReadabilityCounts& ours,
                                           const std::optional<ReadabilityCounts>& engineerOwn)
{
    std::array<Verdict, k_scoreCount> verdicts{};
    for (std::size_t index = 0; index < k_scoreCount; ++index) {
        const Ratio mine = RatioOf(ours, index);
        const bool isHigherBetter = IsHigherBetter(index);
        if (mine.bottom == 0) {
            const bool isWiringMissed = index == 2 && ours.hasNetToWire;
            verdicts.at(index) = isWiringMissed ? Verdict::k_Misses : Verdict::k_NotJudged;
            continue;
        }
        const Ratio bar{k_readabilityBar.at(index), k_barScale};
        if (IsNoWorse(mine, bar, isHigherBetter)) {
            verdicts.at(index) = Verdict::k_MeetsBar;
            continue;
        }
        const Ratio theirs = engineerOwn ? RatioOf(*engineerOwn, index) : Ratio{};
        const bool isNoWorse = theirs.bottom != 0 && IsNoWorse(mine, theirs, isHigherBetter);
        verdicts.at(index) = isNoWorse ? Verdict::k_NoWorseThanEngineer : Verdict::k_Misses;
    }
    return verdicts;
}

std::array<Verdict, k_scoreCount> RefusedVerdicts() noexcept
{
    std::array<Verdict, k_scoreCount> verdicts{};
    verdicts.fill(Verdict::k_Misses);
    return verdicts;
}

SecondHalfVerdict JudgeSecondHalf(const std::vector<DesignVerdicts>& designs)
{
    SecondHalfVerdict result;
    for (const DesignVerdicts& design : designs) {
        const std::array<Verdict, k_scoreCount> verdicts =
            design.isRefused ? RefusedVerdicts() : design.verdicts;
        for (std::size_t index = 0; index < k_scoreCount; ++index) {
            ++result.pairs;
            const Verdict verdict = verdicts.at(index);
            if (verdict == Verdict::k_NotJudged) {
                result.notJudged.push_back(std::format("{} R{}", design.design, index + 1));
                continue;
            }
            ++result.judged;
            result.passes += verdict == Verdict::k_Misses ? 0 : 1;
        }
    }
    result.isShareMet = result.judged > 0 && result.passes * 100 >= k_secondHalfSharePercent * result.judged;
    result.isJudgedCountMet = result.judged >= k_secondHalfMinJudged;
    return result;
}

std::optional<double> ScoreValue(const ReadabilityCounts& counts, const std::size_t index)
{
    const Ratio ratio = RatioOf(counts, index);
    if (ratio.bottom == 0) {
        return std::nullopt;
    }
    return static_cast<double>(ratio.top) / static_cast<double>(ratio.bottom); // printed only, never compared
}

} // namespace perfboard::schematic
