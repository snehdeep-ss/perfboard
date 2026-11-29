// Score's holes (D1-T13b): drilled pads go through the board, so a courtyard over another part's hole is an
// overlap. Listing each part's holes, keeping them where their part is, and what a part meets in one grid
// query. Scorer's other questions are in Score.cpp.

#include "perfboard/core/Contracts.hpp"
#include "perfboard/model/Pose.hpp"
#include "perfboard/model/Score.hpp"

#include <algorithm>
#include <cstdint>
#include <span>
#include <vector>

namespace perfboard::model {

namespace {

// The hole is inside its part's courtyard: at least k_holeInsideMarginNm inside its box, in the part's frame.
bool IsInnerHole(const Board& board, const PartIndex part, const HoleIndex hole) noexcept
{
    const core::Nm margin = k_holeInsideMarginNm;
    const Box courtyard = board.GetLibCourtyard(part);
    const Box box = board.GetHoleLibBox(hole);
    return box.min.x >= courtyard.min.x + margin && box.min.y >= courtyard.min.y + margin &&
           box.max.x <= courtyard.max.x - margin && box.max.y <= courtyard.max.y - margin;
}

// `box` grown by `by` on every side (D1c-T4: a part's half gap).
Box Grown(const Box& box, const core::Nm by) noexcept
{
    return {{box.min.x - by, box.min.y - by}, {box.max.x + by, box.max.y + by}};
}

// Adds what two courtyards meet, each grown by half its gap (`aGrown`, `bGrown`), to `total`; a meeting
// their true boxes (`a`, `b`) don't have counts as met only through the gaps.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): each courtyard, then its grown box, for both
void AddGappedMeeting(OverlapResult& total, const Box& a, const Box& aGrown, const Box& b,
                      const Box& bGrown) noexcept
{
    const OverlapResult meeting = MeetingOf(aGrown, bGrown);
    total.areaNm2 += meeting.areaNm2;
    total.parts += meeting.parts;
    if (meeting.parts != 0 && MeetingOf(a, b).parts == 0) {
        ++total.gapParts;
    }
}

// Adds what two boxes meet (MeetingOf) to `total`.
void AddMeeting(OverlapResult& total, const Box& a, const Box& b) noexcept
{
    const OverlapResult meeting = MeetingOf(a, b);
    total.areaNm2 += meeting.areaNm2;
    total.parts += meeting.parts;
}

} // namespace

Scorer::HoleLists Scorer::ListHoles(const Board& board)
{
    const std::size_t parts = board.PartCount();
    HoleLists lists{std::vector<std::uint32_t>(parts + 1, 0U),
                    std::vector<std::uint8_t>(board.HoleCount(), 0), std::vector<std::uint8_t>(parts, 0),
                    std::vector<std::uint32_t>(parts + 1, static_cast<std::uint32_t>(parts)), 0};
    for (std::uint32_t p = 0; p < parts; ++p) {
        // The board keeps each part's holes together, in part order (BoardBuilder).
        PB_ASSERT_ALWAYS(board.GetFirstHole({p}).value == lists.first[p],
                         "Scorer: a part's holes are not in part order");
        lists.first[p + 1] = lists.first[p] + board.GetHoleCount({p});
        lists.outerFirst[p + 1] = lists.outerFirst[p];
        for (std::uint32_t h = lists.first[p]; h < lists.first[p + 1]; ++h) {
            if (IsInnerHole(board, {p}, {h})) {
                lists.hasInner[p] = 1;
            } else {
                lists.isOuter[h] = 1;
                ++lists.outerFirst[p + 1];
            }
        }
        lists.most = std::max<std::size_t>(lists.most, board.GetHoleCount({p}));
    }
    PB_ASSERT_ALWAYS(lists.first.back() == board.HoleCount(), "Scorer: holes that belong to no part");
    return lists;
}

std::vector<Box> Scorer::LibItems(const Board& board, const HoleLists& holes)
{
    std::vector<Box> boxes;
    boxes.reserve(holes.outerFirst.back());
    for (std::uint32_t p = 0; p < board.PartCount(); ++p) {
        boxes.push_back(board.GetLibCourtyard({p}));
    }
    for (std::uint32_t h = 0; h < board.HoleCount(); ++h) {
        if (holes.isOuter[h] != 0) {
            boxes.push_back(board.GetHoleLibBox({h}));
        }
    }
    return boxes;
}

std::span<const Box> Scorer::HolesAt(const PartIndex part, const SearchPose& pose,
                                     const bool isBottom) noexcept
{
    const std::uint32_t first = m_holes.first[part.value];
    const std::span<Box> holes = std::span(m_movedHoles).first(m_holes.first[part.value + 1] - first);
    m_movedHolesOf = part;
    if (holes.empty()) {
        return holes; // a part with no holes: no board call on its tries
    }
    const bool isFlipped = isBottom != m_board->IsBottom(part);
    for (std::uint32_t h = 0; h < holes.size(); ++h) {
        const Box lib = m_board->GetHoleLibBox({first + h});
        holes[h] = BoxAt(isFlipped ? FlipBox(lib) : lib, pose);
    }
    return holes;
}

std::span<const Box> Scorer::KeptHoles(const PartIndex part) const noexcept
{
    const std::uint32_t first = m_holes.first[part.value];
    return std::span<const Box>(m_holeBoxes).subspan(first, m_holes.first[part.value + 1] - first);
}

void Scorer::KeepHoles(const PartIndex part, const std::span<const Box> holes) noexcept
{
    const std::uint32_t first = m_holes.first[part.value];
    std::uint32_t item = m_holes.outerFirst[part.value];
    for (std::uint32_t h = first; h < m_holes.first[part.value + 1]; ++h) {
        m_holeBoxes[h] = holes[h - first];
        if (m_holes.isOuter[h] != 0) {
            m_boxes[item++] = m_holeBoxes[h];
        }
    }
}

OverlapResult Scorer::Meet(const PartIndex part, const Box& box, const bool isBottom,
                           const std::span<const Box> holes) noexcept
{
    const std::size_t parts = m_board->PartCount();
    const std::uint32_t ownFirst = m_holes.outerFirst[part.value];
    const std::uint32_t ownCount = m_holes.outerFirst[part.value + 1] - ownFirst;
    const bool hasInner = m_holes.hasInner[part.value] != 0;
    const core::Nm halfGap = m_halfGapsNm[part.value];
    const Box grown = Grown(box, halfGap);
    OverlapResult result;
    // A box that meets an inner hole meets its part's courtyard too, so the query finds the hole through its
    // part (on the same side the courtyards' overlap holds it already). An outer hole is an item of its own,
    // met on either side, and each of the part's own outer holes takes a query of its own. With gaps the
    // query looks as far past the box as any two half gaps reach.
    m_grid.ForEachNear(Grown(box, halfGap + m_maxHalfGapNm), [&](const std::uint32_t item) {
        if (item >= parts) {
            if (item - ownFirst >= ownCount) {
                AddMeeting(result, box, m_boxes[item]); // another part's outer hole
            }
            return;
        }
        if (item == part.value) {
            return;
        }
        if ((m_sides[item] != 0) == isBottom) {
            AddGappedMeeting(result, box, grown, m_boxes[item], Grown(m_boxes[item], m_halfGapsNm[item]));
            return;
        }
        // Across sides only inner holes are left to check: one flag skips the parts with none.
        if (hasInner || m_holes.hasInner[item] != 0) {
            MeetInnerHoles(result, part, box, holes, item);
        }
    });
    MeetOuterHoles(result, part, holes);
    return result;
}

void Scorer::MeetInnerHoles(OverlapResult& result, const PartIndex part, const Box& box,
                            const std::span<const Box> holes, const std::uint32_t other) const noexcept
{
    for (std::uint32_t h = m_holes.first[other]; h < m_holes.first[other + 1]; ++h) {
        if (m_holes.isOuter[h] == 0) {
            AddMeeting(result, box, m_holeBoxes[h]); // its pins come through to this side
        }
    }
    const std::uint32_t firstHole = m_holes.first[part.value];
    for (std::uint32_t h = 0; h < holes.size(); ++h) {
        if (m_holes.isOuter[firstHole + h] == 0) {
            AddMeeting(result, holes[h], m_boxes[other]); // and ours to that one
        }
    }
}

void Scorer::MeetOuterHoles(OverlapResult& result, const PartIndex part,
                            const std::span<const Box> holes) noexcept
{
    const std::size_t parts = m_board->PartCount();
    const std::uint32_t firstHole = m_holes.first[part.value];
    for (std::uint32_t h = 0; h < holes.size(); ++h) {
        if (m_holes.isOuter[firstHole + h] == 0) {
            continue;
        }
        m_grid.ForEachNear(holes[h], [&](const std::uint32_t item) {
            if (item < parts && item != part.value) {
                AddMeeting(result, holes[h], m_boxes[item]);
            }
        });
    }
}

} // namespace perfboard::model
