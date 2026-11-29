// Geometry: the model's small value types (no KiCad). Positions in whole nanometres (core::Nm, S-11).

#pragma once

#include "perfboard/core/Units.hpp"

#include <cstdint>

namespace perfboard::model {

struct Point
{
    core::Nm x;
    core::Nm y;

    bool operator==(const Point&) const = default;
};

// An axis-aligned box, min and max included.
struct Box
{
    Point min;
    Point max;

    bool operator==(const Box&) const = default;
};

// A straight piece of line from `a` to `b`, both ends included.
struct Segment
{
    Point a;
    Point b;

    bool operator==(const Segment&) const = default;
};

// A footprint's pose exactly as KiCad keeps it (its TRANSFORM_TRS): translate, rotate (degrees, KiCad's own
// double, not rounded), scale. KiCad computes every pad position from this.
struct ExactPose
{
    Point anchor;
    double angleDegrees = 0.0;
    double scaleX = 1.0;
    double scaleY = 1.0;

    bool operator==(const ExactPose&) const = default; // exact, doubles included
};

// One side of the board (D1-T6), as the proto's `Edge`: left is the smallest x, top the smallest y (KiCad's y
// grows downwards).
enum class BoardEdge : std::uint8_t { k_Left, k_Right, k_Top, k_Bottom };

// A pose for the search: anchor and angle in tenths of a degree, in (-1800, 1800].
struct SearchPose
{
    Point anchor;
    core::Ddeg angle;

    bool operator==(const SearchPose&) const = default;
};

} // namespace perfboard::model
