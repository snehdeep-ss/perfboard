// SymbolShapes: the drawn shapes of a KiCad symbol, read into boxes (M8b2-T6a-1, T2.9 A3), for the body box
// the readable drawing places parts by. SymbolText calls it on the same lists it reads pins from (the
// first body style, every unit and the shared unit 0). Not used elsewhere.
//
// Each shape's box, in the page's axes (y down, as SymbolText turns a pin's y over), grown on every side by
// half its stroke width (KiCad's own box of a shape does that: T3's fourth measurement; a width of 0 grows
// nothing, as T3 measured on the engine's own power symbols):
// - (rectangle (start x y) (end x y)), (polyline (pts (xy x y) ...)), (bezier (pts ...)): the box round their
//   points (a curve by its control points).
// - (circle (center x y) (radius r)): centre plus and minus the radius.
// - (arc (start) (mid) (end)): its whole circle, never smaller than the arc. The centre is worked out in
//   whole numbers (128 bits) and rounded outward; the radius is rounded up from the farthest corner of that
//   rounded centre, so the box is at most a few nm too big, never too small.
// - (text "..." (at x y ...) (effects (font (size h w)))): a square round its point, as long as T3's bound
//   for the text (n x 1.6933 + 0.2224 mm at 1.27 mm, scaled by the font's size) each way, so it holds the
//   text in any of its turns.
// Other items (properties, pins, pin names) are not shapes here.
#pragma once

#include "perfboard/schematic/SExpression.hpp"
#include "perfboard/schematic/SchematicGeometry.hpp"

#include <compare>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace perfboard::schematic {

// One drawn shape's box, from the symbol's origin, page axes.
struct ShapeBox
{
    std::int32_t unit = 1; // 0: shared by all units
    PointNm minNm;
    PointNm maxNm;

    auto operator<=>(const ShapeBox&) const = default;
};

// Reads the shapes right under `list` (a symbol or one of its sub-symbols, of `unit`) into `boxes`, or gives
// a plain-English reason naming the line when a shape's numbers do not read (not plain decimal mm).
[[nodiscard]] std::optional<std::string> ReadShapeBoxes(const SNode& list, std::int32_t unit,
                                                        std::vector<ShapeBox>& boxes);

} // namespace perfboard::schematic
