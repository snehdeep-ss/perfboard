// FootprintRead: how this library reads a footprint's placement from KiCad, in one place, so the edits
// (BoardEditor), the views (BoardViews) and the model (ModelBuilder) always agree about the same part.
//
// Internal: includes KiCad headers, so only this library's own .cpp files may include it.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/kicad/BoardEditor.hpp" // PointNm, FootprintPlacement

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <eda_group.h>
#include <footprint.h>

namespace perfboard::kicad {

[[nodiscard]] inline PointNm ToPoint(const VECTOR2I& vector)
{
    return {core::Nm(vector.x), core::Nm(vector.y)};
}

// Anchor, angle (KiCad's, to 0.1°), side and lock as KiCad reports it (also true for a locked group).
[[nodiscard]] inline FootprintPlacement ReadPlacement(const FOOTPRINT& footprint)
{
    return {ToPoint(footprint.GetPosition()), core::Ddeg(footprint.GetOrientation().AsTenthsOfADegree()),
            footprint.IsFlipped(), footprint.IsLocked()};
}

// How far any part of the footprint (texts included: its bounding box) reaches from its anchor, rounded up.
// Turning or flipping about the anchor almost doesn't change it, so it bounds the footprint wherever an edit
// puts it (texts turned upright can move it by about their size; BoardEditor.hpp's k_maxReachNm has margin).
[[nodiscard]] inline core::Nm ReachNm(const FOOTPRINT& footprint)
{
    const BOX2I box = footprint.GetBoundingBox();
    const VECTOR2I anchor = footprint.GetPosition();
    double reach = 0.0;
    for (const VECTOR2I& corner : {box.GetOrigin(), box.GetEnd(), VECTOR2I(box.GetLeft(), box.GetBottom()),
                                   VECTOR2I(box.GetRight(), box.GetTop())}) {
        reach = std::max(reach, std::hypot(static_cast<double>(corner.x - anchor.x),
                                           static_cast<double>(corner.y - anchor.y)));
    }
    return core::Nm(static_cast<std::int64_t>(std::ceil(reach)));
}

// Inside a locked group: then it can't be unlocked on its own.
[[nodiscard]] inline bool IsLockedByGroup(const FOOTPRINT& footprint)
{
    EDA_GROUP* group = footprint.GetParentGroup(); // KiCad's AsEdaItem() isn't const
    return group != nullptr && group->AsEdaItem()->IsLocked();
}

} // namespace perfboard::kicad
