// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/BoardInspector.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/DrcViolations.hpp"
#include "perfboard/kicad/KicadErrorText.hpp"
#include "perfboard/kicad/KicadIds.hpp"
#include "perfboard/kicad/KicadThreads.hpp"

#include <algorithm>
#include <board.h>
#include <board_connected_item.h>
#include <board_design_settings.h>
#include <chrono>
#include <cmath>
#include <connectivity/connectivity_algo.h>
#include <connectivity/connectivity_data.h>
#include <drc/drc_engine.h>
#include <eda_units.h>
#include <exception>
#include <footprint.h>
#include <kiid.h>
#include <layer_ids.h>
#include <lset.h>
#include <map>
#include <memory>
#include <netinfo.h>
#include <optional>
#include <pad.h>
#include <pcb_field.h>
#include <pcb_text.h>
#include <pcb_track.h>
#include <ratsnest/ratsnest_data.h>
#include <string>
#include <utility>
#include <vector>
#include <wx/filename.h>
#include <zone.h>

namespace perfboard::kicad {

namespace {

using Clock = std::chrono::steady_clock;

double MsSince(const Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// A zone of copper: not a rule area, on a copper layer.
bool IsCopperZone(const ZONE& zone)
{
    return !zone.GetIsRuleArea() && zone.IsOnCopperLayer();
}

// The zone has fill copper on one of its layers now (a zone saved unfilled has none until a refill).
bool HasFillCopper(const ZONE& zone)
{
    const LSEQ layers = zone.GetLayerSet().CuStack();
    return std::ranges::any_of(layers, [&zone](const PCB_LAYER_ID layer) {
        return zone.HasFilledPolysForLayer(layer) && !zone.GetFilledPolysList(layer)->IsEmpty();
    });
}

// M5-T15 (B254): a shape or a copper zone of the footprint's own on a copper layer.
bool HasCopperBeyondPads(const FOOTPRINT& footprint)
{
    const bool hasShape = std::ranges::any_of(footprint.GraphicalItems(), [](const BOARD_ITEM* item) {
        return item->Type() == PCB_SHAPE_T && (item->GetLayerSet() & LSET::AllCuMask()).any();
    });
    return hasShape ||
           std::ranges::any_of(footprint.Zones(), [](const ZONE* zone) { return IsCopperZone(*zone); });
}

} // namespace

BoardInspector::ItemCounts BoardInspector::CountItems() const
{
    ItemCounts counts;
    for (const PCB_TRACK* track : m_board->Tracks()) {
        if (track->Type() == PCB_VIA_T) {
            ++counts.vias;
        } else {
            ++counts.tracks;
            counts.routedLengthNm += std::llround(track->GetLength()); // as BoardEditor's metrics: any order
        }
    }
    counts.footprints = static_cast<std::int64_t>(m_board->Footprints().size());
    counts.zones = static_cast<std::int64_t>(m_board->Zones().size());
    counts.nets = static_cast<std::int64_t>(m_board->GetNetCount());
    counts.copperLayers = static_cast<std::int64_t>(m_board->GetCopperLayerCount());
    for (const ZONE* zone : m_board->Zones()) {
        if (IsCopperZone(*zone) && !zone->IsTeardropArea()) {
            ++counts.pours;
            counts.filledPours += HasFillCopper(*zone) ? 1 : 0;
        }
    }
    for (const FOOTPRINT* footprint : m_board->Footprints()) {
        counts.partsWithCopper += HasCopperBeyondPads(*footprint) ? 1 : 0;
    }
    return counts;
}

namespace {

// The layers `item` is drawn on: a text or field only when it is shown (a footprint's hidden Value doesn't
// use the fabrication layer). KiCad's own idiom: type checked with Type(), then static_cast (CODING_STANDARD
// §9.1).
LSET DrawnLayers(const BOARD_ITEM& item)
{
    if (item.Type() == PCB_TEXT_T || item.Type() == PCB_FIELD_T) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): type checked as KiCad does.
        if (!static_cast<const PCB_TEXT&>(item).IsVisible()) {
            return {};
        }
    }
    return item.GetLayerSet();
}

} // namespace

std::vector<BoardInspector::BoardLayer> BoardInspector::ListLayers() const
{
    LSET used;
    for (const PCB_TRACK* track : m_board->Tracks()) {
        used |= track->GetLayerSet();
    }
    for (const BOARD_ITEM* drawing : m_board->Drawings()) {
        used |= DrawnLayers(*drawing);
    }
    for (const ZONE* zone : m_board->Zones()) {
        used |= zone->GetLayerSet();
    }
    for (const FOOTPRINT* footprint : m_board->Footprints()) {
        for (const PAD* pad : footprint->Pads()) {
            used |= pad->GetLayerSet();
        }
        for (const BOARD_ITEM* item : footprint->GraphicalItems()) {
            used |= DrawnLayers(*item);
        }
        for (const PCB_FIELD* field : footprint->GetFields()) {
            used |= DrawnLayers(*field);
        }
        for (const ZONE* zone : footprint->Zones()) {
            used |= zone->GetLayerSet();
        }
    }
    std::vector<BoardLayer> layers;
    for (const PCB_LAYER_ID layer : m_board->GetEnabledLayers().UIOrder()) {
        layers.push_back({static_cast<int>(layer), ToText(m_board->GetLayerName(layer)), IsCopperLayer(layer),
                          used.Contains(layer)});
    }
    return layers;
}

namespace {

using NetsByCode = std::map<int, BoardInspector::NetCopper>;

BoardInspector::NetCopper* FindNet(NetsByCode& nets, const int code)
{
    const auto it = nets.find(code);
    return it == nets.end() ? nullptr : &it->second;
}

bool IsOffset(const PAD& pad)
{
    bool isOffset = false;
    pad.Padstack().ForEachUniqueLayer(
        [&](const PCB_LAYER_ID layer) { isOffset = isOffset || pad.ShapePos(layer) != pad.GetPosition(); });
    return isOffset;
}

void CountPads(const BOARD& board, NetsByCode& nets)
{
    for (const FOOTPRINT* footprint : board.Footprints()) {
        for (const PAD* pad : footprint->Pads()) {
            if (BoardInspector::NetCopper* net = FindNet(nets, pad->GetNetCode())) {
                ++net->pads;
                net->copperPads += pad->IsOnCopperLayer() ? 1 : 0;
                net->offsetPads += IsOffset(*pad) ? 1 : 0;
            }
        }
    }
}

void CountTracksAndZones(const BOARD& board, NetsByCode& nets)
{
    for (const PCB_TRACK* track : board.Tracks()) {
        if (BoardInspector::NetCopper* net = FindNet(nets, track->GetNetCode())) {
            ++(track->Type() == PCB_VIA_T ? net->vias : net->tracks);
        }
    }
    for (const ZONE* zone : board.Zones()) {
        if (BoardInspector::NetCopper* net = FindNet(nets, zone->GetNetCode());
            net != nullptr && !zone->GetIsRuleArea()) {
            ++net->zones;
        }
    }
}

void AddRatsnest(const BOARD& board, NetsByCode& nets)
{
    const std::shared_ptr<CONNECTIVITY_DATA> connectivity = board.GetConnectivity();
    for (auto& [code, net] : nets) {
        if (const RN_NET* ratsnest = connectivity->GetRatsnestForNet(code); ratsnest != nullptr) {
            net.ratsnestEdges = static_cast<std::int64_t>(ratsnest->GetUnsortedEdges().size());
            net.ratsnestLengthNm = ratsnest->GetTotalAirlineLength();
        }
    }
}

} // namespace

std::vector<BoardInspector::NetCopper> BoardInspector::ListNetCopper() const
{
    NetsByCode byCode;
    for (const NETINFO_ITEM* net : m_board->GetNetInfo()) {
        if (net->GetNetCode() > 0) {
            byCode[net->GetNetCode()].name = net->GetNetname().utf8_string();
        }
    }
    CountPads(*m_board, byCode);
    CountTracksAndZones(*m_board, byCode);
    AddRatsnest(*m_board, byCode);
    std::vector<NetCopper> nets;
    nets.reserve(byCode.size());
    for (auto& [code, net] : byCode) {
        nets.push_back(std::move(net));
    }
    std::ranges::sort(nets, {}, &NetCopper::name);
    return nets;
}

BoardInspector::RatsnestResult BoardInspector::ComputeRatsnest()
{
    RatsnestResult result;
    const Clock::time_point start = Clock::now();
    try {
        m_board->GetConnectivity()->RecalculateRatsnest();
        result.unroutedConnections = static_cast<std::int64_t>(
            m_board->GetConnectivity()->GetUnconnectedCount(/* aVisibleOnly */ false));
    } catch (const IO_ERROR& error) {
        throw core::EngineException(core::ErrorCode::k_Internal, "ratsnest failed: " + KicadErrorText(error));
    }
    result.durationMs = MsSince(start);
    return result;
}

BoardInspector::DrcResult BoardInspector::RunFullDrc()
{
    BOARD_DESIGN_SETTINGS& settings = m_board->GetDesignSettings();
    std::shared_ptr<DRC_ENGINE> drc = settings.m_DRCEngine; // set up by the board loader

    try {
        if (!drc) {
            drc = std::make_shared<DRC_ENGINE>(m_board, &settings);
            drc->InitEngine(wxFileName());
        }
    } catch (const IO_ERROR& error) {
        throw core::EngineException(core::ErrorCode::k_Internal,
                                    "DRC setup failed: " + KicadErrorText(error));
    }

    std::vector<ReportedFinding> reported;
    const CollectingHandler handler(*drc, settings, reported);
    SizeKicadThreadPool(ThreadUse::k_All); // M5-T7a: a scoped DRC may have left the pool at its own size

    // A failure part-way is reported in the result, not thrown: the caller still gets the
    // violations found so far, clearly marked as partial.
    DrcResult result;
    const Clock::time_point start = Clock::now();
    try {
        drc->RunTests(EDA_UNITS::MM, /* aReportAllTrackErrors */ true, /* aTestFootprints */ false);
    } catch (const IO_ERROR& error) {
        result.failure = KicadErrorText(error);
    } catch (const std::exception& error) {
        result.failure = error.what();
    }
    result.durationMs = MsSince(start);

    // The caller refuses a partial run: then there's no need to name items or look up exclusions.
    const bool isComplete = result.failure.empty();
    AddViolations(*m_board, settings, reported, isComplete, result);
    if (!isComplete) {
        return result;
    }
    result.cappedTypes = CappedTypes(result.countByType);
    result.ignoredTypes = IgnoredTypes(settings);
    return result;
}

std::optional<BoardInspector::ItemLook> BoardInspector::LookAtItem(const std::string& id) const
{
    // KiCad turns a text that isn't an ID into a new random one, drawn on this thread (B447): never ask it.
    if (!IsWellFormedId(id)) {
        return std::nullopt;
    }
    const BOARD_ITEM* item = m_board->ResolveItem(IdOf(id), /* aAllowNullptrReturn */ true);
    if (item == nullptr) {
        return std::nullopt;
    }
    const VECTOR2I position = item->GetPosition();
    return ItemLook{.xNm = position.x, .yNm = position.y, .description = DescribeItem(*item)};
}

std::map<std::string, std::int64_t> BoardInspector::CopperIslands() const
{
    std::map<std::string, const PCB_TRACK*> byId; // tracks, arcs and vias, in ID order
    for (const PCB_TRACK* track : m_board->Tracks()) {
        byId.emplace(IdText(track->m_Uuid), track);
    }
    const std::shared_ptr<CONNECTIVITY_DATA> connectivity = m_board->GetConnectivity();
    std::map<std::string, std::int64_t> islands;
    std::int64_t number = 0;
    for (const auto& [id, track] : byId) {
        if (islands.contains(id)) {
            continue; // met already, in a lower-numbered item's island
        }
        ++number;
        islands.emplace(id, number);
        for (const BOARD_CONNECTED_ITEM* joined :
             connectivity->GetConnectedItems(track)) { // its whole cluster
            const KICAD_T type = joined->Type();
            if (type == PCB_TRACE_T || type == PCB_ARC_T || type == PCB_VIA_T) {
                islands.emplace(IdText(joined->m_Uuid), number);
            }
        }
    }
    return islands;
}

} // namespace perfboard::kicad
