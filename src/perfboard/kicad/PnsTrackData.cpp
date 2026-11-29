// License: GPL-3.0-or-later (links KiCad).
//
// PnsTrackData (M7b-T8): PNS's drawn copper as plain tracks. PnsTrackData.hpp says what.

#include "perfboard/kicad/PnsTrackData.hpp"

#include "perfboard/kicad/KicadIds.hpp"

#include <algorithm>
#include <board.h>
#include <functional>
#include <geometry/shape_arc.h>
#include <netinfo.h>
#include <optional>
#include <pns_arc.h>
#include <pns_item.h>
#include <pns_segment.h>
#include <pns_via.h>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

namespace perfboard::kicad {

namespace {

PointNm PointOf(const VECTOR2I& point)
{
    return {core::Nm{point.x}, core::Nm{point.y}};
}

// One PNS track, arc or via as TrackData (its net filled in by the caller); nothing for any other kind.
// NOLINTBEGIN(cppcoreguidelines-pro-type-static-cast-downcast): the kind is checked first, as KiCad does.
std::optional<TrackData> ToTrackData(const PNS::ITEM& item, const ScreenFreeIface& iface)
{
    TrackData data;
    data.layer = iface.GetBoardLayerFromPNSLayer(item.Layers().Start());
    data.endLayer = data.layer;
    switch (item.Kind()) {
    case PNS::ITEM::SEGMENT_T: {
        const auto& segment = static_cast<const PNS::SEGMENT&>(item);
        data.start = PointOf(segment.Seg().A);
        data.end = PointOf(segment.Seg().B);
        data.width = core::Nm{segment.Width()};
        return data;
    }
    case PNS::ITEM::ARC_T: {
        const auto& arc = static_cast<const PNS::ARC&>(item);
        data.kind = TrackKind::k_Arc;
        data.start = PointOf(arc.CArc().GetP0());
        data.mid = PointOf(arc.CArc().GetArcMid());
        data.end = PointOf(arc.CArc().GetP1());
        data.width = core::Nm{arc.Width()};
        return data;
    }
    case PNS::ITEM::VIA_T: {
        const auto& via = static_cast<const PNS::VIA&>(item);
        data.kind = TrackKind::k_Via;
        data.endLayer = iface.GetBoardLayerFromPNSLayer(via.Layers().End());
        data.start = PointOf(via.Pos());
        data.end = data.start;
        data.width = core::Nm{via.Diameter(0)};
        data.drill = core::Nm{via.Drill()};
        data.isFree = via.IsFree();
        return data;
    }
    default:
        return std::nullopt;
    }
}
// NOLINTEND(cppcoreguidelines-pro-type-static-cast-downcast)

auto SortKey(const TrackData& t)
{
    return std::make_tuple(t.kind, std::cref(t.net), t.layer, t.endLayer, t.start.x.GetValue(),
                           t.start.y.GetValue(), t.end.x.GetValue(), t.end.y.GetValue(), t.mid.x.GetValue(),
                           t.mid.y.GetValue(), t.width.GetValue(), t.drill.GetValue(), t.isFree);
}

} // namespace

std::vector<TrackData> DrawnTracksIn(PNS::NODE& world, BOARD& board, const ScreenFreeIface& iface)
{
    std::vector<TrackData> tracks;
    for (NETINFO_ITEM* net : board.GetNetInfo()) {
        if (net->GetNetCode() <= 0) {
            continue;
        }
        // Only gathered here and sorted below, so the set's address order doesn't count.
        std::set<PNS::ITEM*> items;
        world.AllItemsInNet(net, items, PNS::ITEM::SEGMENT_T | PNS::ITEM::ARC_T | PNS::ITEM::VIA_T);
        for (const PNS::ITEM* item : items) {
            if (item->IsVirtual() || item->Parent() != nullptr) { // a board item's copy: the locked copper
                continue;
            }
            if (std::optional<TrackData> data = ToTrackData(*item, iface)) {
                data->net = ToText(net->GetNetname());
                tracks.push_back(std::move(*data));
            }
        }
    }
    std::ranges::sort(tracks, [](const TrackData& a, const TrackData& b) { return SortKey(a) < SortKey(b); });
    return tracks;
}

} // namespace perfboard::kicad
