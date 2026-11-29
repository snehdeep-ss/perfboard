// License: GPL-3.0-or-later (links KiCad).
//
// RoutingWallsCheck (M7b-T7): KiCad's router's own view of each wall, for the integration tests.
// RoutingWallsCheck.hpp says what and why.

#include "perfboard/kicad/RoutingWallsCheck.hpp"

#include "perfboard/kicad/PnsCopyItems.hpp"

#include <algorithm>
#include <board_item.h>
#include <cstddef>
#include <cstdint>
#include <geometry/seg.h>
#include <geometry/shape.h>
#include <geometry/shape_line_chain.h>
#include <geometry/shape_simple.h>
#include <layer_ids.h>
#include <pad.h>
#include <padstack.h>
#include <pns_hole.h>
#include <pns_item.h>
#include <string>
#include <vector>

namespace perfboard::kicad {

namespace {

model::Point ToPoint(const VECTOR2I& point)
{
    return {core::Nm(point.x), core::Nm(point.y)};
}

std::string PadLabel(const PAD& pad, const SHAPE& shape)
{
    switch (shape.Type()) {
    case SH_CIRCLE:
        return "pad round";
    case SH_SEGMENT:
        return "pad oval";
    case SH_RECT:
        return "pad box";
    default:
        break;
    }
    const PAD_SHAPE padShape = pad.GetShape(PADSTACK::ALL_LAYERS);
    if (padShape == PAD_SHAPE::ROUNDRECT) {
        return "pad rounded box";
    }
    return padShape == PAD_SHAPE::CUSTOM ? "pad custom" : "pad polygon";
}

std::string Label(const PNS::ITEM& item, const SHAPE& shape)
{
    if (item.OfKind(PNS::ITEM::HOLE_T)) {
        return "hole";
    }
    const BOARD_ITEM* parent = item.Parent();
    if (parent == nullptr) {
        return "other";
    }
    const bool isArc = shape.Type() == SH_ARC;
    switch (parent->Type()) {
    case PCB_PAD_T:
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): the kind is checked first
        return PadLabel(static_cast<const PAD&>(*parent), shape);
    case PCB_SHAPE_T:
        if (parent->GetLayer() == Edge_Cuts || parent->GetLayer() == Margin) {
            return isArc ? "edge arc" : "edge line";
        }
        if (isArc) {
            return "drawn arc";
        }
        if (shape.Type() == SH_SEGMENT) {
            return "drawn line";
        }
        return shape.Type() == SH_CIRCLE ? "drawn circle" : "drawn polygon";
    case PCB_TEXT_T:
    case PCB_FIELD_T:
    case PCB_TEXTBOX_T:
    case PCB_TABLE_T:
    case PCB_TABLECELL_T:
        return "text";
    case PCB_BARCODE_T:
        return "barcode";
    case PCB_ZONE_T:
        return "keepout";
    default:
        return parent->Type() >= PCB_DIM_ALIGNED_T && parent->Type() <= PCB_DIM_LEADER_T ? "dimension"
                                                                                         : "other";
    }
}

KicadGapSample Sample(const SHAPE& shape, const VECTOR2I& at)
{
    constexpr int k_reachNm = 1'000'000'000; // far enough that every sample point is measured
    int actual = 0;
    // An arc measures a point by its own Collide; with a line of no length it misses most points. The other
    // shapes measure a line (their point Collide doesn't give the gap of a point outside a polygon).
    const bool isNear = shape.Type() == SH_ARC ? shape.Collide(at, k_reachNm, &actual)
                                               : shape.Collide(SEG(at, at), k_reachNm, &actual);
    return {ToPoint(at), isNear ? actual : k_reachNm};
}

// The corners of a polygon's or a chain's shape, if it has them.
std::vector<VECTOR2I> CornersOf(const SHAPE& shape)
{
    std::vector<VECTOR2I> corners;
    if (shape.Type() == SH_SIMPLE) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): the kind is checked first
        const auto& simple = static_cast<const SHAPE_SIMPLE&>(shape);
        for (int k = 0; k < simple.PointCount(); ++k) {
            corners.push_back(simple.CPoint(k));
        }
    }
    return corners;
}

KicadWallView ViewOf(const PNS::ITEM& item, const std::int32_t gridSide)
{
    constexpr int k_marginNm = 25'000;
    constexpr int k_offNm = 1'000;
    constexpr std::size_t k_maxCorners = 64;
    const SHAPE& shape = *item.Shape(-1);
    KicadWallView view;
    const BOX2I box = shape.BBox();
    view.box = {ToPoint(box.GetOrigin()), ToPoint(box.GetEnd())};
    view.label = Label(item, shape);
    const BOX2I grown = BOX2I(box).Inflate(k_marginNm);
    for (std::int32_t i = 0; i < gridSide; ++i) {
        for (std::int32_t j = 0; j < gridSide; ++j) {
            const auto along = [gridSide](const int from, const std::int64_t size, const std::int32_t k) {
                return from + static_cast<int>((size * k) / std::max(gridSide - 1, 1));
            };
            view.samples.push_back(Sample(shape, {along(grown.GetX(), grown.GetWidth(), i),
                                                  along(grown.GetY(), grown.GetHeight(), j)}));
        }
    }
    std::vector<VECTOR2I> corners = CornersOf(shape);
    corners.resize(std::min(corners.size(), k_maxCorners));
    for (const VECTOR2I& corner : corners) {
        for (const VECTOR2I& off : {VECTOR2I(k_offNm, k_offNm), VECTOR2I(-k_offNm, k_offNm),
                                    VECTOR2I(k_offNm, -k_offNm), VECTOR2I(-k_offNm, -k_offNm)}) {
            view.samples.push_back(Sample(shape, corner + off));
        }
    }
    return view;
}

} // namespace

std::vector<KicadWallView> ViewWallsAsKicad(BOARD& board, const std::int32_t gridSide)
{
    const PnsCopyItems copy(board);
    std::vector<KicadWallView> views;
    for (const PNS::ITEM* item : copy.GetItemsConst()) {
        if (item->OfKind(PNS::ITEM::SOLID_T)) {
            views.push_back(ViewOf(*item, gridSide));
        } else if (item->OfKind(PNS::ITEM::HOLE_T)) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): the kind is checked first
            const PNS::ITEM* owner = static_cast<const PNS::HOLE*>(item)->ParentPadVia();
            if (owner != nullptr && owner->OfKind(PNS::ITEM::SOLID_T)) {
                views.push_back(ViewOf(*item, gridSide));
            }
        }
    }
    return views;
}

} // namespace perfboard::kicad
