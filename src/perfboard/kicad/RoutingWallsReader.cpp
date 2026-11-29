// License: GPL-3.0-or-later (links KiCad).
//
// RoutingWallsReader (M7b-T7): the walls read from KiCad's router's own copy. RoutingWallsReader.hpp says
// how.

#include "perfboard/kicad/RoutingWallsReader.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/kicad/KicadIds.hpp"
#include "perfboard/kicad/ModelOrder.hpp"
#include "perfboard/kicad/PnsCopyItems.hpp"
#include "perfboard/kicad/PnsHeadless.hpp"

#include <algorithm>
#include <board.h>
#include <board_item.h>
#include <cstddef>
#include <cstdint>
#include <footprint.h>
#include <geometry/shape.h>
#include <geometry/shape_arc.h>
#include <geometry/shape_circle.h>
#include <geometry/shape_line_chain.h>
#include <geometry/shape_poly_set.h>
#include <geometry/shape_rect.h>
#include <geometry/shape_segment.h>
#include <geometry/shape_simple.h>
#include <layer_ids.h>
#include <map>
#include <memory>
#include <netinfo.h>
#include <optional>
#include <pad.h>
#include <padstack.h>
#include <pns_hole.h>
#include <pns_item.h>
#include <pns_node.h>
#include <string>
#include <vector>
#include <zone.h>

namespace perfboard::kicad {

namespace {

model::Point ToPoint(const VECTOR2I& point)
{
    return {core::Nm(point.x), core::Nm(point.y)};
}

// What the reader looks up for each item: the model's pads and nets, and our copper layer indices.
struct Lookups
{
    std::map<const BOARD_ITEM*, std::uint32_t> padOf; // only looked up, never walked
    std::map<std::string, std::uint32_t> netOf;
    const model::RoutingFacts* facts = nullptr;
};

model::WallKind KindOf(const BOARD_ITEM* parent)
{
    if (parent == nullptr) {
        return model::WallKind::k_Other;
    }
    switch (parent->Type()) {
    case PCB_PAD_T:
        return model::WallKind::k_PadCopper;
    case PCB_SHAPE_T: {
        const PCB_LAYER_ID layer = parent->GetLayer();
        return layer == Edge_Cuts || layer == Margin ? model::WallKind::k_Edge
                                                     : model::WallKind::k_DrawnCopper;
    }
    case PCB_TEXT_T:
    case PCB_FIELD_T:
    case PCB_TEXTBOX_T:
    case PCB_TABLE_T:
    case PCB_TABLECELL_T:
        return model::WallKind::k_Text;
    case PCB_BARCODE_T:
        return model::WallKind::k_Barcode;
    case PCB_DIM_ALIGNED_T:
    case PCB_DIM_CENTER_T:
    case PCB_DIM_RADIAL_T:
    case PCB_DIM_ORTHOGONAL_T:
    case PCB_DIM_LEADER_T:
        return model::WallKind::k_Dimension;
    case PCB_ZONE_T:
        return model::WallKind::k_Keepout;
    default:
        return model::WallKind::k_Other;
    }
}

// NOLINTBEGIN(cppcoreguidelines-pro-type-static-cast-downcast): the kind is checked first, as KiCad does.
// The shape as a wall's; nothing for a kind not carried over (the caller keeps its box).
std::optional<model::WallShape> ShapeOf(const SHAPE& shape)
{
    model::WallShape out;
    switch (shape.Type()) {
    case SH_CIRCLE: {
        const auto& circle = static_cast<const SHAPE_CIRCLE&>(shape);
        out.kind = model::WallShapeKind::k_Circle;
        out.a = ToPoint(circle.GetCenter());
        out.b = out.a;
        out.widthNm = core::Nm(2 * static_cast<std::int64_t>(circle.GetRadius()));
        return out;
    }
    case SH_SEGMENT: {
        const auto& segment = static_cast<const SHAPE_SEGMENT&>(shape);
        out.kind = model::WallShapeKind::k_Line;
        out.a = ToPoint(segment.GetSeg().A);
        out.b = ToPoint(segment.GetSeg().B);
        out.widthNm = core::Nm(segment.GetWidth());
        return out;
    }
    case SH_RECT: {
        const auto& rect = static_cast<const SHAPE_RECT&>(shape);
        if (rect.GetRadius() > 0) {
            return std::nullopt;
        }
        out.kind = model::WallShapeKind::k_Box;
        out.box = {ToPoint(rect.GetPosition()), ToPoint(rect.GetPosition() + rect.GetSize())};
        return out;
    }
    case SH_SIMPLE: {
        const auto& simple = static_cast<const SHAPE_SIMPLE&>(shape);
        if (simple.PointCount() < 3) {
            return std::nullopt;
        }
        out.kind = model::WallShapeKind::k_Polygon;
        for (int k = 0; k < simple.PointCount(); ++k) {
            out.points.push_back(ToPoint(simple.CPoint(k)));
        }
        return out;
    }
    case SH_ARC: {
        const auto& arc = static_cast<const SHAPE_ARC&>(shape);
        return model::ArcChain(ToPoint(arc.GetCenter()), ToPoint(arc.GetP0()), ToPoint(arc.GetArcMid()),
                               ToPoint(arc.GetP1()), core::Nm(arc.GetWidth()));
    }
    default:
        return std::nullopt;
    }
}

// What reading the walls needs at hand: KiCad's router's interface and rules, our lookups, and the results.
struct Reading
{
    ScreenFreeIface* iface = nullptr;
    PNS::RULE_RESOLVER* rules = nullptr;
    const Lookups* lookups = nullptr;
    model::RoutingWalls* walls = nullptr;
    WallsReadCounts* counts = nullptr;
};

// The layers (bits over the facts' copper layers) the item stands on. A pad's copper: the layers its solid
// covers where the pad may have copper (its layer set, whatever its unused rings are now: KiCad decides those
// from the tracks, and Loom changes them); a non-plated hole's pad: only where KiCad finds it flashed (none,
// unless it has copper).
std::uint64_t LayersOf(const PNS::ITEM& item, const Reading& reading, const bool isPadCopper)
{
    const PAD* pad = isPadCopper ? static_cast<const PAD*>(item.Parent()) : nullptr;
    const bool isNonPlated = pad != nullptr && pad->GetAttribute() == PAD_ATTRIB::NPTH;
    std::uint64_t layers = 0;
    const std::vector<model::CopperLayer>& copper = reading.lookups->facts->copperLayers;
    for (std::size_t i = 0; i < copper.size(); ++i) {
        const auto boardLayer = static_cast<PCB_LAYER_ID>(copper[i].number);
        const int pnsLayer = reading.iface->GetPNSLayerFromBoardLayer(boardLayer);
        bool isOn = item.Layers().Overlaps(pnsLayer);
        if (isOn && pad != nullptr) {
            isOn =
                isNonPlated ? reading.iface->IsFlashedOnLayer(&item, pnsLayer) : pad->IsOnLayer(boardLayer);
        }
        if (isOn) {
            layers |= std::uint64_t{1} << i;
        }
    }
    return layers;
}

// The model's index of a KiCad net (it must know every net of the board: a net it didn't know would make a
// wall that stops its own net too).
model::NetIndex IndexOf(const NETINFO_ITEM& net, const Lookups& lookups)
{
    const auto found = lookups.netOf.find(ToText(net.GetNetname()));
    PB_ASSERT_ALWAYS(found != lookups.netOf.end(), "ReadRoutingWalls: a net the model doesn't know");
    return {found->second};
}

std::optional<model::NetIndex> NetOf(const PNS::ITEM& item, const Lookups& lookups)
{
    const auto* net = static_cast<const NETINFO_ITEM*>(item.Net());
    if (net == nullptr || net->GetNetCode() <= 0) {
        return std::nullopt;
    }
    return IndexOf(*net, lookups);
}

// The facts' copper layers `pad` may have copper on, as bits over their indices.
std::uint64_t PadLayers(const PAD& pad, const model::RoutingFacts& facts)
{
    std::uint64_t layers = 0;
    for (std::size_t i = 0; i < facts.copperLayers.size(); ++i) {
        if (pad.IsOnLayer(static_cast<PCB_LAYER_ID>(facts.copperLayers[i].number))) {
            layers |= std::uint64_t{1} << i;
        }
    }
    return layers;
}

// For an item of a net-tie footprint: its tied pads (KiCad's IsNetTieExclusion), each with its net, layers
// and copper (KiCad's polygon with the error inside: never larger than the pad).
std::vector<model::TiedPad> TiedPadsOf(const BOARD_ITEM* item, const Lookups& lookups)
{
    std::vector<model::TiedPad> tied;
    const FOOTPRINT* part = item != nullptr ? item->GetParentFootprint() : nullptr;
    if (part == nullptr || !part->IsNetTie()) {
        return tied;
    }
    std::map<wxString, int> groups = part->MapPadNumbersToNetTieGroups();
    for (const PAD* pad : part->Pads()) {
        if (groups[pad->GetNumber()] < 0 || pad->GetNetCode() <= 0) {
            continue;
        }
        const std::shared_ptr<SHAPE_POLY_SET>& copper =
            pad->GetEffectivePolygon(PADSTACK::ALL_LAYERS, ERROR_INSIDE);
        if (copper->OutlineCount() == 0 || copper->COutline(0).PointCount() < 3) {
            continue; // no copper: nothing to touch
        }
        model::TiedPad one;
        one.net = IndexOf(*pad->GetNet(), lookups);
        one.layers = PadLayers(*pad, *lookups.facts);
        one.shape.kind = model::WallShapeKind::k_Polygon;
        for (const VECTOR2I& point : copper->COutline(0).CPoints()) {
            one.shape.points.push_back(ToPoint(point));
        }
        tied.push_back(std::move(one));
    }
    return tied;
}

// One wall for a solid, or for a pad's hole (`owner` its pad's solid).
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): `owner` is `item` itself, or a hole's pad
model::Wall WallOf(const PNS::ITEM& item, const PNS::ITEM& owner, const model::WallKind kind,
                   const Reading& reading)
{
    model::Wall wall;
    wall.kind = kind;
    const SHAPE* shape = item.Shape(-1);
    std::optional<model::WallShape> carried = shape != nullptr ? ShapeOf(*shape) : std::nullopt;
    if (!carried) {
        const BOX2I box = shape != nullptr ? shape->BBox() : BOX2I();
        carried = model::WallShape{
            model::WallShapeKind::k_Box, {}, {}, {}, {ToPoint(box.GetOrigin()), ToPoint(box.GetEnd())}, {}};
        ++reading.walls->keptAsBox;
    }
    wall.shape = *std::move(carried);
    wall.isFromArc = wall.shape.kind == model::WallShapeKind::k_Chain;
    wall.layers = LayersOf(item, reading, kind == model::WallKind::k_PadCopper);
    wall.net = NetOf(owner, *reading.lookups);
    if (const BOARD_ITEM* parent = owner.Parent(); parent != nullptr && parent->Type() == PCB_PAD_T) {
        const auto found = reading.lookups->padOf.find(parent);
        PB_ASSERT_ALWAYS(found != reading.lookups->padOf.end(),
                         "ReadRoutingWalls: a pad the model doesn't know");
        wall.pad = model::PadIndex{found->second};
    }
    if (kind == model::WallKind::k_Keepout) {
        const auto* zone = static_cast<const ZONE*>(owner.Parent());
        wall.noTracks = zone->GetDoNotAllowTracks();
        wall.noVias = zone->GetDoNotAllowVias();
    } else {
        // The item's own clearance by KiCad's rules, asked as its router asks a pair, with no partner and no
        // DRC epsilon (-1: none asked).
        wall.clearanceNm = core::Nm(std::max(reading.rules->Clearance(&item, nullptr, false), 0));
    }
    if (kind != model::WallKind::k_PadCopper && kind != model::WallKind::k_Hole) {
        // A net tie's copper (not its pads: KiCad's touching point by another pad lies off the piece's own
        // pad).
        wall.tiedPads = TiedPadsOf(owner.BoardItem(), *reading.lookups);
    }
    return wall;
}

void AddItem(const PNS::ITEM& item, const Reading& reading)
{
    if (item.OfKind(PNS::ITEM::SOLID_T)) {
        ++reading.counts->solids;
        reading.walls->walls.push_back(WallOf(item, item, KindOf(item.Parent()), reading));
    } else if (item.OfKind(PNS::ITEM::HOLE_T)) {
        const PNS::ITEM* owner = static_cast<const PNS::HOLE&>(item).ParentPadVia();
        if (owner == nullptr || !owner->OfKind(PNS::ITEM::SOLID_T)) {
            ++reading.counts->viaHoles;
            return;
        }
        ++reading.counts->padHoles;
        reading.walls->walls.push_back(WallOf(item, *owner, model::WallKind::k_Hole, reading));
    }
}
// NOLINTEND(cppcoreguidelines-pro-type-static-cast-downcast)

} // namespace

model::RoutingWalls ReadRoutingWalls(BOARD& board, const model::Board& model,
                                     const model::RoutingFacts& facts, WallsReadCounts* counts)
{
    Lookups lookups;
    lookups.facts = &facts;
    const std::vector<const PAD*> pads = PadsInModelOrder(board);
    for (std::uint32_t i = 0; i < pads.size(); ++i) {
        lookups.padOf.emplace(pads[i], i);
    }
    const std::vector<std::string>& names = model.GetDesignConst().netNames;
    for (std::uint32_t i = 0; i < names.size(); ++i) {
        lookups.netOf.emplace(names[i], i);
    }
    PnsCopyItems copy(board);
    model::RoutingWalls walls;
    WallsReadCounts held;
    const Reading reading{&copy.GetIface(), copy.GetRuleResolver(), &lookups, &walls, &held};
    for (const PNS::ITEM* item : copy.GetItemsConst()) {
        AddItem(*item, reading);
    }
    model::CheckRoutingWalls(walls, facts.copperLayers.size(), model.PadCount(), model.NetCount());
    if (counts != nullptr) {
        *counts = held;
    }
    return walls;
}

} // namespace perfboard::kicad
