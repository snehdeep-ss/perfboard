#include "perfboard/kernel/PictureMarks.hpp"

#include "perfboard/analysis/Decoupling.hpp"
#include "perfboard/analysis/NetRoles.hpp"
#include "perfboard/model/Pose.hpp"
#include "perfboard/model/Wirelength.hpp"
#include "perfboard/solvers/FixedParts.hpp"
#include "perfboard/solvers/PlacementJob.hpp"

#include <algorithm>
#include <array>
#include <utility>

namespace perfboard::kernel {

namespace {

using Violation = kicad::BoardInspector::DrcViolation;

kicad::RenderPoint ToRenderPoint(const model::Point& point)
{
    return {point.x.GetValue(), point.y.GetValue()};
}

kicad::LineColour ColourFor(const core::Nm length)
{
    if (length <= k_decouplingNearNm) {
        return kicad::LineColour::k_Green;
    }
    return length <= analysis::k_farNm ? kicad::LineColour::k_Amber : kicad::LineColour::k_Red;
}

} // namespace

void AddFindingMarks(const kicad::BoardInspector::DrcResult& drc, kicad::RenderMarks& marks,
                     PictureCounts& counts)
{
    counts.drcFailure = drc.failure;
    counts.drcErrors = drc.errors;
    std::vector<const Violation*> errors;
    for (const Violation& violation : drc.violations) {
        // An excluded one isn't counted: the board's project excludes it (M5-T5); nor is a part whose
        // footprint library can't be used (M5-T6: not checked, not a finding).
        if (!violation.isError || violation.isExcluded || !violation.uncheckedLibrary.empty()) {
            continue;
        }
        if (std::ranges::find(drc.cappedTypes, violation.type) != drc.cappedTypes.end()) {
            if (std::ranges::find(counts.unmarkedTypes, violation.type) == counts.unmarkedTypes.end()) {
                counts.unmarkedTypes.push_back(violation.type);
            }
            continue;
        }
        errors.push_back(&violation);
    }
    std::ranges::sort(counts.unmarkedTypes);
    // The one order of findings (kicad::IsDrcOrderBefore): it never depends on KiCad's threads.
    std::ranges::sort(errors,
                      [](const Violation* a, const Violation* b) { return kicad::IsDrcOrderBefore(*a, *b); });
    for (const Violation* error : errors) {
        marks.findings.push_back({{error->xNm, error->yNm}, error->type});
    }
}

void AddDecouplingMarks(const model::Board& board, const model::Board& asOpened, kicad::RenderMarks& marks,
                        PictureCounts& counts)
{
    const std::vector<analysis::NetRoleInfo> roles = analysis::FindNetRoles(board);
    for (const analysis::DecouplingPair& pair : analysis::FindDecoupling(board, roles, &asOpened).pairs) {
        const model::Point from = board.GetBoardPosition(pair.capPower);
        const model::Point to = board.GetBoardPosition(pair.icPower);
        const kicad::LineColour colour = ColourFor(model::RoundedDistance(from, to));
        marks.lines.push_back({ToRenderPoint(from), ToRenderPoint(to), colour, pair.isGuess});
        switch (colour) {
        case kicad::LineColour::k_Green:
            ++counts.pairsGreen;
            break;
        case kicad::LineColour::k_Amber:
            ++counts.pairsAmber;
            break;
        case kicad::LineColour::k_Red:
            ++counts.pairsRed;
            break;
        }
    }
}

void AddFixedPartMarks(const model::Board& board, kicad::RenderMarks& marks, PictureCounts& counts)
{
    const solvers::FixedParts fixed(board, solvers::PlacementJob{});
    for (std::uint32_t index = 0; index < board.PartCount(); ++index) {
        const model::PartIndex part{index};
        if (!fixed.IsFixed(part)) {
            continue;
        }
        const model::Box box = board.GetLibCourtyard(part);
        const model::ExactPose& pose = board.GetExactPoseConst(part);
        kicad::OutlineMark outline;
        for (const model::Point corner : std::array<model::Point, 4>{
                 box.min, model::Point{box.max.x, box.min.y}, box.max, model::Point{box.min.x, box.max.y}}) {
            outline.corners.push_back(ToRenderPoint(model::ApplyExact(corner, pose)));
        }
        outline.isDashed = !solvers::IsAlwaysFixed(fixed.GetReason(part));
        ++counts.fixedParts;
        counts.fixedByGuess += outline.isDashed ? 1 : 0;
        marks.outlines.push_back(std::move(outline));
    }
}

} // namespace perfboard::kernel
