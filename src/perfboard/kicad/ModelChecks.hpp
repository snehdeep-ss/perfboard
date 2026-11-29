// ModelChecks: checks of the board model against KiCad, for tests (D1-T5: moved out of ModelBuilder, BACKLOG
// B122). Each reads the same board KiCad loaded and counts where the model's reading disagrees with KiCad's
// own: 0 on every board, or the model is wrong.
//
// They change nothing on the board. CheckOutline takes it non-const for the same reason as ModelBuilder.hpp's
// functions (KiCad's GetBoardPolygonOutlines is not a const method); CheckPadRouting because PadsInModelOrder
// does. Use them on the thread that loaded the
// board.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/model/Board.hpp"
#include "perfboard/model/Routing.hpp"

#include <cstdint>
#include <string>
#include <vector>

class BOARD;

namespace perfboard::kicad {

// A check of the pad copper boxes (for tests): the model reads them from KiCad's exact pad shapes; KiCad's
// own pad polygons (rounded outwards by up to its maxError) must hold each of them, at most 2 × maxError
// larger on each side (a chamfered pad's shape is itself a polygon rounded inwards).
struct PadCopperCheck
{
    std::int64_t pads = 0;
    std::int64_t mismatches = 0; // pads whose shape box breaks that rule (must be 0)
    // Pad layers with a shape kind the model doesn't read, so read as polygons.
    std::int64_t polygonLayers = 0;
};
[[nodiscard]] PadCopperCheck CheckPadCopper(const BOARD& board);

// A check of the model's outline (for tests): the same rings as KiCad's polygons, the same box, and points on
// a grid over the board (101 x 101, a little past its box) on or off the board by model::IsInsideRings
// exactly where KiCad's own SHAPE_POLY_SET::Contains says so. Points on an edge are left out: KiCad's
// Contains may count them either way.
struct OutlineCheck
{
    std::int64_t kicadRings = 0; // outer rings and holes in KiCad's polygons (0: no closed outline)
    bool isBoxEqual = false;     // the model's outline box is KiCad's (both none, or equal)
    std::int64_t points = 0;     // grid points tested
    std::int64_t mismatches = 0; // of them, where the model and KiCad disagree (must be 0)
};
[[nodiscard]] OutlineCheck CheckOutline(BOARD& board, const model::Board& model);

// A check of the fab-line estimate (for tests, D1-T5): for every part that has both a courtyard and body
// lines on its fab layer, the box the model would estimate without the courtyard (the fab body and the pads'
// copper, plus model::k_estimatedCourtyardMarginNm) against KiCad's courtyard box, both in the part's frame.
struct FabEstimateCheck
{
    std::int64_t parts = 0;
    // Per part, how far the estimate's sides are from the courtyard's: the largest of the four, in nm (the
    // estimate bigger or smaller alike).
    std::vector<std::int64_t> worstSideNm;
    std::string worstPart; // the refdes of the part furthest off, and its library ID
};
[[nodiscard]] FabEstimateCheck CheckFabEstimates(const BOARD& board);

// A check of the fab-line reading itself (for tests, D1-T5), where the part's frame and the board's axes give
// the same boxes (parts at a multiple of 90°, with no scale): each fab shape's box as the model reads it,
// turned back onto the board and grown by half the line width, against KiCad's own PCB_SHAPE::GetBoundingBox.
// Curves and ellipses are left out (KiCad boxes a curve's points, the model its control points, which hold
// the curve). A side may be 1 nm off: KiCad rounds an arc's radius to a whole nanometre.
struct FabShapeCheck
{
    std::int64_t shapes = 0;     // shapes compared
    std::int64_t mismatches = 0; // of them, with a side more than 1 nm off (must be 0)
};
[[nodiscard]] FabShapeCheck CheckFabShapes(const BOARD& board);

// A check of each pad's routing facts (for tests, M7-T7: ReadRouting): its copper layers are the board's
// copper layers KiCad says it is on (PAD::IsOnLayer), and its copper box, put on the board by its part's pose
// in `model`, against KiCad's own box there (its copper polygons, rounded outwards by up to maxError): at a
// multiple of 90° inside it and at most 2 × maxError smaller on a side, at an odd angle holding it within
// that. A part with a scale or an angle off the 0.1° grid, and a pad with no copper polygon (an NPTH hole),
// have no box checked.
struct PadRoutingCheck
{
    std::int64_t pads = 0;
    std::int64_t boxesChecked = 0;
    std::int64_t layerMismatches = 0;  // must be 0
    std::int64_t copperMismatches = 0; // must be 0
};
[[nodiscard]] PadRoutingCheck CheckPadRouting(BOARD& board, const model::Board& model,
                                              const model::RoutingFacts& facts);

} // namespace perfboard::kicad
