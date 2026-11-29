// Small helpers for the model's score tests (no KiCad): points, boxes and rings in mm, square parts, rule
// areas.

#pragma once

#include "perfboard/core/Units.hpp"
#include "perfboard/model/BoardBuilder.hpp"

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::model::test {

// Cut toward zero to the nm (as the tests' numbers were written): Mm(2.3, 0) is 2,299,999 nm.
inline Point Mm(const double x, const double y)
{
    return {core::Nm(static_cast<std::int64_t>(x * core::k_nmPerMm)),
            core::Nm(static_cast<std::int64_t>(y * core::k_nmPerMm))};
}

inline Box MmBox(const double x0, const double y0, const double x1, const double y1)
{
    return {Mm(x0, y0), Mm(x1, y1)};
}

inline std::vector<Point> MmRing(const double x0, const double y0, const double x1, const double y1)
{
    return {Mm(x0, y0), Mm(x1, y0), Mm(x1, y1), Mm(x0, y1)};
}

// A part with a 2 x 2 mm courtyard and no pads.
inline PartInput Square(const std::string& id, const Point& at, const bool isBottom)
{
    return {id, id, {at, 0.0, 1.0, 1.0}, isBottom, false, MmBox(-1, -1, 1, 1), false, core::Nm(0)};
}

inline RuleArea MmArea(const std::string& name, const std::vector<Point>& ring,
                       std::vector<std::string> layers)
{
    RuleArea area;
    area.id = name;
    area.name = name;
    area.layers = std::move(layers);
    area.outlines = {ring};
    area.box = {ring[0], ring[2]};
    return area;
}

} // namespace perfboard::model::test
