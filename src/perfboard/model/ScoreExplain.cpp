// Score's "why" (L1-P2): which rules a part breaks as kept, and against which other part or rule area, for
// the placement's report. The search never calls it: it allocates its answer (not Zone A). It makes the same
// tests as IsPartLegal, Meet's (ScoreHoles.cpp) and CountRules' (Score.cpp, ListRuleAreas), one for one, so
// its answer is empty exactly when IsPartLegal is true (a debug check below, and ScoreExplainTest).

#include "perfboard/core/Contracts.hpp"
#include "perfboard/model/Score.hpp"

#include <algorithm>
#include <cstdint>
#include <iterator>
#include <span>
#include <utility>
#include <vector>

namespace perfboard::model {

namespace {

// `box` grown by `by` on every side (a part's half gap), as Meet grows it.
Box Grown(const Box& box, const core::Nm by) noexcept
{
    return {{box.min.x - by, box.min.y - by}, {box.max.x + by, box.max.y + by}};
}

// Two boxes meet (overlap or touch), as Meet counts a meeting.
bool Meets(const Box& a, const Box& b) noexcept
{
    return MeetingOf(a, b).parts != 0;
}

// One meeting for real of `a` (the part's) and `b` (`other`'s), as Meet's AddMeeting counts it: 1 and `other`
// listed as an overlap if they meet, else 0.
[[nodiscard]] std::int64_t MeetForReal(const PartIndex other, const Box& a, const Box& b,
                                       Scorer::PartBreaks& breaks)
{
    if (!Meets(a, b)) {
        return 0;
    }
    breaks.overlaps.push_back(other);
    return 1;
}

void SortUnique(std::vector<PartIndex>& parts)
{
    std::ranges::sort(parts, {}, &PartIndex::value);
    parts.erase(std::ranges::unique(parts).begin(), parts.end());
}

} // namespace

PartIndex Scorer::OwnerOfOuterHole(const std::uint32_t item) const noexcept
{
    // outerFirst holds each part's first outer-hole item, ascending (its own outer holes are the items up to
    // the next part's first): the owner is the last part whose first is at most `item`.
    const auto after = std::ranges::upper_bound(m_holes.outerFirst, item);
    return {static_cast<std::uint32_t>(std::distance(m_holes.outerFirst.begin(), after) - 1)};
}

std::int64_t Scorer::ListMeetings(const PartIndex part, PartBreaks& breaks)
{
    // As Meet: one query for the box (as far as two half gaps reach), then one per outer hole of its own.
    std::int64_t meetings = 0;
    const Box query = Grown(m_boxes[part.value], m_halfGapsNm[part.value] + m_maxHalfGapNm);
    m_grid.ForEachNear(query,
                       [&](const std::uint32_t item) { meetings += ListMeetingWith(part, item, breaks); });
    return meetings + ListOuterHoleMeetings(part, breaks);
}

std::int64_t Scorer::ListMeetingWith(const PartIndex part, const std::uint32_t item, PartBreaks& breaks) const
{
    const Box& box = m_boxes[part.value];
    if (item >= m_board->PartCount()) { // an outer hole: met unless it is one of the part's own
        const std::uint32_t ownFirst = m_holes.outerFirst[part.value];
        const bool isOwn = item - ownFirst < m_holes.outerFirst[part.value + 1] - ownFirst;
        return isOwn ? 0 : MeetForReal(OwnerOfOuterHole(item), box, m_boxes[item], breaks);
    }
    if (item == part.value) {
        return 0;
    }
    if ((m_sides[item] != 0) == (m_sides[part.value] != 0)) { // courtyards on one side, with their gaps
        if (!Meets(Grown(box, m_halfGapsNm[part.value]), Grown(m_boxes[item], m_halfGapsNm[item]))) {
            return 0;
        }
        (Meets(box, m_boxes[item]) ? breaks.overlaps : breaks.gaps).push_back({item});
        return 1;
    }
    if (m_holes.hasInner[part.value] == 0 && m_holes.hasInner[item] == 0) {
        return 0; // across sides only inner holes are left to check
    }
    return ListInnerHoleMeetings(part, item, breaks);
}

std::int64_t Scorer::ListInnerHoleMeetings(const PartIndex part, const std::uint32_t other,
                                           PartBreaks& breaks) const
{
    std::int64_t meetings = 0;
    for (std::uint32_t h = m_holes.first[other]; h < m_holes.first[other + 1]; ++h) {
        if (m_holes.isOuter[h] == 0) { // its pins come through to this side
            meetings += MeetForReal({other}, m_boxes[part.value], m_holeBoxes[h], breaks);
        }
    }
    const std::span<const Box> holes = KeptHoles(part);
    const std::uint32_t firstHole = m_holes.first[part.value];
    for (std::uint32_t h = 0; h < holes.size(); ++h) {
        if (m_holes.isOuter[firstHole + h] == 0) { // and ours to that one
            meetings += MeetForReal({other}, holes[h], m_boxes[other], breaks);
        }
    }
    return meetings;
}

std::int64_t Scorer::ListOuterHoleMeetings(const PartIndex part, PartBreaks& breaks)
{
    const std::size_t parts = m_board->PartCount();
    const std::span<const Box> holes = KeptHoles(part);
    const std::uint32_t firstHole = m_holes.first[part.value];
    std::int64_t meetings = 0;
    for (std::uint32_t h = 0; h < holes.size(); ++h) {
        if (m_holes.isOuter[firstHole + h] == 0) {
            continue;
        }
        m_grid.ForEachNear(holes[h], [&](const std::uint32_t item) {
            if (item < parts && item != part.value) {
                meetings += MeetForReal({item}, holes[h], m_boxes[item], breaks);
            }
        });
    }
    return meetings;
}

Scorer::PartBreaks Scorer::ExplainPart(const PartIndex part)
{
    PB_PRECONDITION(part.value < m_board->PartCount(), "Scorer::ExplainPart: no such part");
    PartBreaks breaks;
    const std::int64_t meetings = ListMeetings(part, breaks);
    SortUnique(breaks.overlaps);
    SortUnique(breaks.gaps);
    // A part met for real one way and only through the gaps another is met for real.
    std::vector<PartIndex> gapOnly;
    std::ranges::set_difference(breaks.gaps, breaks.overlaps, std::back_inserter(gapOnly), {},
                                &PartIndex::value, &PartIndex::value);
    breaks.gaps = std::move(gapOnly);
    const RuleCounts& counts = m_counts[part.value];
    breaks.isOutside = counts.outside != 0;
    breaks.isEdgeMissed = counts.edgeMisses != 0;
    ListRuleAreas(part, breaks);
    // The same counts as IsPartLegal's own tests (CountRules, kept in m_counts, and Meet): debug builds only;
    // never on the search's path.
    PB_INVARIANT(std::cmp_equal(breaks.areas.size(), counts.areas) &&
                     std::cmp_equal(breaks.keepouts.size(), counts.keepouts) &&
                     meetings ==
                         Meet(part, m_boxes[part.value], m_sides[part.value] != 0, KeptHoles(part)).parts,
                 "Scorer::ExplainPart: not the same tests as IsPartLegal");
    std::ranges::sort(breaks.areas);
    std::ranges::sort(breaks.keepouts);
    return breaks;
}

} // namespace perfboard::model
