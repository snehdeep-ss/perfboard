#include "perfboard/model/Pose.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>
#include <numbers>

namespace perfboard::model {

namespace {

constexpr double k_degreesToRadians =
    std::numbers::pi / 180.0; // EDA_ANGLE::DEGREES_TO_RADIANS (M_PI / 180.0)

// EDA_ANGLE::foldToTwoPeriods.
double FoldToTwoPeriods(const double value, const double period) noexcept
{
    if (!std::isfinite(value)) {
        return 0.0;
    }
    if (std::abs(value) < 2.0 * period) {
        return value;
    }
    return std::fmod(value, period) + std::copysign(period, value);
}

// EDA_ANGLE::Sin / Cos for an angle already in [0, 360), with KiCad's exact values at multiples of 45°.
// NOLINTBEGIN(clang-diagnostic-float-equal): KiCad compares these angles exactly; so must we
double KicadSin(const double degrees) noexcept
{
    if (degrees == 0.0 || degrees == 180.0) {
        return 0.0;
    }
    if (degrees == 45.0 || degrees == 135.0) {
        return std::numbers::sqrt2 / 2.0;
    }
    if (degrees == 225.0 || degrees == 315.0) {
        return -std::numbers::sqrt2 / 2.0;
    }
    if (degrees == 90.0) {
        return 1.0;
    }
    if (degrees == 270.0) {
        return -1.0;
    }
    return std::sin(degrees * k_degreesToRadians);
}

double KicadCos(const double degrees) noexcept
{
    if (degrees == 0.0) {
        return 1.0;
    }
    if (degrees == 180.0) {
        return -1.0;
    }
    if (degrees == 90.0 || degrees == 270.0) {
        return 0.0;
    }
    if (degrees == 45.0 || degrees == 315.0) {
        return std::numbers::sqrt2 / 2.0;
    }
    if (degrees == 135.0 || degrees == 225.0) {
        return -std::numbers::sqrt2 / 2.0;
    }
    return std::cos(degrees * k_degreesToRadians);
}
// NOLINTEND(clang-diagnostic-float-equal)

} // namespace

double Normalize360(double degrees) noexcept
{
    degrees = FoldToTwoPeriods(degrees, 360.0);
    while (degrees < -0.0) {
        degrees += 360.0;
    }
    while (degrees >= 360.0) {
        degrees -= 360.0;
    }
    return degrees;
}

double Normalize180(double degrees) noexcept
{
    degrees = FoldToTwoPeriods(degrees, 360.0);
    while (degrees <= -180.0) {
        degrees += 360.0;
    }
    while (degrees > 180.0) {
        degrees -= 360.0;
    }
    return degrees;
}

std::int64_t KicadRound(const double value) noexcept
{
    constexpr auto k_max = static_cast<double>(std::numeric_limits<std::int32_t>::max());
    constexpr auto k_lowest = static_cast<double>(std::numeric_limits<std::int32_t>::lowest());
    if (std::isnan(value)) {
        return 0;
    }
    if (value >= k_max + 0.5) { // limited first, as KiROUND does: llround is undefined far out of range
        return std::numeric_limits<std::int32_t>::max();
    }
    if (value - k_lowest <= -0.5) {
        return std::numeric_limits<std::int32_t>::lowest();
    }
    return std::llround(value);
}

// NOLINTBEGIN(clang-diagnostic-float-equal): KiCad's own shortcuts compare the angle exactly
PointD RotatePoint(const PointD point, const double degreesIn) noexcept
{
    const double degrees = Normalize360(degreesIn);
    if (degrees == 0.0) {
        return point;
    }
    if (degrees == 90.0) {
        return {point.y, -point.x};
    }
    if (degrees == 180.0) {
        return {-point.x, -point.y};
    }
    if (degrees == 270.0) {
        return {-point.y, point.x};
    }
    const double sinus = KicadSin(degrees);
    const double cosinus = KicadCos(degrees);
    return {(point.y * sinus) + (point.x * cosinus), (point.y * cosinus) - (point.x * sinus)};
}
// NOLINTEND(clang-diagnostic-float-equal)

Point ApplyExact(const Point lib, const ExactPose& pose) noexcept
{
    const PointD scaled{static_cast<double>(lib.x.GetValue()) * pose.scaleX,
                        static_cast<double>(lib.y.GetValue()) * pose.scaleY};
    const PointD turned = RotatePoint(scaled, pose.angleDegrees);
    return {core::Nm(KicadRound(turned.x + static_cast<double>(pose.anchor.x.GetValue()))),
            core::Nm(KicadRound(turned.y + static_cast<double>(pose.anchor.y.GetValue())))};
}

PointD InverseApplyExact(const Point board, const ExactPose& pose) noexcept
{
    const PointD shifted{static_cast<double>(board.x.GetValue() - pose.anchor.x.GetValue()),
                         static_cast<double>(board.y.GetValue() - pose.anchor.y.GetValue())};
    const PointD turned = RotatePoint(shifted, -pose.angleDegrees);
    return {turned.x / pose.scaleX, turned.y / pose.scaleY};
}

Point ApplySearch(const Point lib, const SearchPose& pose) noexcept
{
    const core::Nm x = pose.anchor.x;
    const core::Nm y = pose.anchor.y;
    switch (NormalizeDdeg(pose.angle).GetValue()) {
    case 0:
        return {x + lib.x, y + lib.y};
    case 900:
        return {x + lib.y, y - lib.x};
    case 1800:
        return {x - lib.x, y - lib.y};
    case -900:
        return {x - lib.y, y + lib.x};
    default:
        break;
    }
    return ApplyExact(
        lib, {pose.anchor, static_cast<double>(pose.angle.GetValue()) / core::k_ddegPerDegree, 1.0, 1.0});
}

Box BoxAt(const Box& lib, const SearchPose& pose) noexcept
{
    const std::array<Point, 4> corners{ApplySearch(lib.min, pose), ApplySearch({lib.max.x, lib.min.y}, pose),
                                       ApplySearch({lib.min.x, lib.max.y}, pose), ApplySearch(lib.max, pose)};
    Box box{corners[0], corners[0]};
    for (const Point& corner : corners) {
        box.min = {std::min(box.min.x, corner.x), std::min(box.min.y, corner.y)};
        box.max = {std::max(box.max.x, corner.x), std::max(box.max.y, corner.y)};
    }
    return box;
}

double FlipAngle(const double degrees) noexcept
{
    return Normalize180(-degrees);
}

core::Ddeg NormalizeDdeg(const core::Ddeg angle) noexcept
{
    constexpr std::int32_t k_turn = 360 * core::k_ddegPerDegree;
    constexpr std::int32_t k_half = k_turn / 2;
    std::int32_t value = angle.GetValue() % k_turn;
    if (value <= -k_half) {
        value += k_turn;
    } else if (value > k_half) {
        value -= k_turn;
    }
    return core::Ddeg(value);
}

} // namespace perfboard::model
