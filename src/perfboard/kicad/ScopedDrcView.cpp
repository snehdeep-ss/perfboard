// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/ScopedDrcView.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/ErrorCode.hpp"
#include "perfboard/kicad/KicadIds.hpp"

#include <algorithm>
#include <board_connected_item.h>
#include <board_item.h>
#include <cstddef>
#include <iterator>
#include <pad.h>
#include <utility>
#include <zone.h>

namespace perfboard::kicad {

namespace {

bool IsOutline(const BOARD_ITEM& item)
{
    return item.IsOnLayer(Edge_Cuts) || item.IsOnLayer(Margin);
}

bool HasOutline(const FOOTPRINT& footprint)
{
    return std::ranges::any_of(footprint.GraphicalItems(),
                               [](const BOARD_ITEM* item) { return IsOutline(*item); });
}

bool IsBarcode(const BOARD_ITEM* item)
{
    return item->Type() == PCB_BARCODE_T;
}

bool HasRuleArea(const FOOTPRINT& footprint)
{
    return std::ranges::any_of(footprint.Zones(), [](const ZONE* zone) { return zone->GetIsRuleArea(); });
}

bool IsTrackOrVia(const BOARD_ITEM& item)
{
    return item.Type() == PCB_TRACE_T || item.Type() == PCB_ARC_T || item.Type() == PCB_VIA_T;
}

int NetCodeOf(const BOARD_ITEM& item)
{
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): IsConnected() checked first (§9.1)
    return item.IsConnected() ? static_cast<const BOARD_CONNECTED_ITEM&>(item).GetNetCode() : 0;
}

bool Meets(const std::vector<BOX2I>& areas, const BOX2I& box)
{
    return std::ranges::any_of(areas, [&box](const BOX2I& area) { return area.Intersects(box); });
}

std::vector<BOX2I> Grown(std::vector<BOX2I> boxes, const int byNm)
{
    for (BOX2I& box : boxes) {
        box.Inflate(byNm);
    }
    return boxes;
}

// An item's ID and those of every item it holds (a footprint's fields, pads, zones and graphics; a table's
// cells): any of them can be the one a finding names.
void AddIds(const BOARD_ITEM& item, std::vector<std::string>& ids)
{
    ids.push_back(IdText(item.m_Uuid));
    item.RunOnChildren([&ids](const BOARD_ITEM* child) { ids.push_back(IdText(child->m_Uuid)); },
                       RECURSE_MODE::RECURSE);
}

} // namespace

std::vector<FOOTPRINT*> FindParts(BOARD& board, const std::vector<PartBox>& parts)
{
    std::vector<FOOTPRINT*> found;
    for (const PartBox& part : parts) {
        BOARD_ITEM* item = board.ResolveItem(IdOf(part.footprintId), /* aAllowNullptrReturn */ true);
        if (item == nullptr || item->Type() != PCB_FOOTPRINT_T) {
            throw core::EngineException(core::ErrorCode::k_NotFound,
                                        "scoped DRC: no footprint with ID " + part.footprintId);
        }
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): Type() checked above (§9.1)
        found.push_back(static_cast<FOOTPRINT*>(item));
    }
    return found;
}

SpecialParts ReadSpecialParts(const BOARD& board, const bool hasPlaceRules)
{
    SpecialParts special;
    special.hasPlaceRules = hasPlaceRules;
    special.hasBarcode = std::ranges::any_of(board.Drawings(), IsBarcode) ||
                         std::ranges::any_of(board.Footprints(), [](const FOOTPRINT* footprint) {
                             return std::ranges::any_of(footprint->GraphicalItems(), IsBarcode);
                         });
    for (const FOOTPRINT* footprint : board.Footprints()) {
        const bool hasOutline = HasOutline(*footprint);
        const bool hasRuleArea = HasRuleArea(*footprint);
        if (hasOutline) {
            special.outline.insert(footprint);
        }
        if (hasRuleArea) {
            special.keepout.insert(footprint);
        }
        if (hasOutline || hasRuleArea || (hasPlaceRules && !footprint->Zones().empty())) {
            special.kept.insert(footprint);
        }
    }
    return special;
}

EditPlaces MakeEditPlaces(BOARD& board, const std::vector<FOOTPRINT*>& moved, const ScopedDrcEdit& edit,
                          const int reachNm, const SpecialParts& special)
{
    PB_PRECONDITION(moved.size() == edit.movedParts.size(),
                    "MakeEditPlaces: one footprint for each moved part");
    EditPlaces places;
    std::vector<BOX2I> place;
    for (std::size_t i = 0; i < moved.size(); ++i) {
        const FOOTPRINT* footprint = moved[i];
        places.now.push_back(footprint->GetBoundingBox());
        for (const PAD* pad : footprint->Pads()) {
            places.nets.insert(pad->GetNetCode());
        }
        const PartBox& part = edit.movedParts[i];
        const VECTOR2I origin(static_cast<int>(part.min.x.GetValue()),
                              static_cast<int>(part.min.y.GetValue()));
        const VECTOR2I end(static_cast<int>(part.max.x.GetValue()), static_cast<int>(part.max.y.GetValue()));
        places.before.emplace_back(origin, end - origin);
        if (special.IsPlacePart(footprint)) {
            place.push_back(places.now.back());
            place.push_back(places.before.back());
        }
    }
    for (const NetChange& change : edit.reNetted) {
        places.nets.insert(change.oldNetCode);
        BOARD_ITEM* item = board.ResolveItem(IdOf(change.itemId), /* aAllowNullptrReturn */ true);
        if (item == nullptr) {
            continue;
        }
        places.now.push_back(item->GetBoundingBox());
        places.nets.insert(NetCodeOf(*item));
        if (IsTrackOrVia(*item)) {
            // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): Type() checked (§9.1)
            places.reNettedTracks.push_back(static_cast<PCB_TRACK*>(item));
        }
    }
    places.now = Grown(std::move(places.now), reachNm);
    places.before = Grown(std::move(places.before), reachNm);
    places.place = Grown(std::move(place), reachNm);
    places.reachNm = reachNm;
    places.nets.erase(0);
    return places;
}

namespace {

// Where the place view's items reach: one box round all of them (each item's own box, not only the place:
// a long track or a big part in the view pairs with items far from the moved part), grown by the reach. Empty
// if the edit moved no place part. More than the exact union, never less, so the pair run sees every partner.
// The board edges are left out: they are in every narrowed list, and a finding that names one names the item
// it pairs with too.
std::vector<BOX2I> PlaceNear(BOARD& board, const EditPlaces& places)
{
    if (places.place.empty()) {
        return {};
    }
    BOX2I around = places.place.front();
    const auto add = [&](const BOX2I& box) {
        if (Meets(places.place, box)) {
            around.Merge(box);
        }
    };
    for (const PCB_TRACK* track : board.Tracks()) {
        add(track->GetBoundingBox());
    }
    for (const FOOTPRINT* footprint : board.Footprints()) {
        add(footprint->GetBoundingBox());
    }
    for (const BOARD_ITEM* item : board.Drawings()) {
        if (!IsOutline(*item)) {
            add(item->GetBoundingBox());
        }
    }
    for (const BOX2I& box : places.place) {
        around.Merge(box);
    }
    around.Inflate(places.reachNm);
    return {around};
}

// Where an item lies against the edit's places.
struct Where
{
    bool isNearNow = false; // within the reach of a moved part or a re-netted item as it is now
    bool isInPlace = false; // in the place view
    bool isNear = false;    // seen by the pair run: near now, or within the reach of a place view item
};

Where Locate(const EditPlaces& places, const std::vector<BOX2I>& placeNear, const BOX2I& box)
{
    Where where{.isNearNow = Meets(places.now, box), .isInPlace = Meets(places.place, box), .isNear = false};
    where.isNear = where.isNearNow || Meets(placeNear, box);
    return where;
}

void SelectTracks(BOARD& board, const EditPlaces& places, const std::vector<BOX2I>& placeNear,
                  NearItems& items)
{
    for (PCB_TRACK* track : board.Tracks()) {
        const BOX2I box = track->GetBoundingBox();
        const Where where = Locate(places, placeNear, box);
        if (where.isNear) {
            items.nearTracks.push_back(track);
        }
        if (where.isInPlace) {
            items.partOnlyTracks.push_back(track);
            items.placeScope.push_back(IdText(track->m_Uuid));
        } else if (std::ranges::find(places.reNettedTracks, track) != places.reNettedTracks.end()) {
            items.partOnlyTracks.push_back(track);
        }
        if (where.isNearNow || Meets(places.before, box) || places.nets.contains(track->GetNetCode())) {
            items.touchedTracks.push_back(track);
            items.danglingScope.push_back(IdText(track->m_Uuid));
        }
    }
}

void SelectFootprints(BOARD& board, const std::vector<FOOTPRINT*>& moved, const EditPlaces& places,
                      const std::vector<BOX2I>& placeNear, const SpecialParts& special, NearItems& items)
{
    for (FOOTPRINT* footprint : board.Footprints()) {
        const Where where = Locate(places, placeNear, footprint->GetBoundingBox());
        const bool isKept = special.kept.contains(footprint);
        if (isKept || where.isNear) {
            items.nearFootprints.push_back(footprint);
        }
        if (where.isInPlace) {
            AddIds(*footprint, items.placeScope);
        }
        if (isKept || where.isInPlace || std::ranges::find(moved, footprint) != moved.end()) {
            items.partOnly.push_back(footprint);
        }
    }
}

void SelectDrawings(BOARD& board, const EditPlaces& places, const std::vector<BOX2I>& placeNear,
                    NearItems& items)
{
    for (BOARD_ITEM* item : board.Drawings()) {
        const Where where = Locate(places, placeNear, item->GetBoundingBox());
        const bool isEdge = IsOutline(*item);
        if (isEdge || where.isNear) {
            items.nearDrawings.push_back(item);
        }
        if (isEdge || where.isInPlace) {
            items.partOnlyDrawings.push_back(item);
        }
        if (where.isInPlace && !isEdge) { // an edge's findings name the item it pairs with
            AddIds(*item, items.placeScope);
        }
    }
}

// A board zone is never in the place view: a rule area is in every list, and what names a pour is left out.
void SelectZones(BOARD& board, const SpecialParts& special, NearItems& items)
{
    std::ranges::copy_if(board.Zones(), std::back_inserter(items.zones), [&special](const ZONE* zone) {
        return special.hasPlaceRules || zone->GetIsRuleArea();
    });
}

} // namespace

NearItems SelectItems(BOARD& board, const std::vector<FOOTPRINT*>& moved, const EditPlaces& places,
                      const SpecialParts& special)
{
    const std::vector<BOX2I> placeNear = PlaceNear(board, places);
    NearItems items;
    SelectTracks(board, places, placeNear, items);
    SelectFootprints(board, moved, places, placeNear, special, items);
    SelectDrawings(board, places, placeNear, items);
    SelectZones(board, special, items);
    return items;
}

} // namespace perfboard::kicad
