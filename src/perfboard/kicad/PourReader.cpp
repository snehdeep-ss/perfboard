// License: GPL-3.0-or-later (links KiCad).
//
// PourReader (L1-V2): PourReader.hpp says what is read and why.

#include "perfboard/kicad/PourReader.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/kicad/KicadIds.hpp"

#include <algorithm>
#include <board.h>
#include <board_connected_item.h>
#include <board_design_settings.h>
#include <connectivity/connectivity_algo.h>
#include <connectivity/connectivity_data.h>
#include <connectivity/connectivity_items.h>
#include <cstddef>
#include <cstdint>
#include <drc/drc_engine.h>
#include <geometry/shape_line_chain.h>
#include <geometry/shape_poly_set.h>
#include <kiid.h>
#include <layer_ids.h>
#include <map>
#include <memory>
#include <netinfo.h>
#include <optional>
#include <pcb_track.h>
#include <string>
#include <tuple>
#include <unordered_map>
#include <utility>
#include <vector>
#include <zone.h>

namespace perfboard::kicad {

namespace {

std::vector<model::Point> RingOf(const SHAPE_LINE_CHAIN& chain)
{
    std::vector<model::Point> ring;
    ring.reserve(static_cast<std::size_t>(chain.PointCount()));
    for (int i = 0; i < chain.PointCount(); ++i) {
        const VECTOR2I& p = chain.CPoint(i);
        ring.push_back({core::Nm(p.x), core::Nm(p.y)});
    }
    return ring;
}

// The zone's pours, one per copper layer of `facts` it is on and has an outline on.
void AddPours(const ZONE& zone, const model::NetIndex net, const model::RoutingFacts& facts,
              model::PourFacts& pours)
{
    for (std::size_t i = 0; i < facts.copperLayers.size(); ++i) {
        const auto layer = static_cast<PCB_LAYER_ID>(facts.copperLayers[i].number);
        SHAPE_POLY_SET outline;
        if (!zone.IsOnLayer(layer) || !zone.BuildSmoothedPoly(outline, layer, nullptr) ||
            outline.OutlineCount() == 0) {
            continue;
        }
        model::Pour pour;
        pour.net = net;
        pour.layer = i;
        for (int o = 0; o < outline.OutlineCount(); ++o) {
            pour.rings.push_back(RingOf(outline.COutline(o)));
            for (int h = 0; h < outline.HoleCount(o); ++h) {
                pour.rings.push_back(RingOf(outline.CHole(o, h)));
            }
        }
        std::erase_if(pour.rings, [](const std::vector<model::Point>& ring) { return ring.size() < 3; });
        if (pour.rings.empty()) {
            continue;
        }
        pour.priority = static_cast<std::int32_t>(zone.GetAssignedPriority());
        pour.clearanceNm = core::Nm(std::max(zone.GetOwnClearance(layer), 0));
        pour.minWidthNm = core::Nm(std::max(zone.GetMinThickness(), 0)); // a broken file can't stop a route
        pours.pours.push_back(std::move(pour));
    }
}

// The smallest track width KiCad's DRC allows `net` (the header): asked of a track of the net on each layer.
core::Nm LeastTrackWidth(BOARD& board, PCB_TRACK& probe, NETINFO_ITEM* const net,
                         const model::RoutingFacts& facts, DRC_ENGINE& drc)
{
    int least = board.GetDesignSettings().m_TrackMinWidth;
    probe.SetNet(net);
    for (const model::CopperLayer& copper : facts.copperLayers) {
        const auto layer = static_cast<PCB_LAYER_ID>(copper.number);
        probe.SetLayer(layer);
        const DRC_CONSTRAINT rule = drc.EvalRules(TRACK_WIDTH_CONSTRAINT, &probe, nullptr, layer);
        if (rule.GetValue().HasMin()) {
            least = std::max(least, rule.GetValue().Min());
        }
    }
    return core::Nm(std::max(least, 0));
}

} // namespace

model::PourFacts ReadPours(BOARD& board, const model::Board& model, const model::RoutingFacts& facts)
{
    const std::shared_ptr<DRC_ENGINE> drc = board.GetDesignSettings().m_DRCEngine;
    PB_ASSERT_ALWAYS(drc != nullptr, "ReadPours: the board has no DRC engine (BoardLoader makes one)");
    const std::vector<std::string>& netNames = model.GetDesignConst().netNames;
    std::unordered_map<std::string, std::uint32_t> netOf; // asked by key only, never walked
    for (std::uint32_t i = 0; i < netNames.size(); ++i) {
        netOf.emplace(netNames[i], i);
    }
    model::PourFacts pours;
    for (const ZONE* zone : board.Zones()) {
        if (zone->GetIsRuleArea() || zone->IsTeardropArea() || zone->GetNetCode() <= 0 ||
            zone->GetPadConnection() == ZONE_CONNECTION::NONE) {
            continue;
        }
        const auto found = netOf.find(ToText(zone->GetNetname()));
        PB_ASSERT_ALWAYS(found != netOf.end(), "ReadPours: a pour of a net the model doesn't know");
        AddPours(*zone, model::NetIndex{found->second}, facts, pours);
    }
    pours.netMinTrackWidthNm.reserve(netNames.size());
    // One dummy track for every net, made while KiCad draws nil IDs (as the scoped DRC does), so reading the
    // pours draws no item ID from KiCad's seeded generator: the next IDs a route's import draws stay as they
    // were.
    std::optional<PCB_TRACK> probe;
    {
        const KIID_NIL_SET_RESET nilIds;
        probe.emplace(&board);
    }
    const core::Nm boardLeast(std::max(board.GetDesignSettings().m_TrackMinWidth, 0));
    for (const std::string& name : netNames) {
        NETINFO_ITEM* const net = board.FindNet(wxString::FromUTF8(name));
        pours.netMinTrackWidthNm.push_back(net != nullptr ? LeastTrackWidth(board, *probe, net, facts, *drc)
                                                          : boardLeast);
    }
    model::CheckPourFacts(pours, facts.copperLayers.size(), model.NetCount());
    return pours;
}

std::vector<std::uint8_t> FindPourJoinedVias(BOARD& board, const std::span<const TrackData> vias)
{
    std::map<std::tuple<std::string, int, int>, const PCB_VIA*> onBoard; // asked by key only
    for (const PCB_TRACK* track : board.Tracks()) {
        if (track->Type() == PCB_VIA_T) {
            const VECTOR2I at = track->GetStart();
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): KiCad's Type() checked above.
            const auto* const via = static_cast<const PCB_VIA*>(track);
            onBoard.emplace(std::tuple(ToText(track->GetNetname()), at.x, at.y), via);
        }
    }
    std::vector<const PCB_VIA*> ours; // the asked vias found on the board
    for (const TrackData& via : vias) {
        const auto found = onBoard.find(std::tuple(via.net, static_cast<int>(via.start.x.GetValue()),
                                                   static_cast<int>(via.start.y.GetValue())));
        ours.push_back(found != onBoard.end() ? found->second : nullptr);
    }
    const auto isOurs = [&ours](const BOARD_CONNECTED_ITEM* item) {
        return std::ranges::find(ours, item) != ours.end();
    };
    CN_CONNECTIVITY_ALGO& algo = *board.GetConnectivity()->GetConnectivityAlgo();
    std::vector<std::uint8_t> isJoined;
    isJoined.reserve(vias.size());
    for (const PCB_VIA* const via : ours) {
        if (via == nullptr) {
            isJoined.push_back(0); // not on the board: not joined
            continue;
        }
        bool isToNet = false;
        for (const CN_ITEM* item : algo.ItemEntry(via).GetItems()) {
            for (const CN_ITEM* island : item->ConnectedItems()) {
                if (!island->Valid() || island->Parent()->Type() != PCB_ZONE_T ||
                    island->Parent()->GetNetCode() != via->GetNetCode()) {
                    continue;
                }
                isToNet = isToNet || std::ranges::any_of(island->ConnectedItems(), [&](const CN_ITEM* other) {
                              return other->Valid() && !isOurs(other->Parent());
                          });
            }
        }
        isJoined.push_back(isToNet ? 1 : 0);
    }
    return isJoined;
}

} // namespace perfboard::kicad
