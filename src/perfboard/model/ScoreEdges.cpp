// Score's edge rules (D1-T6, D1-T7): where a part stands against its edge rule, snapping it onto its edge,
// and the rule a part meets where the board places it. Scorer's other questions are in Score.cpp.

#include "perfboard/model/Score.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>
#include <utility>

namespace perfboard::model {

namespace {

// An edge's axes: along it (x for the top and bottom) and whether "out" is the bigger coordinate (right,
// bottom).
struct EdgeAxes
{
    bool isAlongX = false;
    bool isOutMax = false;
};

EdgeAxes AxesOf(const BoardEdge edge) noexcept
{
    return {edge == BoardEdge::k_Top || edge == BoardEdge::k_Bottom,
            edge == BoardEdge::k_Right || edge == BoardEdge::k_Bottom};
}

// A box's span along the edge, its outer face (the side toward the edge) and its depth across the edge.
struct EdgeSpan
{
    std::int64_t fromNm = 0;
    std::int64_t toNm = 0;
    std::int64_t faceNm = 0;
    std::int64_t depthNm = 0;
};

EdgeSpan SpanOf(const Box& box, const EdgeAxes& axes) noexcept
{
    const Point& out = axes.isOutMax ? box.max : box.min;
    return {(axes.isAlongX ? box.min.x : box.min.y).GetValue(),
            (axes.isAlongX ? box.max.x : box.max.y).GetValue(), (axes.isAlongX ? out.y : out.x).GetValue(),
            (axes.isAlongX ? box.max.y - box.min.y : box.max.x - box.min.x).GetValue()};
}

// Where the middle of a part spanning `span` may go along the edge: the part must fit within the outline's
// box along the side, so its middle lies in [side's start + half the part, side's end - half the part] (only
// the side's middle if the part is wider). With `along`, the place that far through that range (0: the part
// at the side's start, 1: at its end), within the tolerance.
std::pair<std::int64_t, std::int64_t> AlongRange(const EdgeRule& rule, const Box& board, const EdgeAxes& axes,
                                                 const EdgeSpan& span) noexcept
{
    const std::int64_t startNm = (axes.isAlongX ? board.min.x : board.min.y).GetValue();
    const std::int64_t endNm = (axes.isAlongX ? board.max.x : board.max.y).GetValue();
    const std::int64_t halfNm = (span.toNm - span.fromNm) / 2;
    std::pair<std::int64_t, std::int64_t> fit{startNm + halfNm, endNm - halfNm};
    if (fit.first > fit.second) { // wider than the board: only the middle
        fit = {(startNm + endNm) / 2, (startNm + endNm) / 2};
    }
    if (!rule.along) {
        return fit;
    }
    const std::int64_t targetNm =
        fit.first + std::llround(*rule.along * static_cast<double>(fit.second - fit.first));
    return {targetNm - k_edgeToleranceNm.GetValue(), targetNm + k_edgeToleranceNm.GetValue()};
}

// How far `valueNm` is from [first, second].
std::int64_t DistanceTo(const std::int64_t valueNm,
                        const std::pair<std::int64_t, std::int64_t>& rangeNm) noexcept
{
    if (valueNm < rangeNm.first) {
        return rangeNm.first - valueNm;
    }
    return valueNm > rangeNm.second ? valueNm - rangeNm.second : 0;
}

} // namespace

Scorer::EdgeStand Scorer::StandOf(const EdgeRule& rule, const Box& box) const noexcept
{
    const EdgeAxes axes = AxesOf(rule.edge);
    const Box board = m_board->GetOutlineBox().value_or(Box{}); // the constructor made sure there is one
    const EdgeSpan span = SpanOf(box, axes);
    const std::int64_t edgeNm = m_outline.FurthestOut(rule.edge, core::Nm(span.fromNm), core::Nm(span.toNm))
                                    .value_or(core::Nm(SpanOf(board, axes).faceNm))
                                    .GetValue();
    const std::int64_t pastNm = axes.isOutMax ? span.faceNm - edgeNm : edgeNm - span.faceNm;
    const std::int64_t overhangNm = rule.overhangNm.GetValue();
    const std::int64_t acrossNm = DistanceTo(pastNm, {-k_edgeToleranceNm.GetValue(), overhangNm});
    const std::int64_t alongNm =
        DistanceTo((span.fromNm + span.toNm) / 2, AlongRange(rule, board, axes, span));
    // The overhang off the box: its outer face moved back in by what is past the edge, up to the overhang,
    // and never the whole box (a part wholly past the edge stays off the board, whatever the overhang).
    const core::Nm cut(std::clamp<std::int64_t>(
        pastNm, 0, std::min(overhangNm, std::max<std::int64_t>(0, span.depthNm - 1))));
    Box cutBox = box;
    Point& outer = axes.isOutMax ? cutBox.max : cutBox.min;
    core::Nm& face = axes.isAlongX ? outer.y : outer.x;
    face = axes.isOutMax ? face - cut : face + cut;
    return {pastNm, acrossNm + alongNm, cutBox};
}

const EdgeRule* Scorer::FindEdgeRulePtrConst(const PartIndex part) const noexcept
{
    const std::int32_t rule = m_edgeRuleOf[part.value];
    return rule < 0 ? nullptr : &m_edgeRules[static_cast<std::size_t>(rule)];
}

SearchPose Scorer::SnapToEdge(const PartIndex part, const SearchPose& pose,
                              const bool isBottom) const noexcept
{
    const EdgeRule* rule = FindEdgeRulePtrConst(part);
    if (rule == nullptr) {
        return pose;
    }
    const EdgeAxes axes = AxesOf(rule->edge);
    const Box board = m_board->GetOutlineBox().value_or(Box{});
    const auto shifted = [&axes](const SearchPose& from, const std::int64_t alongNm,
                                 const std::int64_t acrossNm) {
        const core::Nm dx(axes.isAlongX ? alongNm : acrossNm);
        const core::Nm dy(axes.isAlongX ? acrossNm : alongNm);
        return SearchPose{{from.anchor.x + dx, from.anchor.y + dy}, from.angle};
    };
    // Along first (into the place the rule allows), then straight across onto the edge there.
    EdgeSpan span = SpanOf(CourtyardAt(part, pose, isBottom), axes);
    const std::pair<std::int64_t, std::int64_t> rangeNm = AlongRange(*rule, board, axes, span);
    const std::int64_t middleNm = (span.fromNm + span.toNm) / 2;
    // To `along` exactly when the rule gives it, else to the nearest place the part fits.
    const std::int64_t wantedNm = rule->along ? (rangeNm.first + rangeNm.second) / 2
                                              : std::clamp(middleNm, rangeNm.first, rangeNm.second);
    const SearchPose along = shifted(pose, wantedNm - middleNm, 0);
    span = SpanOf(CourtyardAt(part, along, isBottom), axes);
    const std::int64_t edgeNm = m_outline.FurthestOut(rule->edge, core::Nm(span.fromNm), core::Nm(span.toNm))
                                    .value_or(core::Nm(SpanOf(board, axes).faceNm))
                                    .GetValue();
    return shifted(along, 0, edgeNm - span.faceNm);
}

std::optional<EdgeRule> Scorer::EdgeRuleAsPlaced(const PartIndex part, const core::Nm withinNm) const noexcept
{
    const std::optional<Box> board = m_board->GetOutlineBox();
    if (!board || m_board->GetOutlineRings().empty()) {
        return std::nullopt;
    }
    const Box box = CourtyardBox(*m_board, part);
    std::optional<EdgeRule> best;
    std::int64_t bestPastNm = 0;
    for (const BoardEdge edge :
         {BoardEdge::k_Left, BoardEdge::k_Right, BoardEdge::k_Top, BoardEdge::k_Bottom}) {
        const EdgeAxes axes = AxesOf(edge);
        const EdgeSpan span = SpanOf(box, axes);
        const std::optional<core::Nm> edgeNm =
            m_outline.FurthestOut(edge, core::Nm(span.fromNm), core::Nm(span.toNm));
        if (!edgeNm) {
            continue;
        }
        const std::int64_t pastNm =
            axes.isOutMax ? span.faceNm - edgeNm->GetValue() : edgeNm->GetValue() - span.faceNm;
        if (pastNm < -withinNm.GetValue() || (best && pastNm <= bestPastNm)) {
            continue;
        }
        EdgeRule rule{part, edge, std::nullopt, core::Nm(std::max<std::int64_t>(0, pastNm)),
                      m_board->GetPose(part).angle};
        const std::pair<std::int64_t, std::int64_t> fit = AlongRange(rule, *board, axes, span);
        const std::int64_t middleNm = (span.fromNm + span.toNm) / 2;
        rule.along = fit.first == fit.second ? 0.5
                                             : std::clamp(static_cast<double>(middleNm - fit.first) /
                                                              static_cast<double>(fit.second - fit.first),
                                                          0.0, 1.0);
        best = rule;
        bestPastNm = pastNm;
    }
    return best;
}

} // namespace perfboard::model
