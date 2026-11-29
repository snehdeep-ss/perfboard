// Pose: where a pad or a courtyard box lands for a part's pose, computed EXACTLY as KiCad computes it
// (ADR-0014 decision 2). KiCad: TRANSFORM_TRS::Apply (libs/kimath/src/geometry/transform_trs.cpp): scale,
// then RotatePoint (libs/kimath/src/trigo.cpp, with its exact shortcuts at 0/90/180/270° and EDA_ANGLE's
// exact sine and cosine at multiples of 45°), then add the anchor, then KiROUND (round half away from zero,
// limited to 32 bits). The M4-T3 spike matched PAD::GetPosition() on every pad of 11 boards with this; M4-T5
// checks it on every board in smoke.
//
// Two forms:
// - ApplyExact: from an ExactPose (KiCad's double angle and scale). Used to check against KiCad and to build.
// - ApplySearch: from a SearchPose (tenths of a degree, scale 1): whole-number steps at multiples of 90°,
//   KiCad's math otherwise. The same as ApplyExact whenever the angle is on the 0.1° grid and the scale is 1.
//
// Flip rule (ADR-0014 decision 3, from KiCad's PAD::Flip and FOOTPRINT::Flip): flipping a part about its
// anchor negates every lib-frame y exactly and negates the angle, then folds it into (-180°, 180°].

#pragma once

#include "perfboard/model/Geometry.hpp"

namespace perfboard::model {

// KiCad's EDA_ANGLE::Normalize: into [0, 360).
[[nodiscard]] double Normalize360(double degrees) noexcept;
// KiCad's EDA_ANGLE::Normalize180: into (-180, 180].
[[nodiscard]] double Normalize180(double degrees) noexcept;

// KiCad's KiROUND to its default int: half away from zero, limited to the 32-bit range.
[[nodiscard]] std::int64_t KicadRound(double value) noexcept;

// KiCad's RotatePoint on doubles: turns (x, y) by `degrees` the way KiCad does (counter-clockwise on screen,
// y pointing down).
struct PointD
{
    double x = 0.0;
    double y = 0.0;
};
[[nodiscard]] PointD RotatePoint(PointD point, double degrees) noexcept;

// Where a lib-frame point lands for `pose`, exactly as KiCad's TRANSFORM_TRS::Apply.
[[nodiscard]] Point ApplyExact(Point lib, const ExactPose& pose) noexcept;

// The other way, as KiCad's TRANSFORM_TRS::InverseApply but without its rounding: a board point in the part's
// own frame (take the anchor off, turn back, divide by the scale). For the adapter, to put KiCad's board-axes
// boxes (courtyards, pad copper) into the part's frame.
[[nodiscard]] PointD InverseApplyExact(Point board, const ExactPose& pose) noexcept;

// The same for a search pose (scale 1): exact whole-number steps at multiples of 90° (no 32-bit clamp there:
// the builder keeps every coordinate far inside KiCad's range).
[[nodiscard]] Point ApplySearch(Point lib, const SearchPose& pose) noexcept;

// The box of a lib-frame box's four corners at `pose`: exact at multiples of 90°; at odd angles the box of
// the turned box, so larger (never smaller by more than the 1 nm of rounding the corners).
[[nodiscard]] Box BoxAt(const Box& lib, const SearchPose& pose) noexcept;

// The flip rule: a lib-frame point and an angle after a flip about the anchor.
[[nodiscard]] constexpr Point FlipLib(const Point lib) noexcept
{
    return {lib.x, -lib.y};
}
// A lib-frame box after the flip (FlipLib on its corners).
[[nodiscard]] constexpr Box FlipBox(const Box& lib) noexcept
{
    return {{lib.min.x, -lib.max.y}, {lib.max.x, -lib.min.y}};
}
[[nodiscard]] double FlipAngle(double degrees) noexcept;

// Tenths of a degree folded into (-1800, 1800].
[[nodiscard]] core::Ddeg NormalizeDdeg(core::Ddeg angle) noexcept;

} // namespace perfboard::model
