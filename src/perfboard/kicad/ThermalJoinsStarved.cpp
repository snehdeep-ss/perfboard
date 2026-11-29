// License: GPL-3.0-or-later (links KiCad).
//
// ThermalJoins (M7b-T10b), the second half: FindStarvedPads, KiCad's DRC's own spoke count
// (drc_test_provider_zone_connections.cpp, testZoneLayer, lines 61 to 312), step for step, on the joins only.
// The "isolated islands" it reads are worked out as KiCad's DRC cache does (drc_cache_generator.cpp, lines
// 305 to 328). ThermalJoins.hpp says what it gives.

#include "perfboard/core/Contracts.hpp"
#include "perfboard/kicad/KicadIds.hpp"
#include "perfboard/kicad/ModelOrder.hpp"
#include "perfboard/kicad/ThermalJoins.hpp"

#include <algorithm>
#include <base_units.h>
#include <board.h>
#include <board_connected_item.h>
#include <board_design_settings.h>
#include <connectivity/connectivity_data.h>
#include <cstddef>
#include <cstdint>
#include <drc/drc_engine.h>
#include <footprint.h>
#include <geometry/approximation.h>
#include <geometry/shape_line_chain.h>
#include <geometry/shape_poly_set.h>
#include <layer_ids.h>
#include <lset.h>
#include <map>
#include <memory>
#include <optional>
#include <pad.h>
#include <pcb_shape.h>
#include <pcb_track.h>
#include <span>
#include <vector>
#include <zone.h>

namespace perfboard::kicad {

namespace {

using IslandsMap = std::map<ZONE*, std::map<PCB_LAYER_ID, ISOLATED_ISLANDS>>;

// The zones KiCad's DRC checks for thermal reliefs, in its order: its copper zones (drc_cache_generator.cpp,
// lines 113 to 150: the board's, then each footprint's; no rule area; on a copper layer of the board) without
// the teardrops (drc_test_provider_zone_connections.cpp, line 330).
std::vector<ZONE*> DrcPours(BOARD& board)
{
    const LSET copper = LSET::AllCuMask(board.GetCopperLayerCount());
    std::vector<ZONE*> all(board.Zones().begin(), board.Zones().end());
    for (FOOTPRINT* part : board.Footprints()) {
        all.insert(all.end(), part->Zones().begin(), part->Zones().end());
    }
    std::vector<ZONE*> pours;
    for (ZONE* zone : all) {
        if (!zone->GetIsRuleArea() && (zone->GetLayerSet() & copper).any() && !zone->IsTeardropArea()) {
            pours.push_back(zone);
        }
    }
    return pours;
}

// Each board zone's bits of pour that join only one item, per layer, as KiCad's DRC cache works them out
// before its checks (drc_cache_generator.cpp, lines 305 to 328): the board's own zones (not a footprint's),
// no rule area, teardrop or copper thieving, every layer. The connectivity is not rebuilt: it is up to date
// after a load or an import (ThermalJoins.hpp).
IslandsMap IsolatedIslands(BOARD& board)
{
    IslandsMap islands;
    for (ZONE* zone : board.Zones()) {
        if (!zone->GetIsRuleArea() && !zone->IsTeardropArea() && !zone->IsCopperThieving()) {
            for (const PCB_LAYER_ID layer : zone->GetLayerSet().Seq()) {
                islands[zone][layer] = ISOLATED_ISLANDS();
            }
        }
    }
    board.GetConnectivity()->FillIsolatedIslandsMap(islands, /* aConnectivityAlreadyRebuilt */ true);
    return islands;
}

// The pour's single-connection outlines on `layer` (empty if KiCad keeps none for it: a footprint's zone).
std::span<const int> SingleConnectionOutlines(const IslandsMap& islands, ZONE* pour, const PCB_LAYER_ID layer)
{
    const auto zone = islands.find(pour);
    if (zone == islands.end()) {
        return {};
    }
    const auto onLayer = zone->second.find(layer);
    if (onLayer == zone->second.end()) {
        return {};
    }
    return onLayer->second.m_SingleConnectionOutlines;
}

// What one pour's check of one pad on one layer counts.
struct SpokeCount
{
    std::int32_t asked = 0;
    std::int32_t found = 0;
    std::int32_t onIsland = 0;
};

// The spokes where the pour's fill crosses the pad grown by half the gap, two crossings a spoke, set apart
// for the outlines that join only one item (testZoneLayer, lines 125 to 170).
void CountCrossings(const SHAPE_POLY_SET& fill, const SHAPE_LINE_CHAIN& padOutline,
                    const std::span<const int> singleConnection, SpokeCount& count)
{
    BOX2I padBox(padOutline.BBox()); // KiCad's Intersect takes it as not const
    for (int k = 0; k < fill.OutlineCount(); ++k) {
        std::vector<SHAPE_LINE_CHAIN::INTERSECTION> hits;
        fill.COutline(k).Intersect(padOutline, hits, true, &padBox);
        std::vector<VECTOR2I> unique;
        for (const SHAPE_LINE_CHAIN::INTERSECTION& hit : hits) {
            if (std::ranges::find(unique, hit.p) == unique.end()) {
                unique.push_back(hit.p);
            }
        }
        if (unique.size() < 2) {
            continue;
        }
        const auto spokes = static_cast<std::int32_t>(unique.size() / 2);
        if (std::ranges::find(singleConnection, k) != singleConnection.end()) {
            count.onIsland += spokes;
        } else {
            count.found += spokes;
        }
    }
}

// The tracks and drawn shapes of the pad's net that run from inside the grown pad out into the fill: KiCad
// counts each as a spoke (testZoneLayer, lines 222 to 265).
std::int32_t CountDrawnSpokes(BOARD& board, const PAD& pad, const ZONE& pour, const PCB_LAYER_ID layer,
                              const SHAPE_LINE_CHAIN& padOutline)
{
    const std::shared_ptr<CONNECTIVITY_DATA> connectivity = board.GetConnectivity();
    const std::shared_ptr<SHAPE_POLY_SET>& fill = pour.GetFilledPolysList(layer);
    std::int32_t spokes = 0;
    for (const PCB_TRACK* track : connectivity->GetConnectedTracks(&pad)) {
        if (padOutline.PointInside(track->GetStart())) {
            spokes += fill->Collide(track->GetEnd()) ? 1 : 0;
        } else if (padOutline.PointInside(track->GetEnd())) {
            spokes += fill->Collide(track->GetStart()) ? 1 : 0;
        }
    }
    for (BOARD_CONNECTED_ITEM* item : connectivity->GetConnectedItems(&pad, EXCLUDE_ZONES)) {
        if (item->Type() != PCB_SHAPE_T) { // KiCad's dynamic_cast to PCB_SHAPE, told apart by its type
            continue;
        }
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): the type is checked above.
        const auto* shape = static_cast<const PCB_SHAPE*>(item);
        if (!shape->IsOnLayer(layer)) {
            continue;
        }
        const std::vector<VECTOR2I> points = shape->GetConnectionPoints();
        const auto inside =
            std::ranges::find_if(points, [&](const VECTOR2I& p) { return padOutline.PointInside(p); });
        if (inside == points.end()) {
            continue;
        }
        const bool reaches =
            std::ranges::any_of(points, [&](const VECTOR2I& p) { return p != *inside && fill->Collide(p); });
        spokes += reaches ? 1 : 0;
    }
    return spokes;
}

// KiCad's DRC's check of one pad in one pour on one layer (testZoneLayer, lines 95 to 309): the count if it
// reports the pad as starved, else nothing.
std::optional<SpokeCount> CheckPadInPour(BOARD& board, const PAD& pad, ZONE& pour, const PCB_LAYER_ID layer,
                                         const IslandsMap& islands)
{
    if (pad.GetNetCode() != pour.GetNetCode() || pad.GetNetCode() <= 0 ||
        !pad.GetBoundingBox().Intersects(pour.GetBoundingBox()) || !pad.FlashLayer(layer)) {
        return std::nullopt;
    }
    DRC_ENGINE& drc = *board.GetDesignSettings().m_DRCEngine;
    if (drc.EvalZoneConnection(&pad, &pour, layer).m_ZoneConnection != ZONE_CONNECTION::THERMAL) {
        return std::nullopt;
    }
    const DRC_CONSTRAINT rule = drc.EvalRules(MIN_RESOLVED_SPOKES_CONSTRAINT, &pad, &pour, layer);
    SpokeCount count;
    count.asked = rule.m_Value.Min();
    if (rule.GetSeverity() == RPT_SEVERITY_IGNORE || count.asked <= 0) {
        return std::nullopt;
    }
    const int midGap = drc.EvalRules(THERMAL_RELIEF_GAP_CONSTRAINT, &pad, &pour, layer).m_Value.Min() / 2;
    SHAPE_POLY_SET padPolygon;
    pad.TransformShapeToPolygon(padPolygon, layer, midGap, ARC_LOW_DEF, ERROR_OUTSIDE);
    const SHAPE_LINE_CHAIN& padOutline = padPolygon.COutline(0);
    CountCrossings(*pour.GetFilledPolysList(layer), padOutline,
                   SingleConnectionOutlines(islands, &pour, layer), count);
    if (count.found == 0 && count.onIsland == 0) {
        return std::nullopt; // not joined at all
    }
    // A custom pad with its own spoke lines asks for that many; drawn spokes and islands aren't looked at
    // (lines 175 to 217).
    std::int32_t custom = 0;
    if (pad.GetShape(layer) == PAD_SHAPE::CUSTOM) {
        custom = static_cast<std::int32_t>(
            std::ranges::count_if(pad.GetPrimitives(layer), [](const std::shared_ptr<PCB_SHAPE>& primitive) {
                return primitive->IsProxyItem() && primitive->GetShape() == SHAPE_T::SEGMENT;
            }));
    }
    if (custom > 0) {
        count.asked = custom;
        return count.found < custom ? std::optional<SpokeCount>(count) : std::nullopt;
    }
    if (count.found >= count.asked) {
        return std::nullopt;
    }
    count.found += CountDrawnSpokes(board, pad, pour, layer, padOutline);
    if (count.found ==
        0) { // joined only to such bits of pour: left to the connectivity check (lines 267 to 277)
        count.found = count.onIsland;
        count.onIsland = 0;
    }
    return count.found < count.asked ? std::optional<SpokeCount>(count) : std::nullopt;
}

} // namespace

std::vector<StarvedPad> FindStarvedPads(BOARD& board, const model::Board& model,
                                        const std::span<const ThermalJoin> joins)
{
    std::vector<StarvedPad> starved;
    if (joins.empty()) {
        return starved;
    }
    PB_ASSERT_ALWAYS(board.GetDesignSettings().m_DRCEngine != nullptr,
                     "FindStarvedPads: the board has no DRC engine (BoardLoader makes one)");
    const std::vector<const PAD*> pads = PadsInModelOrder(board);
    PB_ASSERT_ALWAYS(pads.size() == model.PadCount(), "FindStarvedPads: the model is not this board's");
    const std::vector<ZONE*> pours = DrcPours(board);
    const IslandsMap islands = IsolatedIslands(board);
    for (const ThermalJoin& join : joins) {
        PB_ASSERT_ALWAYS(join.pad.value < pads.size(), "FindStarvedPads: a join's pad is not on this board");
        const PAD& pad = *pads[join.pad.value];
        const auto layer = static_cast<PCB_LAYER_ID>(join.layer);
        for (ZONE* pour : pours) {
            if (!pour->GetLayerSet().Contains(layer)) {
                continue;
            }
            const std::optional<SpokeCount> count = CheckPadInPour(board, pad, *pour, layer, islands);
            if (count) {
                starved.push_back({join.pad, join.layer, IdText(pad.m_Uuid), IdText(pour->m_Uuid),
                                   count->asked, count->found, count->onIsland});
                break; // each pad and layer once, the first pour that reports it
            }
        }
    }
    return starved;
}

} // namespace perfboard::kicad
