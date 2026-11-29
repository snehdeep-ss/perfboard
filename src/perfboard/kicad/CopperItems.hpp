// CopperItems (M5-T15): one KiCad track, arc or via as the copper model holds it, the model's net index of a
// KiCad item, the stackup the copper takes, and the copper zones with the names the copper gives them, for
// CopperReader and its check (CopperChecks.hpp, which looks KiCad's items up in what was read).
//
// Internal: includes KiCad headers, so only this library's own .cpp files may include it.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/KicadIds.hpp"
#include "perfboard/kicad/PartFrame.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/model/Copper.hpp"

#include <algorithm>
#include <board.h>
#include <board_connected_item.h>
#include <board_design_settings.h>
#include <board_stackup_manager/board_stackup.h>
#include <cstdint>
#include <footprint.h>
#include <layer_ids.h>
#include <lset.h>
#include <map>
#include <optional>
#include <pcb_track.h>
#include <string>
#include <vector>
#include <zone.h>

namespace perfboard::kicad {

// The model's index of a KiCad item's net, by name (the model's nets are sorted by name, BuildModel).
class CopperNets
{
public:
    explicit CopperNets(const model::Board& model) : m_names(&model.GetDesignConst().netNames) {}

    // Nothing for KiCad's net 0 (no net). Throws core::EngineException k_Internal for a net the model hasn't.
    [[nodiscard]] std::optional<model::NetIndex> Of(const BOARD_CONNECTED_ITEM& item) const
    {
        const int code = item.GetNetCode();
        if (code <= 0) {
            return std::nullopt;
        }
        if (const auto known = m_byCode.find(code); known != m_byCode.end()) {
            return known->second;
        }
        const std::string name = ToText(item.GetNetname());
        const auto found = std::ranges::lower_bound(*m_names, name);
        if (found == m_names->end() || *found != name) {
            throw core::EngineException(core::ErrorCode::k_Internal,
                                        "copper read: the model has no net named '" + name + "'");
        }
        const model::NetIndex index{static_cast<std::uint32_t>(found - m_names->begin())};
        m_byCode.emplace(code, index);
        return index;
    }

private:
    const std::vector<std::string>* m_names;
    mutable std::map<int, model::NetIndex> m_byCode; // a cache: a net's name is looked up once
};

[[nodiscard]] inline model::CopperSegment SegmentOf(const PCB_TRACK& track, const CopperNets& nets)
{
    return {ToModelPoint(track.GetStart()), ToModelPoint(track.GetEnd()), core::Nm(track.GetWidth()),
            static_cast<std::int32_t>(track.GetLayer()), nets.Of(track)};
}

[[nodiscard]] inline model::CopperArc ArcOf(const PCB_ARC& arc, const CopperNets& nets)
{
    return {ToModelPoint(arc.GetStart()),
            ToModelPoint(arc.GetMid()),
            ToModelPoint(arc.GetEnd()),
            ToModelPoint(arc.GetCenter()),
            core::Nm(arc.GetWidth()),
            static_cast<std::int32_t>(arc.GetLayer()),
            nets.Of(arc)};
}

// A via's diameter is its largest on any of its copper layers (KiCad 9 can give each layer its own).
[[nodiscard]] inline model::CopperVia ViaOf(const PCB_VIA& via, const CopperNets& nets)
{
    int diameter = 0;
    for (const PCB_LAYER_ID layer : via.GetLayerSet().CuStack()) {
        diameter = std::max(diameter, via.GetWidth(layer));
    }
    model::ViaKind kind = model::ViaKind::k_Through;
    switch (via.GetViaType()) {
    case VIATYPE::BLIND:
        kind = model::ViaKind::k_Blind;
        break;
    case VIATYPE::BURIED:
        kind = model::ViaKind::k_Buried;
        break;
    case VIATYPE::MICROVIA:
        kind = model::ViaKind::k_Micro;
        break;
    case VIATYPE::THROUGH:
    case VIATYPE::NOT_DEFINED:
        break;
    }
    return {ToModelPoint(via.GetPosition()),
            core::Nm(diameter),
            core::Nm(via.GetDrillValue()),
            static_cast<std::int32_t>(via.TopLayer()),
            static_cast<std::int32_t>(via.BottomLayer()),
            kind,
            nets.Of(via)};
}

// The stackup the copper takes (model::Stackup), and why it isn't the board's own when it isn't: the board's
// own when it has one that lists exactly the board's copper layers in order; else KiCad's default for its
// number of copper layers (BuildDefaultStackupList, as BOARD::GetStackupOrDefault builds it for a board with
// none). A file's stackup section can be empty (KiCad then marks the board as having a stackup with no
// layer) or name other layers than the board's: neither may stop the engine.
struct StackupInUse
{
    BOARD_STACKUP stack;
    std::string whyAssumed; // empty: the board's own
};

[[nodiscard]] inline StackupInUse FindStackupInUse(const BOARD& board)
{
    const BOARD_DESIGN_SETTINGS& settings = board.GetDesignSettings();
    const auto kicadDefault = [&](std::string why) {
        StackupInUse used{BOARD_STACKUP(), std::move(why)};
        used.stack.BuildDefaultStackupList(&settings, board.GetCopperLayerCount());
        return used;
    };
    if (!settings.m_HasStackup) {
        return kicadDefault("the board has no stackup of its own");
    }
    const BOARD_STACKUP& own = settings.GetStackupDescriptor();
    std::vector<PCB_LAYER_ID> ownCopper;
    for (const BOARD_STACKUP_ITEM* item : own.GetList()) {
        if (item->GetBrdLayerId() != UNDEFINED_LAYER && IsCopperLayer(item->GetBrdLayerId())) {
            ownCopper.push_back(item->GetBrdLayerId());
        }
    }
    const LSEQ boardCopper = board.GetEnabledLayers().CuStack();
    if (ownCopper != std::vector<PCB_LAYER_ID>(boardCopper.begin(), boardCopper.end())) {
        return kicadDefault("the board's stackup does not list its copper layers");
    }
    return {own, std::string()};
}

// Every copper zone (not a rule area) in KiCad's list order, the board's first, then each footprint's, with
// the name the copper gives it: KiCad's ID, or, for a later zone with an ID an earlier one has, that ID with
// "#2", "#3", ... KiCad's loader repairs repeated IDs of the board's own zones only, so two zones of one
// footprint (or of two footprints) can share one; the copper keeps both. Returns how many were renamed.
template <typename TVisit> std::int64_t ForEachCopperZone(const BOARD& board, const TVisit& visit)
{
    std::map<std::string, std::int64_t> seen;
    std::int64_t renamed = 0;
    const auto one = [&](const ZONE& zone) {
        if (zone.GetIsRuleArea()) {
            return;
        }
        const std::string id = IdText(zone.m_Uuid);
        const std::int64_t times = ++seen[id];
        renamed += times > 1 ? 1 : 0;
        visit(zone, times > 1 ? id + "#" + std::to_string(times) : id);
    };
    for (const ZONE* zone : board.Zones()) {
        one(*zone);
    }
    for (const FOOTPRINT* footprint : board.Footprints()) {
        for (const ZONE* zone : footprint->Zones()) {
            one(*zone);
        }
    }
    return renamed;
}

} // namespace perfboard::kicad
