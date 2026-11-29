// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/ZoneFills.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/KicadIds.hpp"

#include <board.h>
#include <board_commit.h>
#include <footprint.h>
#include <lset.h>
#include <memory>
#include <pad.h>
#include <pcb_track.h>
#include <set>
#include <string>
#include <type_traits>
#include <utility>
#include <vector>
#include <zone.h>

namespace perfboard::kicad {

namespace {

// KiCad's own idiom: type checked with Type(), then static_cast (CODING_STANDARD §9.1).
// NOLINTBEGIN(cppcoreguidelines-pro-type-static-cast-downcast): types checked here.
ZONE_LAYER_OVERRIDE ReadOverride(BOARD_ITEM& item, const PCB_LAYER_ID layer)
{
    if (item.Type() == PCB_PAD_T) { // explicit: told apart by its type
        return static_cast<PAD&>(item).GetZoneLayerOverride(layer);
    }
    if (item.Type() == PCB_VIA_T) { // explicit: told apart by its type
        return static_cast<PCB_VIA&>(item).GetZoneLayerOverride(layer);
    }
    throw core::EngineException(core::ErrorCode::k_Internal,
                                "item " + IdText(item.m_Uuid) + " is no pad and no via");
}

void WriteOverride(BOARD_ITEM& item, const PCB_LAYER_ID layer, const ZONE_LAYER_OVERRIDE value)
{
    if (item.Type() == PCB_PAD_T) {
        static_cast<PAD&>(item).SetZoneLayerOverride(layer, value);
    } else if (item.Type() == PCB_VIA_T) {
        static_cast<PCB_VIA&>(item).SetZoneLayerOverride(layer, value);
    } else {
        throw core::EngineException(core::ErrorCode::k_Internal,
                                    "item " + IdText(item.m_Uuid) + " is no pad and no via");
    }
}
// NOLINTEND(cppcoreguidelines-pro-type-static-cast-downcast)

// One zone's fill as it is now (M2-T3's zone spike, SaveFills). A zone with no net reports every polygon as
// an island (zone.cpp), so only zones with a net need the island flags recorded.
ZoneFillSnapshot SnapshotOf(ZONE& zone)
{
    ZoneFillSnapshot snapshot{&zone, IdText(zone.m_Uuid), zone.IsFilled(), zone.NeedRefill(), {}};
    for (const PCB_LAYER_ID layer : zone.GetLayerSet().Seq()) {
        if (!zone.HasFilledPolysForLayer(layer)) {
            continue;
        }
        ZoneLayerFill layerFill{layer, *zone.GetFilledPolysList(layer), {}, zone.GetFillFlag(layer) != 0};
        if (zone.GetNetCode() >= 1) {
            for (int i = 0; i < layerFill.polygons.OutlineCount(); ++i) {
                if (zone.IsIsland(layer, i)) {
                    layerFill.islands.push_back(i);
                }
            }
        }
        snapshot.layers.push_back(std::move(layerFill));
    }
    return snapshot;
}

// The saved fill written back into its zone: emptied first, then every saved layer with its islands, its fill
// flag and KiCad's fill hash, then the zone's own "filled" and "needs a refill" marks.
void WriteFill(const ZoneFillSnapshot& snapshot)
{
    snapshot.zone->UnFill();
    for (const ZoneLayerFill& layerFill : snapshot.layers) {
        snapshot.zone->SetFilledPolysList(layerFill.layer, layerFill.polygons);
        for (const int island : layerFill.islands) {
            snapshot.zone->SetIsIsland(layerFill.layer, island);
        }
        snapshot.zone->SetFillFlag(layerFill.layer, layerFill.isLayerFilled);
        snapshot.zone->BuildHashValue(layerFill.layer);
    }
    snapshot.zone->SetIsFilled(snapshot.isFilled);
    snapshot.zone->SetNeedRefill(snapshot.needsRefill);
}

} // namespace

std::vector<ZONE*> CopperZones(BOARD& board)
{
    std::vector<ZONE*> zones;
    for (ZONE* zone : board.Zones()) {
        if (!zone->GetIsRuleArea() && zone->IsOnCopperLayer() && zone->GetNumCorners() > 2) {
            zones.push_back(zone);
        }
    }
    return zones;
}

SavedZoneFills SaveZoneFills(BOARD& board)
{
    SavedZoneFills saved;
    for (ZONE* zone : CopperZones(board)) {
        saved.zones.push_back(SnapshotOf(*zone));
    }
    return saved;
}

void StageZoneFillRestore(const SavedZoneFills& saved, BOARD_COMMIT& commit)
{
    for (const ZoneFillSnapshot& snapshot : saved.zones) {
        commit.Modify(snapshot.zone);
        WriteFill(snapshot);
    }
}

SavedZoneFills SavePartZoneFills(const std::vector<FOOTPRINT*>& footprints)
{
    SavedZoneFills saved;
    for (FOOTPRINT* footprint : footprints) {
        for (ZONE* zone : footprint->Zones()) {
            if (!zone->GetIsRuleArea() && zone->IsOnCopperLayer()) {
                saved.zones.push_back(SnapshotOf(*zone));
            }
        }
    }
    return saved;
}

void CheckPartZoneFills(const std::vector<std::shared_ptr<const SavedZoneFills>>& saves,
                        const std::set<const FOOTPRINT*>& footprints)
{
    for (const std::shared_ptr<const SavedZoneFills>& save : saves) {
        for (const ZoneFillSnapshot& snapshot : save->zones) {
            if (!footprints.contains(snapshot.zone->GetParentFootprint())) {
                throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                            "the record's saved fill of zone " + snapshot.zoneId +
                                                " is not of a part the record puts back");
            }
        }
    }
}

void WritePartZoneFills(const std::vector<std::shared_ptr<const SavedZoneFills>>& saves)
{
    std::set<const ZONE*> written;
    for (const std::shared_ptr<const SavedZoneFills>& save : saves) { // oldest first: the first save wins
        for (const ZoneFillSnapshot& snapshot : save->zones) {
            if (written.insert(snapshot.zone).second) {
                WriteFill(snapshot);
            }
        }
    }
}

std::size_t SavedFillBytes(const SavedZoneFills& saved)
{
    using Triangulated = SHAPE_POLY_SET::TRIANGULATED_POLYGON;
    std::size_t bytes = sizeof(SavedZoneFills);
    for (const ZoneFillSnapshot& snapshot : saved.zones) {
        bytes += sizeof(snapshot) + snapshot.zoneId.size();
        for (const ZoneLayerFill& layerFill : snapshot.layers) {
            const SHAPE_POLY_SET& polygons = layerFill.polygons;
            bytes += sizeof(layerFill) + layerFill.islands.size() * sizeof(int);
            for (int outline = 0; outline < polygons.OutlineCount(); ++outline) {
                const SHAPE_POLY_SET::POLYGON& polygon = polygons.CPolygon(outline);
                bytes += sizeof(SHAPE_POLY_SET::POLYGON);
                for (const SHAPE_LINE_CHAIN& chain : polygon) { // the outline, then its holes
                    bytes += sizeof(chain) + chain.CPoints().size() * sizeof(VECTOR2I) +
                             chain.CShapes().size() *
                                 sizeof(std::remove_cvref_t<decltype(chain.CShapes())>::value_type) +
                             chain.CArcs().size() *
                                 sizeof(std::remove_cvref_t<decltype(chain.CArcs())>::value_type);
                }
            }
            // The copy keeps KiCad's triangulation when it was up to date (SHAPE_POLY_SET's copy
            // constructor).
            for (unsigned int part = 0; part < polygons.TriangulatedPolyCount(); ++part) {
                const Triangulated* triangles = polygons.TriangulatedPolygon(static_cast<int>(part));
                bytes += sizeof(std::unique_ptr<Triangulated>) + sizeof(Triangulated) +
                         triangles->GetVertexCount() * sizeof(VECTOR2I) +
                         triangles->GetTriangleCount() * sizeof(Triangulated::TRI);
            }
        }
    }
    return bytes;
}

std::vector<ZoneLayerDigest> ZoneFillDigests(const SavedZoneFills& saved)
{
    std::vector<ZoneLayerDigest> digests;
    for (const ZoneFillSnapshot& snapshot : saved.zones) {
        for (const ZoneLayerFill& layerFill : snapshot.layers) {
            // KiCad's own value (zone.cpp BuildHashValue): the filled polygons' hash. HASH_128 is a
            // union, per KiCad's own read.
            const HASH_128 hash = layerFill.polygons.GetHash();
            // NOLINTBEGIN(cppcoreguidelines-pro-type-union-access): KiCad's own union's members.
            digests.push_back({snapshot.zoneId, static_cast<std::int32_t>(layerFill.layer), hash.Value64[0],
                               hash.Value64[1]});
            // NOLINTEND(cppcoreguidelines-pro-type-union-access)
        }
    }
    return digests;
}

std::vector<ZoneLayerDigest> ZoneFillDigests(BOARD& board)
{
    return ZoneFillDigests(SaveZoneFills(board));
}

std::vector<ZoneOverrideSnapshot> SaveZoneOverrides(BOARD& board)
{
    std::vector<ZoneOverrideSnapshot> saved;
    const LSET copper = LSET::AllCuMask(board.GetCopperLayerCount());
    for (FOOTPRINT* footprint : board.Footprints()) {
        for (PAD* pad : footprint->Pads()) {
            const std::string padId = IdText(pad->m_Uuid);
            for (const PCB_LAYER_ID layer : copper.Seq()) {
                saved.push_back({pad, padId, layer, pad->GetZoneLayerOverride(layer)});
            }
        }
    }
    for (PCB_TRACK* track : board.Tracks()) {
        if (track->Type() != PCB_VIA_T) { // explicit: told apart by its type
            continue;
        }
        // KiCad's own idiom: type checked with Type(), then static_cast (CODING_STANDARD §9.1).
        auto* via = static_cast<PCB_VIA*>(track); // NOLINT(cppcoreguidelines-pro-type-static-cast-downcast)
        const std::string viaId = IdText(via->m_Uuid);
        for (const PCB_LAYER_ID layer : copper.Seq()) {
            saved.push_back({via, viaId, layer, via->GetZoneLayerOverride(layer)});
        }
    }
    return saved;
}

void ApplyZoneOverrides(BOARD& board, const std::vector<ZoneOverrideSnapshot>& saved)
{
    // All-or-nothing: every item found and type-checked before anything is changed.
    std::vector<BOARD_ITEM*> items;
    items.reserve(saved.size());
    for (const ZoneOverrideSnapshot& snapshot : saved) {
        BOARD_ITEM* item = board.ResolveItem(IdOf(snapshot.itemId), true);
        if (item == nullptr) { // ResolveItem hands back null when the ID is unknown (aAllowNullptrReturn)
            throw core::EngineException(core::ErrorCode::k_NotFound, "no item with ID " + snapshot.itemId);
        }
        // ReadOverride throws for anything that is no pad and no via.
        static_cast<void>(ReadOverride(*item, snapshot.layer));
        items.push_back(item);
    }
    for (std::size_t i = 0; i < saved.size(); ++i) {
        WriteOverride(*items[i], saved[i].layer, saved[i].value);
    }
}

} // namespace perfboard::kicad
