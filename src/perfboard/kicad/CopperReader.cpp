// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/CopperReader.hpp"

#include "perfboard/kicad/CopperItems.hpp"
#include "perfboard/kicad/KicadIds.hpp"
#include "perfboard/kicad/PartFrame.hpp"
#include "perfboard/kicad/TrackData.hpp"
#include "perfboard/model/CopperBuilder.hpp"

#include <board.h>
#include <board_design_settings.h>
#include <board_stackup_manager/board_stackup.h>
#include <footprint.h>
#include <geometry/shape_arc.h>
#include <geometry/shape_poly_set.h>
#include <layer_ids.h>
#include <lset.h>
#include <memory>
#include <optional>
#include <pcb_track.h>
#include <string>
#include <utility>
#include <vector>
#include <zone.h>

namespace perfboard::kicad {

namespace {

// The copper layers of the stackup in use (FindStackupInUse) and, under each, the items on no layer (the
// dielectrics), as BOARD_STACKUP::GetLayerDistance walks them: solder mask, paste and silk have layers of
// their own and don't count; nothing under the last copper layer counts.
model::Stackup ReadStackup(const BOARD& board)
{
    const StackupInUse used = FindStackupInUse(board);
    model::Stackup out;
    out.isAssumed = !used.whyAssumed.empty();
    out.whyAssumed = used.whyAssumed;
    for (const BOARD_STACKUP_ITEM* item : used.stack.GetList()) {
        std::int64_t thickness = 0;
        for (int sublayer = 0; sublayer < item->GetSublayersCount(); ++sublayer) {
            thickness += item->GetThickness(sublayer);
        }
        const PCB_LAYER_ID layer = item->GetBrdLayerId();
        if (layer != UNDEFINED_LAYER && IsCopperLayer(layer)) {
            out.layers.push_back(
                {static_cast<std::int32_t>(layer), CopperLayerName(layer), core::Nm(thickness), core::Nm(0)});
        } else if (layer == UNDEFINED_LAYER && !out.layers.empty()) {
            out.layers.back().dielectricBelow += core::Nm(thickness);
        }
    }
    if (!out.layers.empty()) {
        out.layers.back().dielectricBelow = core::Nm(0);
    }
    return out;
}

std::vector<model::Point> PointsOf(const SHAPE_LINE_CHAIN& chain)
{
    std::vector<model::Point> points;
    points.reserve(static_cast<std::size_t>(chain.PointCount()));
    for (int k = 0; k < chain.PointCount(); ++k) {
        points.push_back(ToModelPoint(chain.CPoint(k)));
    }
    return points;
}

// The zone's fill on each of its copper layers that has fill copper (a zone saved unfilled has none until a
// refill), each polygon as its outline then its holes, in KiCad's order. A layer the stackup hasn't is left
// out (CheckCopper reports it).
std::vector<model::FillInput> ReadFills(const ZONE& zone, const model::Stackup& stackup)
{
    std::vector<model::FillInput> fills;
    for (const PCB_LAYER_ID layer : zone.GetLayerSet().CuStack()) {
        if (!zone.HasFilledPolysForLayer(layer) || !model::StackIndexOf(stackup, layer)) {
            continue;
        }
        const std::shared_ptr<SHAPE_POLY_SET> polys = zone.GetFilledPolysList(layer);
        if (polys->OutlineCount() == 0) {
            continue; // KiCad keeps an empty set for every layer of an unfilled zone: no copper
        }
        model::FillInput& fill = fills.emplace_back();
        fill.layer = static_cast<std::int32_t>(layer);
        for (int i = 0; i < polys->OutlineCount(); ++i) {
            std::vector<std::vector<model::Point>>& polygon = fill.polygons.emplace_back();
            polygon.push_back(PointsOf(polys->COutline(i)));
            for (int h = 0; h < polys->HoleCount(i); ++h) {
                polygon.push_back(PointsOf(polys->CHole(i, h)));
            }
        }
    }
    return fills;
}

model::ZoneInput ReadZone(const ZONE& zone, std::string name, const model::Stackup& stackup,
                          const CopperNets& nets)
{
    return {{std::move(name), ToText(zone.GetZoneName()), nets.Of(zone),
             static_cast<std::int32_t>(zone.GetAssignedPriority()), zone.IsTeardropArea(),
             zone.GetParentFootprint() != nullptr},
            ReadFills(zone, stackup)};
}

} // namespace

model::Copper ReadCopper(const BOARD& board, const model::Board& model, const bool areFillsStale)
{
    const CopperNets nets(model);
    model::CopperBuilder builder(model.NetCount());
    builder.SetFillsStale(areFillsStale);
    const model::Stackup stackup = ReadStackup(board);
    builder.SetStackup(stackup);
    const int maxError = board.GetDesignSettings().m_MaxError;
    const auto isInStack = [&stackup](const PCB_LAYER_ID layer) {
        return model::StackIndexOf(stackup, layer).has_value();
    };
    for (const PCB_TRACK* track : board.Tracks()) {
        // An item on a layer the stackup hasn't is left out: CheckCopper reports it as not found.
        if (track->Type() == PCB_VIA_T) {
            // The type is checked first, as KiCad does (CODING_STANDARD §9.1).
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast)
            const auto& via = static_cast<const PCB_VIA&>(*track);
            if (isInStack(via.TopLayer()) && isInStack(via.BottomLayer())) {
                builder.AddVia(ViaOf(via, nets));
            }
        } else if (!isInStack(track->GetLayer())) {
            continue;
        } else if (track->Type() == PCB_ARC_T) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): type checked as above
            const auto& arc = static_cast<const PCB_ARC&>(*track);
            const SHAPE_ARC shape(arc.GetStart(), arc.GetMid(), arc.GetEnd(), 0);
            builder.AddArc({ArcOf(arc, nets), PointsOf(shape.ConvertToPolyline(maxError))});
        } else {
            builder.AddSegment(SegmentOf(*track, nets));
        }
    }
    static_cast<void>(ForEachCopperZone(board, [&](const ZONE& zone, const std::string& name) {
        builder.AddZone(ReadZone(zone, name, stackup, nets));
    }));
    return builder.Build();
}

} // namespace perfboard::kicad
