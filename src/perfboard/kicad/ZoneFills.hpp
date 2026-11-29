// ZoneFills: KiCad's zone fills and pad/via zone-layer overrides, saved into objects and put back
// (D1-T12, ADR-0012; BACKLOG B8, B108): undoing a routing import or a refill restores what the
// refill changed, zone by zone and layer by layer, without a refill. Since M5-T10 (B477) also the fills
// of the copper zones inside parts, which a placement undo puts back.
//
// It stays INSIDE the kicad library (it holds KiCad polygons, layers and item pointers, not plain
// data): a RoutingRecord books only each zone+layer's 128-bit fill hash and the override values
// (BoardEditor.hpp). After a process restart the record's blob is gone, and the undo falls back to a
// refill of the older state, which D1-T2 proved repeatable.
//
// The overrides are read and written directly on the items, like KiCad's zone filler does
// (zone_filler.cpp: outside any commit), but every item is checked first: all-or-nothing.
// Pads and vias are told apart by Type(), never as "not a pad, so a via".
//
// Internal: includes KiCad headers, so only this library's own .cpp files may include it.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

// KiCad's types the saved state is made of (this header is internal to the kicad library).
#include "perfboard/kicad/BoardEditor.hpp" // ZoneLayerDigest, the record's plain-data fill parts

#include <board_item.h> // ZONE_LAYER_OVERRIDE
#include <cstddef>
#include <cstdint>
#include <geometry/shape_poly_set.h> // SHAPE_POLY_SET
#include <layer_ids.h>               // PCB_LAYER_ID
#include <memory>
#include <set>
#include <string>
#include <vector>

// KiCad's classes, under KiCad's names (not ours, so our naming rule doesn't apply).
class BOARD;
class BOARD_COMMIT; // NOLINT(readability-identifier-naming): KiCad's class name
class ZONE;         // NOLINT(readability-identifier-naming): KiCad's class name

namespace perfboard::kicad {

// One zone fill, as saved: the zone (KiCad keeps ownership; no edit of ours removes a zone), its ID text, and
// its filled polygons per copper layer, with the layer's island flags and fill flag.
struct ZoneLayerFill
{
    PCB_LAYER_ID layer = UNDEFINED_LAYER;
    SHAPE_POLY_SET polygons;
    std::vector<int> islands; // which of `polygons`' outlines the zone counts as islands
    bool isLayerFilled = false;
};

struct ZoneFillSnapshot
{
    ZONE* zone = nullptr; // never null; KiCad owns it (like BOARD::Tracks()' items)
    std::string zoneId;   // the zone's ID text, for digest lookups and checks
    bool isFilled = false;
    bool needsRefill = false; // KiCad's own "needs a refill" mark (M5-T10: put back with the fill)
    std::vector<ZoneLayerFill> layers;
};

struct SavedZoneFills
{
    // board.Zones() order (a routing import never reorders zones); for a part's zones, the parts' order, then
    // each part's own zone order
    std::vector<ZoneFillSnapshot> zones;
};

// Every pad's and via's zone-layer override on every copper layer, in board order (what the zone
// filler sets outside commits; BACKLOG B8).
struct ZoneOverrideSnapshot
{
    BOARD_ITEM* item = nullptr;
    std::string itemId;
    PCB_LAYER_ID layer = UNDEFINED_LAYER;
    ZONE_LAYER_OVERRIDE value = ZLO_NONE;
};

// The copper zones to fill: no rule area, on a copper layer, with a real outline, as KiCad's own headless
// refill picks them (M2-T3's zone spike).
[[nodiscard]] std::vector<ZONE*> CopperZones(BOARD& board);

// Saves board.Zones()'s fills (M2-T3's zone spike, SaveFills). Zones with no net report every polygon
// as an island (zone.cpp), so only they need the island flags recorded.
[[nodiscard]] SavedZoneFills SaveZoneFills(BOARD& board);

// Stages `saved` back into `commit` (one Modify per zone first). The caller pushes the commit with
// SKIP_CONNECTIVITY | ZONE_FILL_OP and calls BuildConnectivity itself.
void StageZoneFillRestore(const SavedZoneFills& saved, BOARD_COMMIT& commit);

// M5-T10 (B477): the fills of every copper zone (no rule area) inside `footprints`, filled or not, before a
// placement commit changes them. KiCad empties a part's own zones whenever the part moves, turns or flips
// (ZONE::OnFootprintTransformed), and its zone fill fills only the board's zones
// (ZONE_FILLER_TOOL::FillAllZones takes BOARD::Zones()), so a placement undo must put them back itself.
// Unfilled ones are saved too, so that of several saves the oldest is always the state to go back to. Empty
// when the parts have no copper zone.
[[nodiscard]] SavedZoneFills SavePartZoneFills(const std::vector<FOOTPRINT*>& footprints);

// Checks that every zone of `saves` is a zone of one of `footprints` (the parts a placement undo puts back):
// throws core::EngineException k_InvalidArgument, naming the zone, otherwise. Changes nothing.
void CheckPartZoneFills(const std::vector<std::shared_ptr<const SavedZoneFills>>& saves,
                        const std::set<const FOOTPRINT*>& footprints);

// Writes the fills of `saves` into their zones, while the commit that puts their parts back is staged (after
// the parts are back in place: a transform empties them). `saves` is oldest first; a zone saved more than
// once gets the oldest save, the state before the oldest edit.
void WritePartZoneFills(const std::vector<std::shared_ptr<const SavedZoneFills>>& saves);

// KiCad's zone+layer fill hashes (the digests a RoutingRecord books): KiCad's own value is the filled
// polygons' hash (zone.cpp BuildHashValue: shape_poly_set GetHash), so both forms are equal: over the
// board's zones as they are now, or over a saved snapshot (the same polygons). Only fills layers with
// filled polygons, in board order and per layer in the zone's layer order.
[[nodiscard]] std::vector<ZoneLayerDigest> ZoneFillDigests(BOARD& board);
[[nodiscard]] std::vector<ZoneLayerDigest> ZoneFillDigests(const SavedZoneFills& saved);

// An estimate of the saved fills' memory, for the journal's byte count (RoutingRecord::fillsBeforeBytes,
// UndoRecord::partFillsBytes): every polygon's points with KiCad's shape list beside them (one pair a point),
// arcs, islands and the triangulation the copy kept (L1-F2: points alone were about a tenth of it). Not the
// allocator's own overhead.
[[nodiscard]] std::size_t SavedFillBytes(const SavedZoneFills& saved);

[[nodiscard]] std::vector<ZoneOverrideSnapshot> SaveZoneOverrides(BOARD& board);

// Put the overrides back. Every item is found by ID and type-checked FIRST (all-or-nothing: throws
// core::EngineException k_NotFound for an unknown or wrong-typed item before any item is changed).
void ApplyZoneOverrides(BOARD& board, const std::vector<ZoneOverrideSnapshot>& saved);

} // namespace perfboard::kicad
