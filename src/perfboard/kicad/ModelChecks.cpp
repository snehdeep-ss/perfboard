// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/ModelChecks.hpp"

#include "perfboard/kicad/ModelOrder.hpp"
#include "perfboard/kicad/PartFrame.hpp"
#include "perfboard/model/BoardBuilder.hpp"
#include "perfboard/model/Pose.hpp"
#include "perfboard/model/Regions.hpp"

#include <algorithm>
#include <board.h>
#include <board_design_settings.h>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <footprint.h>
#include <geometry/shape_poly_set.h>
#include <lset.h>
#include <memory>
#include <optional>
#include <pad.h>
#include <vector>

namespace perfboard::kicad {

namespace {

// KiCad's own copper box for a pad on the board: its polygons on each copper layer it is on. Nothing for a
// pad with none (an NPTH hole).
std::optional<model::Box> KicadCopperBox(const PAD& pad)
{
    std::optional<BOX2I> box;
    for (const PCB_LAYER_ID layer : LSET(pad.GetLayerSet() & LSET::AllCuMask()).Seq()) {
        const std::shared_ptr<SHAPE_POLY_SET>& polygon = pad.GetEffectivePolygon(layer, ERROR_OUTSIDE);
        if (polygon->OutlineCount() == 0) {
            continue;
        }
        if (box) {
            box->Merge(polygon->BBox());
        } else {
            box = polygon->BBox();
        }
    }
    if (!box) {
        return std::nullopt;
    }
    return model::Box{ToModelPoint(box->GetOrigin()), ToModelPoint(box->GetEnd())};
}

// `inner` lies inside `outer` grown by `slackNm` on every side.
bool IsWithin(const model::Box& inner, const model::Box& outer, const std::int64_t slackNm)
{
    const core::Nm slack(slackNm);
    return inner.min.x >= outer.min.x - slack && inner.min.y >= outer.min.y - slack &&
           inner.max.x <= outer.max.x + slack && inner.max.y <= outer.max.y + slack;
}

} // namespace

PadRoutingCheck CheckPadRouting(BOARD& board, const model::Board& model, const model::RoutingFacts& facts)
{
    PadRoutingCheck check;
    const std::int64_t allowed = 2 * std::int64_t{board.GetDesignSettings().m_MaxError} + 2;
    const std::vector<const PAD*> pads = PadsInModelOrder(board);
    for (std::uint32_t i = 0; i < pads.size(); ++i) {
        const PAD& pad = *pads[i];
        ++check.pads;
        std::uint64_t layers = 0;
        for (const PCB_LAYER_ID layer : LSET(board.GetEnabledLayers() & LSET::AllCuMask()).Seq()) {
            layers |= pad.IsOnLayer(layer) ? std::uint64_t{1} << static_cast<unsigned>(layer) : 0;
        }
        check.layerMismatches += facts.padCopperLayers.at(i) == layers ? 0 : 1;
        const model::PartIndex part = model.GetPart({i});
        const model::ExactPose& pose = model.GetExactPoseConst(part);
        const std::optional<model::Box> theirs = KicadCopperBox(pad);
        if (!theirs || model.IsAngleOffGrid(part) || pose.scaleX != 1.0 || pose.scaleY != 1.0) {
            continue;
        }
        ++check.boxesChecked;
        const model::Box ours = model::BoxAt(facts.padLibCopper.at(i), model.GetPose(part));
        const bool isGood = model.GetPose(part).angle.GetValue() % 900 == 0
                                ? IsWithin(ours, *theirs, 1) && IsWithin(*theirs, ours, allowed)
                                : IsWithin(*theirs, ours, allowed);
        check.copperMismatches += isGood ? 0 : 1;
    }
    return check;
}

PadCopperCheck CheckPadCopper(const BOARD& board)
{
    PadCopperCheck check;
    const std::int64_t allowed = 2 * std::int64_t{board.GetDesignSettings().m_MaxError} + 2;
    for (const FOOTPRINT* footprint : board.Footprints()) {
        const model::ExactPose pose = PoseOf(*footprint);
        for (const PAD* pad : footprint->Pads()) {
            const CopperRead ours = ReadCopper(*pad, pose, false);
            const model::Box polygon = ReadCopper(*pad, pose, true).box;
            const model::Box& box = ours.box;
            const bool isInside =
                box.min.x >= polygon.min.x - core::Nm(1) && box.min.y >= polygon.min.y - core::Nm(1) &&
                box.max.x <= polygon.max.x + core::Nm(1) && box.max.y <= polygon.max.y + core::Nm(1);
            const bool isClose = (box.min.x - polygon.min.x).GetValue() <= allowed &&
                                 (box.min.y - polygon.min.y).GetValue() <= allowed &&
                                 (polygon.max.x - box.max.x).GetValue() <= allowed &&
                                 (polygon.max.y - box.max.y).GetValue() <= allowed;
            ++check.pads;
            check.mismatches += isInside && isClose ? 0 : 1;
            check.polygonLayers += ours.polygonLayers;
        }
    }
    return check;
}

OutlineCheck CheckOutline(BOARD& board, const model::Board& model)
{
    OutlineCheck check;
    SHAPE_POLY_SET outlines;
    if (!board.GetBoardPolygonOutlines(outlines, /* aInferOutlineIfNecessary */ false) ||
        outlines.OutlineCount() == 0) {
        check.isBoxEqual = !model.GetOutlineBox().has_value();
        return check;
    }
    // As OutlineRings: a ring of fewer than 3 points is none.
    for (int i = 0; i < outlines.OutlineCount(); ++i) {
        check.kicadRings += outlines.COutline(i).PointCount() >= 3 ? 1 : 0;
        for (int h = 0; h < outlines.HoleCount(i); ++h) {
            check.kicadRings += outlines.CHole(i, h).PointCount() >= 3 ? 1 : 0;
        }
    }
    const BOX2I box = outlines.BBox();
    check.isBoxEqual =
        model.GetOutlineBox() == model::Box{ToModelPoint(box.GetOrigin()), ToModelPoint(box.GetEnd())};
    constexpr int k_steps = 100;
    constexpr std::int64_t k_marginNm = 1'000'000; // 1 mm past the box
    const std::int64_t widthNm = box.GetWidth() + 2 * k_marginNm;
    const std::int64_t heightNm = box.GetHeight() + 2 * k_marginNm;
    for (int i = 0; i <= k_steps; ++i) {
        for (int k = 0; k <= k_steps; ++k) {
            const VECTOR2I point{static_cast<int>(box.GetX() - k_marginNm + widthNm * i / k_steps),
                                 static_cast<int>(box.GetY() - k_marginNm + heightNm * k / k_steps)};
            if (outlines.PointOnEdge(point)) {
                continue;
            }
            ++check.points;
            const bool isOurs = model::IsInsideRings(model.GetOutlineRings(), ToModelPoint(point));
            check.mismatches += isOurs == outlines.Contains(point) ? 0 : 1;
        }
    }
    return check;
}

FabEstimateCheck CheckFabEstimates(const BOARD& board)
{
    FabEstimateCheck check;
    std::int64_t worstSoFar = 0;
    for (const FOOTPRINT* footprint : board.Footprints()) {
        const model::ExactPose pose = PoseOf(*footprint);
        const std::optional<model::Box> kicadCourtyard = LibCourtyard(*footprint, pose);
        const std::optional<model::Box> body = LibFabBody(*footprint, pose);
        if (!kicadCourtyard || !body) {
            continue;
        }
        const model::Box courtyard = *kicadCourtyard;
        model::Box around = *body;
        for (const PAD* pad : footprint->Pads()) {
            const model::Box copper = ReadCopper(*pad, pose, false).box;
            around = {{std::min(around.min.x, copper.min.x), std::min(around.min.y, copper.min.y)},
                      {std::max(around.max.x, copper.max.x), std::max(around.max.y, copper.max.y)}};
        }
        // As BoardBuilder's EstimatedCourtyard: the body and the copper, plus the margin.
        const core::Nm margin = model::k_estimatedCourtyardMarginNm;
        const model::Box estimate{{around.min.x - margin, around.min.y - margin},
                                  {around.max.x + margin, around.max.y + margin}};
        const std::int64_t worst = std::max({std::abs((estimate.min.x - courtyard.min.x).GetValue()),
                                             std::abs((estimate.min.y - courtyard.min.y).GetValue()),
                                             std::abs((estimate.max.x - courtyard.max.x).GetValue()),
                                             std::abs((estimate.max.y - courtyard.max.y).GetValue())});
        if (worst > worstSoFar || check.parts == 0) {
            worstSoFar = worst;
            check.worstPart = footprint->GetReference().utf8_string() + " " +
                              std::string(footprint->GetFPID().Format().c_str());
        }
        ++check.parts;
        check.worstSideNm.push_back(worst);
    }
    return check;
}

FabShapeCheck CheckFabShapes(const BOARD& board)
{
    FabShapeCheck check;
    for (const FOOTPRINT* footprint : board.Footprints()) {
        const model::ExactPose pose = PoseOf(*footprint);
        if (pose.scaleX != 1.0 || pose.scaleY != 1.0 || std::fmod(pose.angleDegrees, 90.0) != 0.0) {
            continue;
        }
        ForEachFabShape(*footprint, [&](const PCB_SHAPE& shape) {
            const SHAPE_T kind = shape.GetShape();
            const std::optional<model::Box> lib = LibShapeBox(shape, pose);
            if (kind == SHAPE_T::BEZIER || kind == SHAPE_T::ELLIPSE || kind == SHAPE_T::ELLIPSE_ARC || !lib) {
                return;
            }
            // The lib box's corners back on the board (exact at 90° steps), grown as KiCad grows its box.
            const model::Point a = model::ApplyExact(lib->min, pose);
            const model::Point b = model::ApplyExact(lib->max, pose);
            const core::Nm half(std::max(0, shape.GetWidth()) / 2);
            const BOX2I kicad = shape.GetBoundingBox();
            const auto isClose = [](const core::Nm ours, const int theirs) {
                return std::abs(ours.GetValue() - theirs) <= 1;
            };
            const bool isSame = isClose(std::min(a.x, b.x) - half, kicad.GetLeft()) &&
                                isClose(std::min(a.y, b.y) - half, kicad.GetTop()) &&
                                isClose(std::max(a.x, b.x) + half, kicad.GetRight()) &&
                                isClose(std::max(a.y, b.y) + half, kicad.GetBottom());
            ++check.shapes;
            check.mismatches += isSame ? 0 : 1;
        });
    }
    return check;
}

} // namespace perfboard::kicad
