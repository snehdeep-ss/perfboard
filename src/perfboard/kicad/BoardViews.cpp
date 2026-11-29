// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/BoardViews.hpp"

#include "perfboard/kicad/FootprintRead.hpp"

#include <board.h>
#include <connectivity/connectivity_algo.h>
#include <connectivity/connectivity_data.h>
#include <footprint.h>
#include <pad.h>
#include <ratsnest/ratsnest_data.h>

namespace perfboard::kicad {

namespace {

std::string ToText(const wxString& text)
{
    return text.utf8_string();
}

PadRef ToPadRef(const PAD& pad)
{
    const FOOTPRINT* footprint = pad.GetParentFootprint();
    if (footprint == nullptr) {
        return {"?", "?", ToText(pad.GetNumber())};
    }
    return {ToText(footprint->m_Uuid.AsString()), ToText(footprint->GetReference()), ToText(pad.GetNumber())};
}

ConnectionEnd ToEnd(const CN_ANCHOR& anchor)
{
    ConnectionEnd end{.pad = {}, .kind = "item", .at = ToPoint(anchor.Pos())};
    // KiCad's own check before it reads an anchor's item (Parent() only asserts). A stale end keeps its line
    // as a plain "item" at its place, so the totals still equal the metrics.
    if (anchor.Dirty()) {
        return end;
    }
    const BOARD_CONNECTED_ITEM* item = anchor.Parent();
    switch (item->Type()) {
    case PCB_PAD_T:
        end.kind = "pad";
        end.pad = ToPadRef(
            *static_cast<const PAD*>(item)); // NOLINT(cppcoreguidelines-pro-type-static-cast-downcast)
        break;
    case PCB_VIA_T:
        end.kind = "via";
        break;
    case PCB_TRACE_T:
        end.kind = "track";
        break;
    case PCB_ARC_T:
        end.kind = "arc";
        break;
    case PCB_ZONE_T:
        end.kind = "zone";
        break;
    default:
        break;
    }
    return end;
}

void AddUnrouted(CONNECTIVITY_DATA& connectivity, const int netCode, const std::string& netName,
                 std::vector<UnroutedConnection>& out)
{
    const RN_NET* ratsnest = connectivity.GetRatsnestForNet(netCode);
    if (ratsnest == nullptr) {
        return;
    }
    // GetUnsortedEdges: GetEdges() sorts KiCad's own list in place; the views sort their copy anyway.
    for (const CN_EDGE& edge : ratsnest->GetUnsortedEdges()) {
        out.push_back({netName, ToEnd(*edge.GetSourceNode()), ToEnd(*edge.GetTargetNode()),
                       core::Nm(edge.GetLength())});
    }
}

} // namespace

std::optional<NetView> BoardViews::ViewNet(const std::string& name) const
{
    if (name.empty()) {
        return std::nullopt;
    }
    const NETINFO_ITEM* net = m_board->FindNet(wxString::FromUTF8(name));
    if (net == nullptr || net->GetNetCode() <= 0) {
        return std::nullopt;
    }
    NetView view{.name = name, .pads = {}, .unrouted = {}};
    for (const FOOTPRINT* footprint : m_board->Footprints()) {
        for (const PAD* pad : footprint->Pads()) {
            if (pad->GetNetCode() == net->GetNetCode()) {
                view.pads.push_back(ToPadRef(*pad));
            }
        }
    }
    AddUnrouted(*m_board->GetConnectivity(), net->GetNetCode(), name, view.unrouted);
    return view;
}

std::vector<UnroutedConnection> BoardViews::ListUnrouted() const
{
    std::vector<UnroutedConnection> connections;
    const std::shared_ptr<CONNECTIVITY_DATA> connectivity = m_board->GetConnectivity();
    for (int code = 1; code < connectivity->GetNetCount(); ++code) { // as BoardEditor::ComputeMetrics
        const NETINFO_ITEM* net = m_board->FindNet(code);
        AddUnrouted(*connectivity, code, net == nullptr ? std::string() : ToText(net->GetNetname()),
                    connections);
    }
    return connections;
}

std::vector<FootprintView> BoardViews::ListFootprints() const
{
    std::vector<FootprintView> views;
    views.reserve(m_board->Footprints().size());
    for (const FOOTPRINT* footprint : m_board->Footprints()) {
        const BOX2I box = footprint->GetBoundingBox(/* aIncludeText */ false);
        views.push_back({.id = ToText(footprint->m_Uuid.AsString()),
                         .refdes = ToText(footprint->GetReference()),
                         .value = ToText(footprint->GetValue()),
                         .library = std::string(footprint->GetFPID().Format().c_str()),
                         .placement = ReadPlacement(*footprint),
                         .isLockedByGroup = IsLockedByGroup(*footprint),
                         .boxMin = ToPoint(box.GetOrigin()),
                         .boxMax = ToPoint(box.GetEnd()),
                         .padCount = static_cast<std::int64_t>(footprint->Pads().size())});
    }
    return views;
}

} // namespace perfboard::kicad
