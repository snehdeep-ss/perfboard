// PartFrame: how this library reads a part's shapes into the part's own frame (its library frame, before
// KiCad's transform), for the model (ModelBuilder) and its checks against KiCad (ModelChecks): the courtyard,
// the body lines on the fab layer (D1-T5) and the pads' copper. KiCad keeps every shape in board axes; each
// point goes back through the part's exact transform, and every box is rounded outwards, so it never shrinks
// (exact at multiples of 90°; slightly larger at odd angles). The main type is LibBox, the box that does
// this.
//
// Internal: includes KiCad headers, so only this library's own .cpp files may include it.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/model/Geometry.hpp"

#include <cstdint>
#include <footprint.h>
#include <limits>
#include <optional>
#include <pcb_shape.h>

class PAD;

namespace perfboard::kicad {

[[nodiscard]] model::Point ToModelPoint(const VECTOR2I& v);

// KiCad's exact transform of the footprint (its TRANSFORM_TRS).
[[nodiscard]] model::ExactPose PoseOf(const FOOTPRINT& footprint);

// A box in the part's own frame from board-axes points and shapes.
class LibBox
{
public:
    explicit LibBox(const model::ExactPose& pose) : m_pose(pose) {}

    void Add(const VECTOR2I& board);
    // Everything another box (with the same pose) holds.
    void Add(const LibBox& other);
    // A disc of `radiusNm` board nanometres around a board point: its centre turned back, plus the radius in
    // the part's frame (divided by the smaller scale, so the box never shrinks).
    void AddDisc(const VECTOR2I& centre, double radiusNm);
    // An arc from `start` through `mid` to `end` around `centre` (board points): its ends and every point
    // where it is furthest along an axis of the part's frame, so the box is the arc's own. A part scaled
    // differently in x and y gets the box of the arc's whole circle.
    void AddArc(const VECTOR2I& centre, const VECTOR2I& start, const VECTOR2I& mid, const VECTOR2I& end);

    // Nothing if no point was added. Rounded outwards; a point within a millionth of a nanometre of a whole
    // number counts as that number (a scale can leave the last bit off). That snap can move a side inwards by
    // less than a millionth of a nanometre, never by a whole one.
    [[nodiscard]] std::optional<model::Box> Get() const;

private:
    void Extend(double x, double y);

    model::ExactPose m_pose;
    double m_minX = std::numeric_limits<double>::max();
    double m_minY = std::numeric_limits<double>::max();
    double m_maxX = std::numeric_limits<double>::lowest();
    double m_maxY = std::numeric_limits<double>::lowest();
    bool m_isEmpty = true;
};

// The courtyard on the part's own side, in its frame; nothing if KiCad has none (or can't close its lines).
[[nodiscard]] std::optional<model::Box> LibCourtyard(const FOOTPRINT& footprint,
                                                     const model::ExactPose& pose);

// Calls visit(shape) for each body line on the part's own fab layer (F.Fab, or B.Fab for a flipped part,
// D1-T5): every graphic shape there (lines, rectangles, circles, arcs, polygons, curves), not texts (a
// "${REFERENCE}" text on the fab layer would make the box bigger than the body; a text box is a PCB_SHAPE
// too, so the item's type is checked).
template <typename TVisit> void ForEachFabShape(const FOOTPRINT& footprint, const TVisit& visit)
{
    const PCB_LAYER_ID layer = footprint.IsFlipped() ? B_Fab : F_Fab;
    for (const BOARD_ITEM* item : footprint.GraphicalItems()) {
        const auto* shape = dynamic_cast<const PCB_SHAPE*>(item);
        if (shape != nullptr && item->Type() == PCB_SHAPE_T && item->GetLayer() == layer) {
            visit(*shape);
        }
    }
}

// One shape's box in the part's frame, by its centre line (a drawn line's width is left out: the body is
// where the line runs). Nothing for a shape with no geometry (KiCad's "undefined" kind).
[[nodiscard]] std::optional<model::Box> LibShapeBox(const PCB_SHAPE& shape, const model::ExactPose& pose);

// The box of every body line on the fab layer (ForEachFabShape), in the part's frame; nothing if there are
// none.
[[nodiscard]] std::optional<model::Box> LibFabBody(const FOOTPRINT& footprint, const model::ExactPose& pose);

// A pad's copper box in its part's frame, and how many of its layers went through KiCad's polygon.
struct CopperRead
{
    model::Box box;
    std::int64_t polygonLayers = 0;
};

// The pad's copper in the part's frame, from KiCad's own shapes on each copper layer (as its DRC sees them,
// always flashed), turned back. KiCad keeps one shape per distinct padstack layer
// (Padstack().EffectiveLayerFor), so each is read once. A layer with a shape kind this doesn't know goes
// through KiCad's polygon (with any rounding outside the copper); so does every layer with `isPolygonOnly`
// (for CheckPadCopper). Shapes, not polygons: KiCad rebuilds a pad's polygon after every move, about 5 µs a
// pad, which would make most of the model's sync time (M4-T6). A pad with no copper (an NPTH mounting hole)
// gives its hole's box instead.
[[nodiscard]] CopperRead ReadCopper(const PAD& pad, const model::ExactPose& pose, bool isPolygonOnly);

// For a pad with a drilled hole (D1-T13b): the box of its copper and its hole together, in the part's frame
// (model::PadInput::libHole). Both are on both sides of the board.
[[nodiscard]] model::Box ReadHoleArea(const PAD& pad, const model::ExactPose& pose);

} // namespace perfboard::kicad
