// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/LayerLimits.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/kicad/DrcRulesFile.hpp"

#include <algorithm>
#include <board.h>
#include <board_design_settings.h>
#include <cstdint>
#include <drc/drc_engine.h>
#include <drc/drc_rule.h>
#include <drc/drc_rule_condition.h>
#include <eda_item_flags.h>
#include <limits>
#include <memory>
#include <netinfo.h>
#include <padstack.h>
#include <pcb_track.h>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::kicad {

namespace {

struct RulesRead
{
    model::RulesFile file = model::RulesFile::k_None;
    std::vector<std::string> placeRules;
};

// The board's rules file as KiCad's DRC engine read it at load (DrcRulesFile). Whether it read: the engine's
// own answer. Its "disallow" rules whose condition names a place, by name.
RulesRead ReadPlaceRules(BOARD& board, DRC_ENGINE& drc)
{
    if (!HasRulesFile(board)) {
        return {};
    }
    if (!drc.RulesValid()) {
        return {model::RulesFile::k_Unreadable, {}};
    }
    RulesRead read{model::RulesFile::k_Read, {}};
    for (const std::shared_ptr<DRC_RULE>& rule : ParseRulesFile(board)) {
        const bool isDisallow = std::ranges::any_of(
            rule->m_Constraints, [](const DRC_CONSTRAINT& c) { return c.m_Type == DISALLOW_CONSTRAINT; });
        if (isDisallow && rule->m_Condition != nullptr &&
            rule->m_Condition->HasGeometryDependentFunctions()) {
            read.placeRules.push_back(rule->m_Name.utf8_string());
        }
    }
    return read;
}

// 100 mm past the board's box (kept inside KiCad's coordinates): no rule area or courtyard reaches it. The
// box is KiCad's of the items on visible layers, so a rule area on a hidden layer could reach further (rare).
VECTOR2I FarPoint(const BOARD& board)
{
    const BOX2I box = board.ComputeBoundingBox();
    const auto past = [](const std::int64_t edge) {
        constexpr std::int64_t k_marginNm = 100'000'000;
        return static_cast<int>(
            std::min<std::int64_t>(edge + k_marginNm, std::numeric_limits<int>::max() / 2));
    };
    return {past(box.GetRight()), past(box.GetBottom())};
}

// True if the board's DRC disallows `item` (`flags`: the kinds asked about) by a rule Loom reads: one that
// isn't a rule area (implicit), doesn't name a place, and isn't set to "ignore".
bool IsDisallowed(DRC_ENGINE& drc, const BOARD_ITEM& item, const int flags)
{
    const DRC_CONSTRAINT constraint = drc.EvalRules(DISALLOW_CONSTRAINT, &item, nullptr, UNDEFINED_LAYER);
    const DRC_RULE* rule = constraint.GetParentRule();
    return (constraint.m_DisallowFlags & flags) != 0 && constraint.GetSeverity() != RPT_SEVERITY_IGNORE &&
           rule != nullptr && !rule->IsImplicit() &&
           (rule->m_Condition == nullptr || !rule->m_Condition->HasGeometryDependentFunctions());
}

// The stand-ins, far from the board, with a net's own sizes on each layer (as Loom would draw them).
struct StandIns
{
    PCB_TRACK track;
    PCB_VIA via;

    StandIns(BOARD& board, const VECTOR2I& far) : track(&board), via(&board)
    {
        track.SetFlags(ROUTER_TRANSIENT); // as PNS's stand-ins: never cached
        track.SetStart(far);
        track.SetEnd(far);
        via.SetFlags(ROUTER_TRANSIENT);
        via.SetViaType(VIATYPE::THROUGH);
        via.SetLayerPair(F_Cu, B_Cu);
        via.SetPosition(far);
    }
};

// One net's limits: each open layer's track asked about, then a through via (as a via, then as its hole).
std::pair<std::uint64_t, bool> NetLimits(DRC_ENGINE& drc, StandIns& items, const model::RoutingFacts& facts,
                                         const model::NetIndex net, const std::uint64_t open)
{
    std::uint64_t trackLayers = open;
    for (std::size_t i = 0; i < facts.copperLayers.size(); ++i) {
        const std::uint64_t bit = std::uint64_t{1} << static_cast<unsigned>(facts.copperLayers[i].number);
        items.track.SetLayer(static_cast<PCB_LAYER_ID>(facts.copperLayers[i].number));
        items.track.SetWidth(static_cast<int>(facts.SizesFor(net, i).trackWidth.GetValue()));
        if ((open & bit) != 0 && IsDisallowed(drc, items.track, DRC_DISALLOW_TRACKS)) {
            trackLayers &= ~bit;
        }
    }
    const model::NetSizes& viaSizes = facts.SizesFor(net, 0); // as ImportSizes gives it from F.Cu
    items.via.SetWidth(PADSTACK::ALL_LAYERS,
                       static_cast<int>(viaSizes.viaDiameter.GetValue())); // a through via
    items.via.SetDrill(static_cast<int>(viaSizes.viaDrill.GetValue()));
    bool canHaveVias = !IsDisallowed(drc, items.via, DRC_DISALLOW_VIAS);
    items.via.SetFlags(HOLE_PROXY); // its hole, as KiCad's disallow check asks about a hole
    canHaveVias = canHaveVias && !IsDisallowed(drc, items.via, DRC_DISALLOW_HOLES);
    items.via.ClearFlags(HOLE_PROXY);
    return {trackLayers, canHaveVias};
}

} // namespace

LayerLimits ReadLayerLimits(BOARD& board, const model::Board& model, const model::RoutingFacts& facts)
{
    const std::shared_ptr<DRC_ENGINE> drc = board.GetDesignSettings().m_DRCEngine;
    PB_ASSERT_ALWAYS(drc != nullptr, "ReadLayerLimits: the board has no DRC engine (BoardLoader makes one)");
    LayerLimits limits;
    RulesRead rules = ReadPlaceRules(board, *drc);
    limits.rulesFile = rules.file;
    limits.placeRules = std::move(rules.placeRules);
    const std::uint64_t open = model::OpenLayerMask(facts.copperLayers);
    StandIns items(board, FarPoint(board));
    limits.netTrackLayers.reserve(model.NetCount());
    limits.netCanHaveVias.reserve(model.NetCount());
    const std::vector<std::string>& names = model.GetDesignConst().netNames;
    for (std::uint32_t i = 0; i < names.size(); ++i) {
        NETINFO_ITEM* net = board.FindNet(wxString::FromUTF8(names[i]));
        PB_ASSERT_ALWAYS(net != nullptr, "ReadLayerLimits: a model net isn't on the board");
        items.track.SetNet(net);
        items.via.SetNet(net);
        const auto [trackLayers, canHaveVias] = NetLimits(*drc, items, facts, model::NetIndex{i}, open);
        limits.netTrackLayers.push_back(trackLayers);
        limits.netCanHaveVias.push_back(canHaveVias ? 1 : 0);
    }
    return limits;
}

} // namespace perfboard::kicad
