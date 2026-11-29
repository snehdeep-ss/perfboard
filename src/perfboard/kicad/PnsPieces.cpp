// License: GPL-3.0-or-later (links KiCad).
//
// PnsPieces (internal, M7b-T8): PnsPieces.hpp says what and why.

#include "perfboard/kicad/PnsPieces.hpp"

#include "perfboard/core/EngineException.hpp"

#include <board.h>
#include <cstdint>
#include <geometry/shape_arc.h>
#include <layer_ids.h>
#include <lset.h>
#include <netinfo.h>
#include <pns_arc.h>
#include <pns_segment.h>
#include <pns_via.h>
#include <string>

namespace perfboard::kicad {

namespace {

VECTOR2I ToVector(const PointNm& point)
{
    return {static_cast<int>(point.x.GetValue()), static_cast<int>(point.y.GetValue())};
}

} // namespace

std::unique_ptr<PNS::ITEM> PieceItemOf(BOARD& board, ScreenFreeIface& iface, const TrackData& track,
                                       const std::string_view who)
{
    NETINFO_ITEM* net = track.net.empty() ? nullptr : board.FindNet(wxString::FromUTF8(track.net));
    const LSET copper = board.GetEnabledLayers() & LSET::AllCuMask();
    const auto isCopper = [&copper](const std::int32_t layer) {
        return layer >= 0 && layer < PCB_LAYER_ID_COUNT && copper.Contains(static_cast<PCB_LAYER_ID>(layer));
    };
    if ((!track.net.empty() && net == nullptr) || !isCopper(track.layer) || !isCopper(track.endLayer)) {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    std::string(who) + ": a piece on a net or layer the board hasn't");
    }
    if (track.kind != TrackKind::k_Via && track.start == track.end) {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    std::string(who) + ": a track whose ends meet");
    }
    const int layer = iface.GetPNSLayerFromBoardLayer(static_cast<PCB_LAYER_ID>(track.layer));
    const auto width = static_cast<int>(track.width.GetValue());
    switch (track.kind) {
    case TrackKind::k_Segment: {
        auto segment = std::make_unique<PNS::SEGMENT>(SEG(ToVector(track.start), ToVector(track.end)), net);
        segment->SetWidth(width);
        segment->SetLayer(layer);
        return segment;
    }
    case TrackKind::k_Arc: {
        auto arc = std::make_unique<PNS::ARC>(
            SHAPE_ARC(ToVector(track.start), ToVector(track.mid), ToVector(track.end), width), net);
        arc->SetLayer(layer);
        return arc;
    }
    case TrackKind::k_Via: {
        const int last = iface.GetPNSLayerFromBoardLayer(static_cast<PCB_LAYER_ID>(track.endLayer));
        auto via = std::make_unique<PNS::VIA>(ToVector(track.start), PNS_LAYER_RANGE(layer, last), width,
                                              static_cast<int>(track.drill.GetValue()), net);
        via->SetIsFree(track.isFree);
        return via;
    }
    }
    return nullptr;
}

// NOLINTBEGIN(cppcoreguidelines-pro-type-static-cast-downcast): the kind is checked first, as KiCad does.
PNS::ITEM* AddPiece(PNS::NODE& world, std::unique_ptr<PNS::ITEM> item)
{
    PNS::ITEM* added = item.get();
    switch (item->Kind()) {
    case PNS::ITEM::SEGMENT_T:
        static_cast<void>(
            world.Add(std::unique_ptr<PNS::SEGMENT>(static_cast<PNS::SEGMENT*>(item.release())), true));
        break;
    case PNS::ITEM::ARC_T:
        static_cast<void>(world.Add(std::unique_ptr<PNS::ARC>(static_cast<PNS::ARC*>(item.release())), true));
        break;
    default:
        world.Add(std::unique_ptr<PNS::VIA>(static_cast<PNS::VIA*>(item.release())));
        break;
    }
    return added;
}
// NOLINTEND(cppcoreguidelines-pro-type-static-cast-downcast)

} // namespace perfboard::kicad
