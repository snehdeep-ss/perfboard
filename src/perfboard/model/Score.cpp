#include "perfboard/model/Score.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/model/Pose.hpp"
#include "perfboard/model/Wirelength.hpp"

#include <algorithm>
#include <optional>
#include <string_view>

namespace perfboard::model {

namespace {

constexpr double k_nmPerMm = 1e6;

// The median of the parts' largest courtyard side: the grid's cell size (M4-T3 spike).
core::Nm MedianPartSize(const Board& board)
{
    std::vector<std::int64_t> sizes;
    sizes.reserve(board.PartCount());
    for (std::uint32_t p = 0; p < board.PartCount(); ++p) {
        const Box box = board.GetLibCourtyard({p});
        sizes.push_back(std::max((box.max.x - box.min.x).GetValue(), (box.max.y - box.min.y).GetValue()));
    }
    if (sizes.empty()) {
        return core::Nm(1);
    }
    const auto middle = sizes.begin() + static_cast<std::ptrdiff_t>(sizes.size() / 2);
    std::ranges::nth_element(sizes, middle);
    return core::Nm(std::max<std::int64_t>(*middle, 1));
}

Box Join(const Box& a, const Box& b) noexcept
{
    return {{std::min(a.min.x, b.min.x), std::min(a.min.y, b.min.y)},
            {std::max(a.max.x, b.max.x), std::max(a.max.y, b.max.y)}};
}

// A part's courtyard box joined with its holes' boxes, in its own frame (D1-T13b).
Box LibReach(const Board& board, const PartIndex part)
{
    Box reach = board.GetLibCourtyard(part);
    const std::uint32_t first = board.GetFirstHole(part).value;
    for (std::uint32_t h = first; h < first + board.GetHoleCount(part); ++h) {
        reach = Join(reach, board.GetHoleLibBox({h}));
    }
    return reach;
}

// The outline's box joined with every part's reach as placed: parts waiting off the board (a heap left of
// it, as KiCad leaves new parts) get cells of their own instead of crowding the edge cells.
Box GridArea(const Board& board)
{
    std::optional<Box> area = board.GetOutlineBox();
    for (std::uint32_t p = 0; p < board.PartCount(); ++p) {
        const Box box = BoxAt(LibReach(board, {p}), board.GetPose({p}));
        area = area ? Join(*area, box) : box;
    }
    return area.value_or(Box{});
}

bool IsWithin(const Box& inner, const Box& outer) noexcept
{
    return inner.min.x >= outer.min.x && inner.min.y >= outer.min.y && inner.max.x <= outer.max.x &&
           inner.max.y <= outer.max.y;
}

bool AreTouching(const Box& a, const Box& b) noexcept
{
    return a.min.x <= b.max.x && b.min.x <= a.max.x && a.min.y <= b.max.y && b.min.y <= a.max.y;
}

bool HasLayer(const RuleArea& area, const std::string_view layer)
{
    return std::ranges::find(area.layers, layer) != area.layers.end();
}

} // namespace

double Combine(const ScoreTerms& terms, const ScoreWeights& weights) noexcept
{
    return weights.perHpwlMm * (static_cast<double>(terms.hpwlNm) / k_nmPerMm) +
           weights.perOverlapMm2 * (static_cast<double>(terms.overlapNm2) / (k_nmPerMm * k_nmPerMm)) +
           weights.perPartOutside * static_cast<double>(terms.partsOutside) +
           weights.perAreaViolation * static_cast<double>(terms.areaViolations) +
           weights.perKeepoutViolation * static_cast<double>(terms.keepoutViolations) +
           weights.perEdgeMm * (static_cast<double>(terms.edgeDistanceNm) / k_nmPerMm) +
           weights.perEdgeViolation * static_cast<double>(terms.edgeViolations) +
           weights.perPairMm * (static_cast<double>(terms.pairDistanceNm) / k_nmPerMm);
}

ScoreTerms Minus(const ScoreTerms& a, const ScoreTerms& b) noexcept
{
    return {a.hpwlNm - b.hpwlNm,
            a.overlapNm2 - b.overlapNm2,
            a.overlapPairs - b.overlapPairs,
            a.partsOutside - b.partsOutside,
            a.areaViolations - b.areaViolations,
            a.keepoutViolations - b.keepoutViolations,
            a.edgeDistanceNm - b.edgeDistanceNm,
            a.edgeViolations - b.edgeViolations,
            a.pairDistanceNm - b.pairDistanceNm,
            a.gapPairs - b.gapPairs};
}

ScoreTerms Plus(const ScoreTerms& a, const ScoreTerms& b) noexcept
{
    return {a.hpwlNm + b.hpwlNm,
            a.overlapNm2 + b.overlapNm2,
            a.overlapPairs + b.overlapPairs,
            a.partsOutside + b.partsOutside,
            a.areaViolations + b.areaViolations,
            a.keepoutViolations + b.keepoutViolations,
            a.edgeDistanceNm + b.edgeDistanceNm,
            a.edgeViolations + b.edgeViolations,
            a.pairDistanceNm + b.pairDistanceNm,
            a.gapPairs + b.gapPairs};
}

Scorer::Scorer(const Board& board, const std::span<const EdgeRule> edgeRules,
               const std::span<const PadPair> padPairs, const std::span<const core::Nm> gapsNm)
    : Scorer(board, edgeRules, padPairs, gapsNm, MedianPartSize(board))
{
}

Scorer::Scorer(const Board& board, const std::span<const EdgeRule> edgeRules,
               const std::span<const PadPair> padPairs, const std::span<const core::Nm> gapsNm,
               const core::Nm cellNm)
    : m_board(&board), m_pads(board.PadCount()), m_holes(ListHoles(board)), m_holeBoxes(board.HoleCount()),
      m_movedHoles(m_holes.most), m_boxes(m_holes.outerFirst.back()), m_sides(board.PartCount()),
      m_halfGapsNm(board.PartCount(), core::Nm{0}), m_counts(board.PartCount()),
      m_grid(GridArea(board), cellNm, LibItems(board, m_holes)), m_outline(board.GetOutlineRings(), cellNm),
      m_areaFirst(board.PartCount() + 1, 0U), m_edgeRules(edgeRules.begin(), edgeRules.end()),
      m_edgeRuleOf(board.PartCount(), -1), m_padPairs(padPairs.begin(), padPairs.end()),
      m_pairFirst(board.PartCount() + 1, 0U)
{
    IndexPadPairs();
    KeepGaps(gapsNm);
    PB_ASSERT_ALWAYS(m_edgeRules.empty() || board.GetOutlineBox().has_value(),
                     "Scorer: edge rules need a board with an outline");
    for (std::size_t r = 0; r < m_edgeRules.size(); ++r) {
        const EdgeRule& rule = m_edgeRules[r];
        PB_ASSERT_ALWAYS(rule.part.value < board.PartCount() && m_edgeRuleOf[rule.part.value] < 0,
                         "Scorer: an edge rule names no part, or a part with another rule");
        PB_ASSERT_ALWAYS(!rule.along || (*rule.along >= 0.0 && *rule.along <= 1.0),
                         "Scorer: an edge rule's place along the side is not between 0 and 1");
        PB_ASSERT_ALWAYS(rule.overhangNm.GetValue() >= 0, "Scorer: an edge rule's overhang is negative");
        m_edgeRuleOf[rule.part.value] = static_cast<std::int32_t>(r);
    }
    const std::vector<RuleArea>& areas = board.GetDesignConst().ruleAreas;
    m_areaTests.resize(areas.size());
    for (std::uint32_t a = 0; a < areas.size(); ++a) {
        const RuleArea& area = areas[a];
        if (area.isPlacementArea && area.arePartsKnown && !area.parts.empty() && area.outlines.size() == 1 &&
            area.outlines[0].size() >= 3) {
            m_areaTests[a].emplace(areas[a].outlines, cellNm);
        }
    }
    const auto forPlacementAreas = [&areas](const auto& visit) {
        for (std::uint32_t a = 0; a < areas.size(); ++a) {
            if (areas[a].isPlacementArea && areas[a].arePartsKnown) {
                for (const std::uint32_t part : areas[a].parts) {
                    visit(part, a);
                }
            }
        }
    };
    forPlacementAreas([this](const std::uint32_t part, std::uint32_t) { ++m_areaFirst[part + 1]; });
    for (std::size_t p = 0; p < board.PartCount(); ++p) {
        m_areaFirst[p + 1] += m_areaFirst[p];
    }
    m_areas.resize(m_areaFirst.back());
    std::vector<std::uint32_t> next(m_areaFirst.begin(), m_areaFirst.end() - 1);
    forPlacementAreas([&](const std::uint32_t part, const std::uint32_t a) { m_areas[next[part]++] = a; });
    for (std::uint32_t a = 0; a < areas.size(); ++a) {
        const Keepout keepout{a, HasLayer(areas[a], "F.Cu"), HasLayer(areas[a], "B.Cu"), areas[a].box};
        if (areas[a].noFootprints && (keepout.isOnTop || keepout.isOnBottom)) {
            m_keepouts.push_back(keepout);
        }
    }

    std::vector<SearchPose> poses;
    std::vector<std::uint8_t> sides;
    poses.reserve(board.PartCount());
    sides.reserve(board.PartCount());
    for (std::uint32_t p = 0; p < board.PartCount(); ++p) {
        poses.push_back(board.GetPose({p}));
        sides.push_back(board.IsBottom({p}) ? 1 : 0);
    }
    static_cast<void>(ScoreCandidate(poses, sides));
}

std::size_t Scorer::GetBytes() const noexcept
{
    return sizeof(Scorer) + m_pads.capacity() * sizeof(Point) + m_boxes.capacity() * sizeof(Box) +
           m_sides.capacity() + m_halfGapsNm.capacity() * sizeof(core::Nm) +
           m_counts.capacity() * sizeof(RuleCounts) +
           (m_holes.first.capacity() + m_holes.outerFirst.capacity()) * sizeof(std::uint32_t) +
           m_holes.isOuter.capacity() + m_holes.hasInner.capacity() +
           (m_holeBoxes.capacity() + m_movedHoles.capacity()) * sizeof(Box) + m_grid.GetBytes() +
           m_outline.GetBytes() + (m_areaFirst.capacity() + m_areas.capacity()) * sizeof(std::uint32_t) +
           m_keepouts.capacity() * sizeof(Keepout) + AreaTestBytes() +
           m_edgeRules.capacity() * sizeof(EdgeRule) + m_edgeRuleOf.capacity() * sizeof(std::int32_t) +
           m_padPairs.capacity() * sizeof(PadPair) +
           (m_pairFirst.capacity() + m_partPairs.capacity()) * sizeof(std::uint32_t);
}

void Scorer::KeepGaps(const std::span<const core::Nm> gapsNm)
{
    PB_ASSERT_ALWAYS(gapsNm.empty() || gapsNm.size() == m_board->PartCount(),
                     "Scorer: one gap per part, or none");
    for (std::size_t p = 0; p < gapsNm.size(); ++p) {
        PB_ASSERT_ALWAYS(gapsNm[p].GetValue() >= 0, "Scorer: a negative gap");
        m_halfGapsNm[p] = core::Nm{gapsNm[p].GetValue() / 2};
        m_maxHalfGapNm = std::max(m_maxHalfGapNm, m_halfGapsNm[p]);
    }
}

void Scorer::IndexPadPairs()
{
    const Board& board = *m_board;
    const auto forEachPart = [&board](const PadPair& pair, const auto& visit) {
        const std::uint32_t a = board.GetPart(pair.a).value;
        const std::uint32_t b = board.GetPart(pair.b).value;
        visit(a);
        if (b != a) {
            visit(b);
        }
    };
    for (const PadPair& pair : m_padPairs) {
        PB_ASSERT_ALWAYS(pair.a.value < board.PadCount() && pair.b.value < board.PadCount(),
                         "Scorer: a pad pair names a pad the board doesn't have");
        forEachPart(pair, [this](const std::uint32_t part) { ++m_pairFirst[part + 1]; });
    }
    for (std::size_t p = 0; p < board.PartCount(); ++p) {
        m_pairFirst[p + 1] += m_pairFirst[p];
    }
    m_partPairs.resize(m_pairFirst.back());
    std::vector<std::uint32_t> next(m_pairFirst.begin(), m_pairFirst.end() - 1);
    for (std::uint32_t i = 0; i < m_padPairs.size(); ++i) {
        forEachPart(m_padPairs[i], [&](const std::uint32_t part) { m_partPairs[next[part]++] = i; });
    }
}

std::size_t Scorer::AreaTestBytes() const noexcept
{
    std::size_t bytes = m_areaTests.capacity() * sizeof(std::optional<OutlineTest>);
    for (const std::optional<OutlineTest>& test : m_areaTests) {
        bytes += test ? test->GetBytes() : 0;
    }
    return bytes;
}

Box Scorer::CourtyardAt(const PartIndex part, const SearchPose& pose, const bool isBottom) const noexcept
{
    const Box lib = m_board->GetLibCourtyard(part);
    return BoxAt(isBottom != m_board->IsBottom(part) ? FlipBox(lib) : lib, pose);
}

// ListRuleAreas (below, L1-P2) copies this function's area and keepout tests to name the areas: change both
// together.
Scorer::RuleCounts Scorer::CountRules(const PartIndex part, const Box& box,
                                      const bool isBottom) const noexcept
{
    const std::vector<RuleArea>& areas = m_board->GetDesignConst().ruleAreas;
    RuleCounts counts;
    if (const EdgeRule* rule = FindEdgeRulePtrConst(part)) {
        const EdgeStand stand = StandOf(*rule, box);
        counts.outside = m_outline.IsBoxInside(stand.cut) ? 0 : 1;
        counts.edgeDistanceNm = stand.distanceNm;
        counts.edgeMisses = stand.distanceNm > 0 ? 1 : 0;
    } else {
        counts.outside = m_outline.IsBoxInside(box) ? 0 : 1;
    }
    for (std::uint32_t k = m_areaFirst[part.value]; k < m_areaFirst[part.value + 1]; ++k) {
        const RuleArea& area = areas[m_areas[k]];
        const std::optional<OutlineTest>& test = m_areaTests[m_areas[k]];
        const bool isInside =
            test ? test->IsBoxInside(box) : IsWithin(box, area.box) && IsBoxInside(area, box);
        counts.areas += isInside ? 0 : 1;
    }
    for (const Keepout& keepout : m_keepouts) {
        if ((isBottom ? keepout.isOnBottom : keepout.isOnTop) && AreTouching(box, keepout.box) &&
            Touches(areas[keepout.area], box)) {
            ++counts.keepouts;
        }
    }
    return counts;
}

void Scorer::ListRuleAreas(const PartIndex part, PartBreaks& breaks) const
{
    const std::vector<RuleArea>& areas = m_board->GetDesignConst().ruleAreas;
    const Box& box = m_boxes[part.value];
    const bool isBottom = m_sides[part.value] != 0;
    for (std::uint32_t k = m_areaFirst[part.value]; k < m_areaFirst[part.value + 1]; ++k) {
        const RuleArea& area = areas[m_areas[k]];
        const std::optional<OutlineTest>& test = m_areaTests[m_areas[k]];
        if (!(test ? test->IsBoxInside(box) : IsWithin(box, area.box) && IsBoxInside(area, box))) {
            breaks.areas.push_back(m_areas[k]);
        }
    }
    for (const Keepout& keepout : m_keepouts) {
        if ((isBottom ? keepout.isOnBottom : keepout.isOnTop) && AreTouching(box, keepout.box) &&
            Touches(areas[keepout.area], box)) {
            breaks.keepouts.push_back(keepout.area);
        }
    }
}

bool Scorer::IsPartLegal(const PartIndex part) noexcept
{
    const RuleCounts& counts = m_counts[part.value];
    if (counts.outside != 0 || counts.areas != 0 || counts.keepouts != 0 || counts.edgeMisses != 0) {
        return false;
    }
    return Meet(part, m_boxes[part.value], m_sides[part.value] != 0, KeptHoles(part)).parts == 0;
}

Scorer::MovePreview Scorer::PreviewMove(const PartIndex part, const SearchPose& pose,
                                        const bool isBottom) noexcept
{
    m_lastMove = WorkOut(part, {pose.anchor, NormalizeDdeg(pose.angle)}, isBottom);
    m_hasLastMove = true;
    const RuleCounts& counts = m_lastMove.counts;
    const bool isLegal = counts.outside == 0 && counts.areas == 0 && counts.keepouts == 0 &&
                         counts.edgeMisses == 0 && m_lastMove.overlapPairsAfter == 0;
    return {m_lastMove.change, isLegal};
}

Scorer::Move Scorer::WorkOut(const PartIndex part, const SearchPose& pose, const bool isBottom) noexcept
{
    const Box before = m_boxes[part.value];
    const Box after = CourtyardAt(part, pose, isBottom);
    const bool wasBottom = m_sides[part.value] != 0;
    const OverlapResult overlapBefore = Meet(part, before, wasBottom, KeptHoles(part));
    const OverlapResult overlapAfter = Meet(part, after, isBottom, HolesAt(part, pose, isBottom));
    const RuleCounts& old = m_counts[part.value];
    const RuleCounts counts = CountRules(part, after, isBottom);
    return {part,
            pose,
            isBottom,
            {HpwlChange(*m_board, m_pads, part, pose, isBottom).GetValue(),
             overlapAfter.areaNm2 - overlapBefore.areaNm2, overlapAfter.parts - overlapBefore.parts,
             counts.outside - old.outside, counts.areas - old.areas, counts.keepouts - old.keepouts,
             counts.edgeDistanceNm - old.edgeDistanceNm, counts.edgeMisses - old.edgeMisses,
             PairChange(part, pose, isBottom), overlapAfter.gapParts - overlapBefore.gapParts},
            after,
            counts,
            overlapAfter.parts};
}

void Scorer::PlacePads(const PartIndex part, const SearchPose& pose, const bool isBottom) noexcept
{
    const Board& board = *m_board;
    const bool isFlipped = isBottom != board.IsBottom(part);
    const std::uint32_t first = board.GetFirstPad(part).value;
    for (std::uint32_t pad = first; pad < first + board.GetPadCount(part); ++pad) {
        m_pads[pad] = PadAt({pad}, pose, isFlipped);
    }
}

Point Scorer::PadAt(const PadIndex pad, const SearchPose& pose, const bool isFlipped) const noexcept
{
    const Point lib = m_board->GetLibPosition(pad);
    return ApplySearch(isFlipped ? FlipLib(lib) : lib, pose);
}

std::int64_t Scorer::PairChange(const PartIndex part, const SearchPose& pose,
                                const bool isBottom) const noexcept
{
    const bool isFlipped = isBottom != m_board->IsBottom(part);
    const auto at = [&](const PadIndex pad) {
        return m_board->GetPart(pad) == part ? PadAt(pad, pose, isFlipped) : m_pads[pad.value];
    };
    std::int64_t change = 0;
    for (std::uint32_t i = m_pairFirst[part.value]; i < m_pairFirst[part.value + 1]; ++i) {
        const PadPair& pair = m_padPairs[m_partPairs[i]];
        change += RoundedDistance(at(pair.a), at(pair.b)).GetValue() -
                  RoundedDistance(m_pads[pair.a.value], m_pads[pair.b.value]).GetValue();
    }
    return change;
}

ScoreTerms Scorer::MoveChange(const PartIndex part, const SearchPose& pose, const bool isBottom) noexcept
{
    m_lastMove = WorkOut(part, {pose.anchor, NormalizeDdeg(pose.angle)}, isBottom);
    m_hasLastMove = true;
    return m_lastMove.change;
}

ScoreTerms Scorer::ApplyMove(const PartIndex part, const SearchPose& pose, const bool isBottom) noexcept
{
    const SearchPose folded{pose.anchor, NormalizeDdeg(pose.angle)};
    const bool isLast = m_hasLastMove && m_lastMove.part == part && m_lastMove.pose == folded &&
                        m_lastMove.isBottom == isBottom;
    const Move move = isLast ? m_lastMove : WorkOut(part, folded, isBottom);
    m_hasLastMove = false;
    PlacePads(part, folded, isBottom);
    m_boxes[part.value] = move.box;
    m_sides[part.value] = isBottom ? 1 : 0;
    m_counts[part.value] = move.counts;
    // WorkOut left the move's holes in m_movedHoles (the last WorkOut, if isLast: none runs between).
    PB_INVARIANT(m_movedHolesOf == part, "Scorer::ApplyMove: the moved holes are another part's");
    KeepHoles(part, std::span<const Box>(m_movedHoles).first(KeptHoles(part).size()));
    m_grid.Move(part.value, m_boxes);
    for (std::uint32_t item = m_holes.outerFirst[part.value]; item < m_holes.outerFirst[part.value + 1];
         ++item) {
        m_grid.Move(item, m_boxes);
    }
    m_terms = Plus(m_terms, move.change);
    return move.change;
}

ScoreTerms Scorer::ScoreCandidate(const std::span<const SearchPose> poses,
                                  const std::span<const std::uint8_t> sides) noexcept
{
    PB_PRECONDITION(poses.size() == m_board->PartCount() && sides.size() == m_board->PartCount(),
                    "Scorer::ScoreCandidate: one pose and one side per part");
    m_hasLastMove = false;
    const Board& board = *m_board;
    ScoreTerms terms;
    for (std::uint32_t p = 0; p < board.PartCount(); ++p) {
        const PartIndex part{p};
        const bool isBottom = sides[p] != 0;
        const SearchPose pose{poses[p].anchor, NormalizeDdeg(poses[p].angle)};
        PlacePads(part, pose, isBottom);
        m_boxes[p] = CourtyardAt(part, pose, isBottom);
        m_sides[p] = isBottom ? 1 : 0;
        m_counts[p] = CountRules(part, m_boxes[p], isBottom);
        KeepHoles(part, HolesAt(part, pose, isBottom));
        terms.partsOutside += m_counts[p].outside;
        terms.areaViolations += m_counts[p].areas;
        terms.keepoutViolations += m_counts[p].keepouts;
        terms.edgeDistanceNm += m_counts[p].edgeDistanceNm;
        terms.edgeViolations += m_counts[p].edgeMisses;
    }
    m_grid.Build(m_boxes);
    for (std::uint32_t p = 0; p < board.PartCount(); ++p) {
        const OverlapResult overlap = Meet({p}, m_boxes[p], m_sides[p] != 0, KeptHoles({p}));
        terms.overlapNm2 += overlap.areaNm2;
        terms.overlapPairs += overlap.parts;
        terms.gapPairs += overlap.gapParts;
    }
    // Every pair was met from both ends: two courtyards from each part, a courtyard and a hole from the
    // courtyard's part and from the hole's.
    terms.overlapNm2 /= 2;
    terms.overlapPairs /= 2;
    terms.gapPairs /= 2;
    terms.hpwlNm = TotalHpwl(board, m_pads).GetValue();
    for (const PadPair& pair : m_padPairs) {
        terms.pairDistanceNm += RoundedDistance(m_pads[pair.a.value], m_pads[pair.b.value]).GetValue();
    }
    m_terms = terms;
    return terms;
}

} // namespace perfboard::model
