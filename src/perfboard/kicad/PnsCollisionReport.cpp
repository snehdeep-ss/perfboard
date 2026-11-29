// License: GPL-3.0-or-later (links KiCad).
//
// PnsCollisionReport (M7b-T2, M7b-T7): what a piece of copper collides with in PNS's copy, for the
// cross-check. PnsCollisionReport.hpp says what and why.

#include "perfboard/kicad/PnsCollisionReport.hpp"

#include "perfboard/kicad/KicadIds.hpp"

#include <algorithm>
#include <board_item.h>
#include <cstdint>
#include <footprint.h>
#include <geometry/shape.h>
#include <layer_ids.h>
#include <netinfo.h>
#include <optional>
#include <pad.h>
#include <pns_item.h>
#include <pns_node.h>
#include <string>
#include <vector>

namespace perfboard::kicad {

// NOLINTBEGIN(cppcoreguidelines-pro-type-static-cast-downcast): the kind is checked first, as KiCad does.
namespace {

// Copper Loom drew: not a board item's copy and not a virtual item (PnsSnapshot.cpp's IsDrawn).
bool IsDrawn(const PNS::ITEM& item)
{
    return !item.IsVirtual() && item.Parent() == nullptr;
}

// A pad as the trace names it, "refdes.number".
std::string PadName(const PAD& pad)
{
    const FOOTPRINT* part = pad.GetParentFootprint();
    return (part != nullptr ? ToText(part->GetReference()) : std::string()) + "." + ToText(pad.GetNumber());
}

// M7b-T2: what kind of board item a solid of KiCad's router stands for (PNS_KICAD_IFACE_BASE's sync makes
// solids of pads, copper shapes and text, the outline, and keepout rule areas).
HitKind SolidKind(const BOARD_ITEM* parent)
{
    if (parent == nullptr) {
        return HitKind::k_Other;
    }
    switch (parent->Type()) {
    case PCB_PAD_T:
        return HitKind::k_Pad;
    case PCB_SHAPE_T: {
        const PCB_LAYER_ID layer = parent->GetLayer();
        return layer == Edge_Cuts || layer == Margin ? HitKind::k_Edge : HitKind::k_DrawnCopper;
    }
    case PCB_TEXT_T:
    case PCB_FIELD_T:
    case PCB_TEXTBOX_T:
    case PCB_TABLE_T:
    case PCB_TABLECELL_T:
        return HitKind::k_Text;
    case PCB_ZONE_T:
        return HitKind::k_Keepout;
    default:
        return HitKind::k_Other;
    }
}

// M7b-T2: how much closer than the clearance `obstacle`'s head came to its item, measured on their shapes on
// the first layer both are on; nothing if KiCad's shapes can't say.
std::optional<std::int64_t> ShortOf(const PNS::OBSTACLE& obstacle)
{
    // A gap up to 10 mm wider than the clearance is still measured (a colliding pair is always nearer).
    constexpr int k_measureReachNm = 10'000'000;
    const int layer = std::max(obstacle.m_head->Layers().Start(), obstacle.m_item->Layers().Start());
    const SHAPE* head = obstacle.m_head->Shape(layer);
    const SHAPE* item = obstacle.m_item->Shape(layer);
    int gapNm = 0;
    if (head == nullptr || item == nullptr ||
        !head->Collide(item, obstacle.m_clearance + k_measureReachNm, &gapNm)) {
        return std::nullopt;
    }
    return static_cast<std::int64_t>(obstacle.m_clearance) - gapNm;
}

// M7b-T2: the item `obstacle` names, as the cross-check tells it.
PieceHit HitOf(const PNS::OBSTACLE& obstacle)
{
    const PNS::ITEM& item = *obstacle.m_item;
    PieceHit hit;
    if (const auto* net = static_cast<const NETINFO_ITEM*>(item.Net());
        net != nullptr && net->GetNetCode() > 0) {
        hit.net = ToText(net->GetNetname());
    }
    hit.isDrawn = IsDrawn(item);
    hit.clearanceNm = obstacle.m_clearance;
    hit.shortNm = ShortOf(obstacle);
    const BOARD_ITEM* parent = item.BoardItem(); // a hole's: its pad's or via's
    switch (item.Kind()) {
    case PNS::ITEM::SEGMENT_T:
        hit.kind = HitKind::k_Track;
        break;
    case PNS::ITEM::ARC_T:
        hit.kind = HitKind::k_Arc;
        break;
    case PNS::ITEM::VIA_T:
        hit.kind = HitKind::k_Via;
        break;
    case PNS::ITEM::HOLE_T:
        hit.kind = HitKind::k_Hole;
        break;
    case PNS::ITEM::SOLID_T:
        hit.kind = SolidKind(parent);
        break;
    default:
        hit.kind = HitKind::k_Other;
        break;
    }
    if (parent != nullptr && parent->Type() == PCB_PAD_T &&
        (hit.kind == HitKind::k_Pad || hit.kind == HitKind::k_Hole)) {
        hit.name = PadName(*static_cast<const PAD*>(parent));
    }
    const SHAPE* shape = item.Shape(item.Layers().Start());
    const VECTOR2I at = item.OfKind(PNS::ITEM::SEGMENT_T | PNS::ITEM::VIA_T) || shape == nullptr
                            ? item.Anchor(0)
                            : shape->BBox().Centre();
    hit.at = {core::Nm(at.x), core::Nm(at.y)};
    return hit;
}

} // namespace

std::vector<PieceHit> HitsOf(PNS::NODE& world, const PNS::ITEM& piece)
{
    PNS::NODE::OBSTACLES found; // ordered by the items' serials (patch 0009), so the same in every run
    world.QueryColliding(&piece, found);
    if (piece.OfKind(PNS::ITEM::VIA_T)) {
        PNS::COLLISION_SEARCH_OPTIONS anyPad;
        anyPad.m_differentNetsOnly = false;
        anyPad.m_kindMask = PNS::ITEM::SOLID_T;
        world.QueryColliding(&piece, found, anyPad);
    }
    std::vector<PieceHit> hits;
    hits.reserve(found.size());
    for (const PNS::OBSTACLE& obstacle : found) {
        hits.push_back(HitOf(obstacle));
    }
    return hits;
}

// NOLINTEND(cppcoreguidelines-pro-type-static-cast-downcast)

} // namespace perfboard::kicad
