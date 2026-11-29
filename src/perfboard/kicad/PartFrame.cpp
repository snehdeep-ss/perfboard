// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/PartFrame.hpp"

#include "perfboard/model/Pose.hpp"

#include <algorithm>
#include <cmath>
#include <geometry/shape_circle.h>
#include <geometry/shape_compound.h>
#include <geometry/shape_poly_set.h>
#include <geometry/shape_rect.h>
#include <geometry/shape_segment.h>
#include <geometry/shape_simple.h>
#include <lset.h>
#include <memory>
#include <numbers>
#include <pad.h>
#include <pcb_shape.h>

namespace perfboard::kicad {

namespace {

constexpr double k_snap = 1e-6;
constexpr double k_fullTurn = 2.0 * std::numbers::pi;

core::Nm Down(const double v)
{
    return core::Nm(static_cast<std::int64_t>(std::floor(v + k_snap)));
}

core::Nm Up(const double v)
{
    return core::Nm(static_cast<std::int64_t>(std::ceil(v - k_snap)));
}

// How far you turn anticlockwise to go from angle `from` to angle `to` (radians), in [0, 2π).
double TurnFrom(const double from, const double to)
{
    const double turn = std::fmod(to - from, k_fullTurn);
    return turn < 0.0 ? turn + k_fullTurn : turn;
}

// Adds one of KiCad's pad shapes: a circle, a segment (an oval, or a rounded rectangle's edge), a rectangle
// or a polygon, each exactly. False for any other kind (the caller then reads KiCad's polygon instead).
bool AddPadShape(const SHAPE& shape, LibBox& box)
{
    if (const auto* circle = dynamic_cast<const SHAPE_CIRCLE*>(&shape)) {
        box.AddDisc(circle->GetCenter(), circle->GetRadius());
    } else if (const auto* segment = dynamic_cast<const SHAPE_SEGMENT*>(&shape)) {
        box.AddDisc(segment->GetSeg().A, segment->GetWidth() / 2.0);
        box.AddDisc(segment->GetSeg().B, segment->GetWidth() / 2.0);
    } else if (const auto* rect = dynamic_cast<const SHAPE_RECT*>(&shape)) {
        const VECTOR2I& at = rect->GetPosition();
        box.Add(at);
        box.Add({at.x + rect->GetWidth(), at.y});
        box.Add({at.x, at.y + rect->GetHeight()});
        box.Add({at.x + rect->GetWidth(), at.y + rect->GetHeight()});
    } else if (const auto* simple = dynamic_cast<const SHAPE_SIMPLE*>(&shape)) {
        for (int k = 0; k < simple->PointCount(); ++k) {
            box.Add(simple->CPoint(k));
        }
    } else {
        return false;
    }
    return true;
}

// Adds the box of the pad's drilled hole (its four corners).
void AddHoleBox(const PAD& pad, LibBox& box)
{
    const BOX2I hole = pad.GetEffectiveHoleShape()->BBox();
    box.Add(hole.GetOrigin());
    box.Add(hole.GetEnd());
    box.Add({hole.GetLeft(), hole.GetBottom()});
    box.Add({hole.GetRight(), hole.GetTop()});
}

void AddPolygon(const SHAPE_POLY_SET& polygon, LibBox& box)
{
    for (int i = 0; i < polygon.OutlineCount(); ++i) {
        const SHAPE_LINE_CHAIN& outline = polygon.COutline(i);
        for (int k = 0; k < outline.PointCount(); ++k) {
            box.Add(outline.CPoint(k));
        }
    }
}

// One graphic shape by its centre line. A curve lies inside its four control points. An ellipse (KiCad's
// newest shapes) adds KiCad's own box, which holds half the line width too (a little more than the centre
// line).
void AddGraphicShape(const PCB_SHAPE& shape, LibBox& box)
{
    switch (shape.GetShape()) {
    case SHAPE_T::UNDEFINED: // no geometry (and KiCad's own box would stop on it)
        break;
    case SHAPE_T::SEGMENT:
        box.Add(shape.GetStart());
        box.Add(shape.GetEnd());
        break;
    case SHAPE_T::RECTANGLE:
        for (const VECTOR2I& corner : shape.GetRectCorners()) {
            box.Add(corner);
        }
        break;
    case SHAPE_T::CIRCLE:
        box.AddDisc(shape.GetCenter(), shape.GetRadius());
        break;
    case SHAPE_T::ARC:
        box.AddArc(shape.GetCenter(), shape.GetStart(), shape.GetArcMid(), shape.GetEnd());
        break;
    case SHAPE_T::POLY:
        AddPolygon(shape.GetPolyShape(), box);
        break;
    case SHAPE_T::BEZIER:
        for (const VECTOR2I& point :
             {shape.GetStart(), shape.GetBezierC1(), shape.GetBezierC2(), shape.GetEnd()}) {
            box.Add(point);
        }
        break;
    default: {
        const BOX2I kicadBox = shape.GetBoundingBox();
        box.Add(kicadBox.GetOrigin());
        box.Add(kicadBox.GetEnd());
        box.Add({kicadBox.GetLeft(), kicadBox.GetBottom()});
        box.Add({kicadBox.GetRight(), kicadBox.GetTop()});
        break;
    }
    }
}

} // namespace

model::Point ToModelPoint(const VECTOR2I& v)
{
    return {core::Nm(v.x), core::Nm(v.y)};
}

model::ExactPose PoseOf(const FOOTPRINT& footprint)
{
    const TRANSFORM_TRS& t = footprint.GetTransform();
    return {ToModelPoint(t.GetTranslate()), t.GetRotate().AsDegrees(), t.GetScaleX(), t.GetScaleY()};
}

void LibBox::Add(const VECTOR2I& board)
{
    const model::PointD lib = model::InverseApplyExact(ToModelPoint(board), m_pose);
    Extend(lib.x, lib.y);
}

void LibBox::Add(const LibBox& other)
{
    if (!other.m_isEmpty) {
        Extend(other.m_minX, other.m_minY);
        Extend(other.m_maxX, other.m_maxY);
    }
}

void LibBox::AddDisc(const VECTOR2I& centre, const double radiusNm)
{
    const model::PointD lib = model::InverseApplyExact(ToModelPoint(centre), m_pose);
    const double r = radiusNm / std::min(std::abs(m_pose.scaleX), std::abs(m_pose.scaleY));
    Extend(lib.x - r, lib.y - r);
    Extend(lib.x + r, lib.y + r);
}

void LibBox::AddArc(const VECTOR2I& centre, const VECTOR2I& start, const VECTOR2I& mid, const VECTOR2I& end)
{
    Add(start);
    Add(end);
    const double radiusNm =
        std::hypot(static_cast<double>(start.x - centre.x), static_cast<double>(start.y - centre.y));
    if (std::abs(m_pose.scaleX) != std::abs(m_pose.scaleY)) { // no longer round in the part's frame
        AddDisc(centre, radiusNm);
        return;
    }
    const model::PointD c = model::InverseApplyExact(ToModelPoint(centre), m_pose);
    const auto angleOf = [this, &c](const VECTOR2I& board) {
        const model::PointD p = model::InverseApplyExact(ToModelPoint(board), m_pose);
        return std::atan2(p.y - c.y, p.x - c.x);
    };
    const double r = radiusNm / std::abs(m_pose.scaleX);
    // The arc runs anticlockwise from `from` by `sweep`: from the start to the end, or the other way if the
    // middle isn't on that way.
    double from = angleOf(start);
    double sweep = TurnFrom(from, angleOf(end));
    if (TurnFrom(from, angleOf(mid)) > sweep) {
        from = angleOf(end);
        sweep = k_fullTurn - sweep;
    }
    for (int quarter = 0; quarter < 4; ++quarter) {
        const double axis = quarter * std::numbers::pi / 2.0;
        if (TurnFrom(from, axis) <= sweep) {
            Extend(c.x + r * std::cos(axis), c.y + r * std::sin(axis));
        }
    }
}

std::optional<model::Box> LibBox::Get() const
{
    if (m_isEmpty) {
        return std::nullopt;
    }
    return model::Box{{Down(m_minX), Down(m_minY)}, {Up(m_maxX), Up(m_maxY)}};
}

void LibBox::Extend(const double x, const double y)
{
    m_minX = std::min(m_minX, x);
    m_minY = std::min(m_minY, y);
    m_maxX = std::max(m_maxX, x);
    m_maxY = std::max(m_maxY, y);
    m_isEmpty = false;
}

std::optional<model::Box> LibCourtyard(const FOOTPRINT& footprint, const model::ExactPose& pose)
{
    const SHAPE_POLY_SET& courtyard = footprint.GetCourtyard(footprint.IsFlipped() ? B_CrtYd : F_CrtYd);
    LibBox box(pose);
    AddPolygon(courtyard, box);
    return box.Get();
}

std::optional<model::Box> LibShapeBox(const PCB_SHAPE& shape, const model::ExactPose& pose)
{
    LibBox box(pose);
    AddGraphicShape(shape, box);
    return box.Get();
}

std::optional<model::Box> LibFabBody(const FOOTPRINT& footprint, const model::ExactPose& pose)
{
    LibBox box(pose);
    ForEachFabShape(footprint, [&box](const PCB_SHAPE& shape) { AddGraphicShape(shape, box); });
    return box.Get();
}

CopperRead ReadCopper(const PAD& pad, const model::ExactPose& pose, const bool isPolygonOnly)
{
    LibBox box(pose);
    std::int64_t polygonLayers = 0;
    LSET read;
    for (const PCB_LAYER_ID layer : LSET(pad.GetLayerSet() & LSET::AllCuMask()).CuStack()) {
        const PCB_LAYER_ID shared = pad.Padstack().EffectiveLayerFor(layer);
        if (read.Contains(shared)) {
            continue;
        }
        read |= LSET{shared};
        const std::shared_ptr<SHAPE> shape = pad.GetEffectiveShape(layer, FLASHING::ALWAYS_FLASHED);
        const auto* compound = dynamic_cast<const SHAPE_COMPOUND*>(shape.get());
        LibBox layerBox(pose);
        const bool isKnown = !isPolygonOnly && compound != nullptr &&
                             std::ranges::all_of(compound->Shapes(), [&](const SHAPE* part) {
                                 return AddPadShape(*part, layerBox);
                             });
        if (isKnown) {
            box.Add(layerBox);
        } else {
            AddPolygon(*pad.GetEffectivePolygon(layer, ERROR_OUTSIDE), box);
            ++polygonLayers;
        }
    }
    if (const std::optional<model::Box> copper = box.Get()) {
        return {*copper, polygonLayers};
    }
    AddHoleBox(pad, box);
    const model::Point at = ToModelPoint(pad.GetLibraryPosition());
    return {box.Get().value_or(model::Box{at, at}), polygonLayers}; // neither copper nor a hole: its centre
}

model::Box ReadHoleArea(const PAD& pad, const model::ExactPose& pose)
{
    const model::Box copper = ReadCopper(pad, pose, false).box;
    LibBox hole(pose);
    AddHoleBox(pad, hole);
    const model::Box drilled = hole.Get().value_or(copper);
    return {{std::min(copper.min.x, drilled.min.x), std::min(copper.min.y, drilled.min.y)},
            {std::max(copper.max.x, drilled.max.x), std::max(copper.max.y, drilled.max.y)}};
}

} // namespace perfboard::kicad
