// PnsHeadless (internal): what DetailRouter (M7-T4) and RoutingReader (M7-T7) share to use KiCad's
// push-and-shove router (PNS) with no screen: its interface with net codes and names filled in, and the
// board's track and via size choice, which both set to KiCad's "use the net classes' values" so the sizes
// come from the rules (ADR-0020 point 3), not from the board's last choice in KiCad's editor.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/model/Routing.hpp"

#include <algorithm>
#include <board_connected_item.h> // before pns_kicad_iface.h, which uses it without including it
#include <board_design_settings.h>
#include <netinfo.h>
#include <pns_item.h>
#include <pns_kicad_iface.h>
#include <pns_sizes_settings.h>

namespace perfboard::kicad {

// KiCad's screen-free PNS interface with net codes and names filled in (the base class answers -1 and "";
// KiCad's QA log player fills them in the same way, qa/tools/pns/pns_log_player.cpp).
class ScreenFreeIface final : public PNS_KICAD_IFACE_BASE
{
public:
    // NOLINTBEGIN(readability-identifier-naming): KiCad's names for its virtuals (CODING_STANDARD §1.2).
    int GetNetCode(PNS::NET_HANDLE aNet) const override
    {
        return aNet != nullptr ? static_cast<NETINFO_ITEM*>(aNet)->GetNetCode() : -1;
    }

    wxString GetNetName(PNS::NET_HANDLE aNet) const override
    {
        return aNet != nullptr ? static_cast<NETINFO_ITEM*>(aNet)->GetNetname() : wxString();
    }
    // NOLINTEND(readability-identifier-naming)
};

// The board's track and via size choice. A default one is KiCad's "use the net classes' values": what PNS's
// ImportSizes then takes is each net's rules (pns_kicad_iface.cpp).
struct SizeChoice
{
    bool isUsingConnectedWidth = false;
    bool isOverridingWidth = false;
    bool isUsingCustomSizes = false;
    int trackWidthIndex = 0;
    int viaSizeIndex = 0;

    static SizeChoice Read(const BOARD_DESIGN_SETTINGS& settings)
    {
        return {settings.m_UseConnectedTrackWidth, settings.m_TempOverrideTrackWidth,
                settings.UseCustomTrackViaSize(), settings.GetTrackWidthIndex(), settings.GetViaSizeIndex()};
    }

    void Write(BOARD_DESIGN_SETTINGS& settings) const
    {
        settings.m_UseConnectedTrackWidth = isUsingConnectedWidth;
        settings.m_TempOverrideTrackWidth = isOverridingWidth;
        settings.SetTrackWidthIndex(trackWidthIndex);
        settings.SetViaSizeIndex(viaSizeIndex);
        // Last: both setters above switch custom sizes off (board_design_settings.cpp).
        settings.UseCustomTrackViaSize(isUsingCustomSizes);
    }
};

// While it lives, the board's size choice is the net classes' values (SizeChoice{}); then the board's own is
// put back.
class NetClassSizes
{
public:
    explicit NetClassSizes(BOARD_DESIGN_SETTINGS& settings)
        : m_settings(settings), m_saved(SizeChoice::Read(settings))
    {
        SizeChoice{}.Write(settings);
    }

    ~NetClassSizes() { m_saved.Write(m_settings); }

    NetClassSizes(const NetClassSizes&) = delete;
    NetClassSizes& operator=(const NetClassSizes&) = delete;
    NetClassSizes(NetClassSizes&&) = delete;
    NetClassSizes& operator=(NetClassSizes&&) = delete;

private:
    BOARD_DESIGN_SETTINGS& m_settings;
    SizeChoice m_saved;
};

// Puts into `sizes` what PNS's ImportSizes gives a route from `start` (a pad's item; none: no start item) on
// `layer`, at the item's anchor: what DetailRouter starts every route with (M7-T4) and RoutingReader reads
// (M7-T7), in one place so the two can't drift apart.
inline void ImportSizesAt(ScreenFreeIface& iface, PNS::ITEM* start, const PCB_LAYER_ID layer,
                          PNS::SIZES_SETTINGS& sizes)
{
    iface.SetStartLayerFromPCBNew(layer);
    static_cast<void>(
        iface.ImportSizes(sizes, start, nullptr, start != nullptr ? start->Anchor(0) : VECTOR2I()));
}

// ImportSizesAt's sizes as the model keeps them (M7-T7). KiCad answers -1 for a via drill no rule sets
// (GetCurrentViaDrill); the model keeps 0, "none".
inline model::NetSizes ImportedSizes(ScreenFreeIface& iface, PNS::ITEM* start, const PCB_LAYER_ID layer)
{
    PNS::SIZES_SETTINGS sizes;
    ImportSizesAt(iface, start, layer, sizes);
    const auto size = [](const int nm) { return core::Nm(std::max(nm, 0)); };
    model::NetSizes out;
    out.trackWidth = size(sizes.TrackWidth());
    out.clearance = size(sizes.Clearance());
    out.viaDiameter = size(sizes.ViaDiameter());
    out.viaDrill = size(sizes.ViaDrill());
    return out;
}

} // namespace perfboard::kicad
