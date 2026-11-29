// RoutingWallsCheck (M7b-T7, for the integration tests): KiCad's router's own view of each wall, so a test
// can hold the walls (RoutingWallsReader.hpp) against it: for each solid and each pad's hole of a fresh copy,
// in the same order, its box as KiCad's shape gives it (SHAPE::BBox), a name for its kind of shape, and at
// sample points round it the gap KiCad's own shape measures (SHAPE::Collide's "actual" for a point: 0
// inside). The test measures the same points with solvers::GapNm (which this library may not use).
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/model/Geometry.hpp"

#include <cstdint>
#include <string>
#include <vector>

class BOARD;

namespace perfboard::kicad {

struct KicadGapSample
{
    model::Point at;
    std::int64_t gapNm = 0; // KiCad's, rounded down by KiCad
};

struct KicadWallView
{
    model::Box box;
    // What it is, for the tests' counts by kind: "pad round", "pad oval", "pad box", "pad rounded box",
    // "pad polygon", "pad custom", "hole", "text", "drawn line", "drawn arc", "drawn polygon", "drawn
    // circle", "barcode", "dimension", "keepout", "edge line", "edge arc", "other".
    std::string label;
    std::vector<KicadGapSample> samples;
};

// One view per wall, in ReadRoutingWalls's order, with `gridSide` × `gridSide` sample points over the box
// grown by 25 µm, and points 1 µm off each corner of a polygon or chain (at most its first 64). Throws as
// ReadRoutingWalls does.
[[nodiscard]] std::vector<KicadWallView> ViewWallsAsKicad(BOARD& board, std::int32_t gridSide);

} // namespace perfboard::kicad
