// License: GPL-3.0-or-later (links KiCad).
//
// ThermalJoins (M7b-T10b): ReadThermalJoins, the pads a pour of their own net joins by a thermal relief, as
// KiCad's zone filler picks them (zone_filler.cpp, knockoutThermalReliefs, about lines 2108 to 2280). The
// starved check is in ThermalJoinsStarved.cpp. ThermalJoins.hpp says what both give.

#include "perfboard/kicad/ThermalJoins.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/kicad/ModelOrder.hpp"

#include <algorithm>
#include <board.h>
#include <board_design_settings.h>
#include <cstddef>
#include <cstdint>
#include <drc/drc_engine.h>
#include <drc/drc_item.h>
#include <footprint.h>
#include <geometry/shape_poly_set.h>
#include <layer_ids.h>
#include <lset.h>
#include <memory>
#include <optional>
#include <pad.h>
#include <pcb_shape.h>
#include <utility>
#include <vector>
#include <zone.h>

namespace perfboard::kicad {

namespace {

// A pour on one copper layer, with its smoothed outline there (what KiCad's filler starts a fill from and
// tests a pad against).
struct PourLayer
{
    const ZONE* pour = nullptr; // never null
    SHAPE_POLY_SET outline;
};

// The pours as KiCad lists them (the board's, then each footprint's): copper zones with a net, not rule areas
// and not teardrops. KiCad's filler makes no thermal relief for any other zone.
std::vector<const ZONE*> PoursInKicadOrder(BOARD& board)
{
    std::vector<const ZONE*> all(board.Zones().begin(), board.Zones().end());
    for (const FOOTPRINT* part : board.Footprints()) {
        all.insert(all.end(), part->Zones().begin(), part->Zones().end());
    }
    std::vector<const ZONE*> pours;
    for (const ZONE* zone : all) {
        if (!zone->GetIsRuleArea() && !zone->IsTeardropArea() && zone->GetNetCode() > 0) {
            pours.push_back(zone);
        }
    }
    return pours;
}

// The board's copper layers, by KiCad's layer number ascending.
std::vector<PCB_LAYER_ID> CopperLayersAscending(const BOARD& board)
{
    std::vector<PCB_LAYER_ID> layers;
    for (const PCB_LAYER_ID layer : LSET::AllCuMask(board.GetCopperLayerCount()).Seq()) {
        layers.push_back(layer);
    }
    std::ranges::sort(layers);
    return layers;
}

// For each of `layers`, the pours on it with their smoothed outline there, in KiCad's order.
std::vector<std::vector<PourLayer>> PoursByLayer(BOARD& board, const std::vector<PCB_LAYER_ID>& layers)
{
    const std::vector<const ZONE*> pours = PoursInKicadOrder(board);
    std::vector<std::vector<PourLayer>> byLayer(layers.size());
    for (std::size_t i = 0; i < layers.size(); ++i) {
        for (const ZONE* pour : pours) {
            if (!pour->IsOnLayer(layers[i])) {
                continue;
            }
            PourLayer one{pour, {}};
            if (pour->BuildSmoothedPoly(one.outline, layers[i], nullptr) && one.outline.OutlineCount() > 0) {
                byLayer[i].push_back(std::move(one));
            }
        }
    }
    return byLayer;
}

// Whether KiCad's filler joins `pad` to `pour` on `layer` by a thermal relief (knockoutThermalReliefs: the
// same net, no "no zone join" override, not backdrilled, the rules say thermal, the pad can flash there, and
// its shape touches the pour).
bool IsThermalJoin(const PAD& pad, const PourLayer& pour, const PCB_LAYER_ID layer, DRC_ENGINE& drc)
{
    if (pad.GetNetCode() != pour.pour->GetNetCode() || !pad.IsOnLayer(layer) ||
        pad.GetZoneLayerOverride(layer) == ZLO_FORCE_NO_ZONE_CONNECTION ||
        pad.IsBackdrilledOrPostMachined(layer)) {
        return false;
    }
    if (drc.EvalZoneConnection(&pad, pour.pour, layer).m_ZoneConnection != ZONE_CONNECTION::THERMAL ||
        !pad.FlashLayer(layer, /* aOnlyCheckIfPermitted */ true)) {
        return false;
    }
    const std::shared_ptr<SHAPE> shape = pad.GetEffectiveShape(layer, FLASHING::ALWAYS_FLASHED);
    return pour.outline.Collide(shape.get(), 0);
}

// The custom pad's own spoke lines on `layer` (KiCad's DRC asks for that many spokes), or 0.
std::int32_t CustomSpokeCount(const PAD& pad, const PCB_LAYER_ID layer)
{
    if (pad.GetShape(layer) != PAD_SHAPE::CUSTOM) {
        return 0;
    }
    const auto count =
        std::ranges::count_if(pad.GetPrimitives(layer), [](const std::shared_ptr<PCB_SHAPE>& shape) {
            return shape->IsProxyItem() && shape->GetShape() == SHAPE_T::SEGMENT;
        });
    return static_cast<std::int32_t>(count);
}

// The spokes KiCad's DRC asks of `pad` in `pour` on `layer` (drc_test_provider_zone_connections.cpp,
// testZoneLayer: none when the rule's severity is "ignore" or it asks for none; a custom pad's own spoke
// lines otherwise), or nothing when the DRC can't call this join starved.
std::optional<std::int32_t> SpokesAsked(const PAD& pad, const ZONE& pour, const PCB_LAYER_ID layer,
                                        DRC_ENGINE& drc)
{
    const DRC_CONSTRAINT rule = drc.EvalRules(MIN_RESOLVED_SPOKES_CONSTRAINT, &pad, &pour, layer);
    const int asked = rule.m_Value.Min();
    if (rule.GetSeverity() == RPT_SEVERITY_IGNORE || asked <= 0) {
        return std::nullopt;
    }
    const std::int32_t custom = CustomSpokeCount(pad, layer);
    return custom > 0 ? custom : asked;
}

// One pour's values for a join; folded into `join` (the largest of each) when the pad has one already.
void AddPour(const PAD& pad, const ZONE& pour, const PCB_LAYER_ID layer, DRC_ENGINE& drc,
             std::optional<ThermalJoin>& join, const model::PadIndex padIndex)
{
    const std::optional<std::int32_t> asked = SpokesAsked(pad, pour, layer, drc);
    if (!asked) {
        return;
    }
    const int gap = drc.EvalRules(THERMAL_RELIEF_GAP_CONSTRAINT, &pad, &pour, layer).GetValue().Min();
    const ThermalJoin one{padIndex,
                          static_cast<std::int32_t>(layer),
                          core::Nm(gap),
                          core::Nm(pour.GetMinThickness()),
                          core::Nm(std::max(pour.GetOwnClearance(layer), 0)),
                          *asked};
    if (!join) {
        join = one;
        return;
    }
    join->gapNm = std::max(join->gapNm, one.gapNm);
    join->minWidthNm = std::max(join->minWidthNm, one.minWidthNm);
    join->clearanceNm = std::max(join->clearanceNm, one.clearanceNm);
    join->spokesAsked = std::max(join->spokesAsked, one.spokesAsked);
}

} // namespace

std::vector<ThermalJoin> ReadThermalJoins(BOARD& board, const model::Board& model)
{
    const std::shared_ptr<DRC_ENGINE> drc = board.GetDesignSettings().m_DRCEngine;
    PB_ASSERT_ALWAYS(drc != nullptr, "ReadThermalJoins: the board has no DRC engine (BoardLoader makes one)");
    std::vector<ThermalJoin> joins;
    if (board.GetDesignSettings().GetSeverity(DRCE_STARVED_THERMAL) == RPT_SEVERITY_IGNORE) {
        // The DRC counts no finding the board ignores, unless a custom rule sets its own severity (M5-T5:
        // RunFullDrc reads the rule's first, as KiCad's marker does).
        return joins;
    }
    const std::vector<const PAD*> pads = PadsInModelOrder(board);
    PB_ASSERT_ALWAYS(pads.size() == model.PadCount(), "ReadThermalJoins: the model is not this board's");
    const std::vector<PCB_LAYER_ID> layers = CopperLayersAscending(board);
    const std::vector<std::vector<PourLayer>> byLayer = PoursByLayer(board, layers);
    for (std::uint32_t i = 0; i < pads.size(); ++i) {
        if (pads[i]->GetNetCode() <= 0) {
            continue;
        }
        for (std::size_t k = 0; k < layers.size(); ++k) {
            std::optional<ThermalJoin> join;
            for (const PourLayer& pour : byLayer[k]) {
                if (IsThermalJoin(*pads[i], pour, layers[k], *drc)) {
                    AddPour(*pads[i], *pour.pour, layers[k], *drc, join, model::PadIndex{i});
                }
            }
            if (join) {
                joins.push_back(*join);
            }
        }
    }
    return joins;
}

} // namespace perfboard::kicad
