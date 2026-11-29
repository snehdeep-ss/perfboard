// ScopedDrcView: which of the board's items each narrowed run of the scoped DRC (ScopedDrc) sees. Moved out
// of ScopedDrc.cpp in M5-T8a, when the place view came in.
//
// Internal: includes KiCad headers, so only this library's own .cpp files may include it.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/kicad/ScopedDrc.hpp"

#include <board.h>
#include <drc/drc_item.h>
#include <footprint.h>
#include <math/box2.h>
#include <pcb_track.h>
#include <set>
#include <string>
#include <vector>

namespace perfboard::kicad {

// The parts the scoped DRC treats apart, read once from the board (ScopedDrc's constructor). A placement edit
// can't change which parts these are: it changes no part's own items.
struct SpecialParts
{
    std::set<const FOOTPRINT*> outline; // carry a board edge: any graphic on Edge.Cuts or Margin (M5-T7b)
    std::set<const FOOTPRINT*> keepout; // carry a rule area, a keepout (M5-T8a)
    // Stay in every narrowed list, near or far: the outline parts (their edges are the board's for every
    // item), the keepout parts (a track far from the edit can lie under one), and, on a board whose rules
    // find areas by name, every part that carries a zone (a rule may name one of its zones).
    std::set<const FOOTPRINT*> kept;
    // The board's rules find things by place (intersectsArea, intersectsCourtyard and the like:
    // DRC_ENGINE::HasGeometryDependentRules). Then every part is a place part: any rule may name its
    // courtyard or one of its zones.
    bool hasPlaceRules = false;
    // The board has a barcode (a drawing or a part's graphic): KiCad's built-in physical clearance round it
    // applies (NearCaches::SetHasBarcode). An edit can't add or remove one.
    bool hasBarcode = false;

    // A place part changes, by moving, which rules hold for the items under its old and new place, though
    // they didn't move: a keepout it carries (KiCad's own keepout rules), or a courtyard or zone a rule finds
    // by place.
    [[nodiscard]] bool IsPlacePart(const FOOTPRINT* footprint) const
    {
        return hasPlaceRules || keepout.contains(footprint);
    }
};

// The footprints of `parts`, in their order. Throws core::EngineException k_NotFound for an ID the board has
// no footprint for. The IDs must be well-formed (ours, never a caller's text: KicadIds.hpp's IdOf).
[[nodiscard]] std::vector<FOOTPRINT*> FindParts(BOARD& board, const std::vector<PartBox>& parts);

// Reads the special parts of `board`; `hasPlaceRules` as the board's DRC engine says.
[[nodiscard]] SpecialParts ReadSpecialParts(const BOARD& board, bool hasPlaceRules);

// Where the edit acts, each place grown by the board's reach.
struct EditPlaces
{
    std::vector<BOX2I> now;    // each moved part and each re-netted item as it is now
    std::vector<BOX2I> before; // each moved part as it was just before the edit
    // Each moved place part, now and before (SpecialParts::IsPlacePart): what lies here is judged again,
    // moved or not (the place view, ScopedDrcResult::placeScope).
    std::vector<BOX2I> place;
    int reachNm = 0;    // BoardReachNm: how far a place view item pairs (ScopedDrcView.cpp, PlaceNear)
    std::set<int> nets; // the moved parts' pads' nets, the re-netted items' old and new
    std::vector<PCB_TRACK*> reNettedTracks; // their net's class can judge them differently now
};

// `moved`: the edit's parts as they are now, in the edit's order; `reachNm`: BoardReachNm.
[[nodiscard]] EditPlaces MakeEditPlaces(BOARD& board, const std::vector<FOOTPRINT*>& moved,
                                        const ScopedDrcEdit& edit, int reachNm, const SpecialParts& special);

// What each narrowed run sees, every list in the board's own order.
struct NearItems
{
    std::vector<std::string> danglingScope; // the IDs of touchedTracks
    // The IDs of every item in the place view, its parts' own items too; not the board edges and zones (in
    // every list).
    std::vector<std::string> placeScope;
    TRACKS nearTracks; // the pair run: near the edit, or within the reach of a place view item
    FOOTPRINTS nearFootprints;
    DRAWINGS nearDrawings;
    TRACKS partOnlyTracks;     // the one-item run: the re-netted tracks, and the place view's
    FOOTPRINTS partOnly;       // the moved parts, the kept parts, the place view's
    DRAWINGS partOnlyDrawings; // the board edges, and the place view's
    TRACKS touchedTracks; // the connectivity run: the touched nets' tracks, and those near each part's places
    ZONES zones;          // the rule areas; every zone on a board with place rules (a rule may name a pour)
};

// What a check of parts named keeps (M5-T8b, ScopedDrcParts.cpp): the findings that name one of `ids` (the
// parts' items and the place view's), and every unconnected_items finding on one of `nets` (the parts' pads'
// nets). KiCad picks which pairs of a net it reports unconnected, so they are judged per net, never one by
// one (B284).
struct PartsFilter
{
    std::set<std::string> ids;
    std::set<int> nets;
};

// The filter for `parts`: their IDs and those of every item they hold (fields, pads, zones, graphics: any can
// be the one a finding names), the place view's IDs (already with its parts' own items), and `nets`.
[[nodiscard]] PartsFilter PartsFilterOf(const std::vector<FOOTPRINT*>& parts,
                                        const std::vector<std::string>& placeScope,
                                        const std::set<int>& nets);

// Whether a check of parts named keeps the finding `item`. Looks items up on the board: call it once the
// board's lists are whole again.
[[nodiscard]] bool IsKeptByParts(const BOARD& board, const DRC_ITEM& item, const PartsFilter& filter);

[[nodiscard]] NearItems SelectItems(BOARD& board, const std::vector<FOOTPRINT*>& moved,
                                    const EditPlaces& places, const SpecialParts& special);

} // namespace perfboard::kicad
