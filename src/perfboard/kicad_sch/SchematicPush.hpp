// SchematicPush: one push's items for SchematicEditor (M8b-T6; split from SchematicEditor.cpp by meaning in
// M8b2-T6b, BACKLOG B864): what the edits take away, change and add, built before anything changes, then
// staged in one SCH_COMMIT; the census of every page's items (K8, B533); what a push left KiCad wanting to
// join (the needed-junction guard, T2.10 rule 2).
//
// Internal: includes KiCad headers, so only this library's own .cpp files may include it.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/kicad_sch/SchematicEditor.hpp"
#include "perfboard/kicad_sch/SchematicItems.hpp"
#include "perfboard/schematic/Design.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"
#include "perfboard/schematic/SchematicLayout.hpp"

#include <kiid.h>
#include <map>
#include <math/vector2d.h>
#include <memory>
#include <sch_commit.h>
#include <sch_field.h>
#include <string>
#include <vector>

class SCH_LABEL_BASE; // NOLINT(readability-identifier-naming): KiCad's class name
class SCH_SHEET;      // NOLINT(readability-identifier-naming): KiCad's class name
class SCH_SYMBOL;     // NOLINT(readability-identifier-naming): KiCad's class name
class TOOL_MANAGER;   // NOLINT(readability-identifier-naming): KiCad's class name

namespace perfboard::kicad_sch::push_detail {

// An item of the schematic and the page it is on.
struct OnPage
{
    SCH_ITEM* item = nullptr;
    SCH_SCREEN* screen = nullptr;
};

// A symbol whose fields the push changes (a part's fields set from the design, or placed where the layout's
// field items say), with its fields as they were.
struct FieldChange
{
    SCH_SYMBOL* symbol = nullptr;
    SCH_SCREEN* screen = nullptr;
    const schematic::Part* part = nullptr;               // its fields after; null: placed only
    std::vector<const schematic::DrawnItem*> partPlaces; // M8b2-T6b: its fields' places (a part's)
    const schematic::DrawnItem* valuePlace = nullptr;    // M8b2-T6b: a power symbol's Value's place
    std::vector<SCH_FIELD> before;
    AUTOPLACE_ALGO autoplacedBefore = AUTOPLACE_NONE; // how its fields were placed before (D3)
};

// A label whose text the push changes, with its text as it was.
struct TextChange
{
    SCH_LABEL_BASE* label = nullptr;
    SCH_SCREEN* screen = nullptr;
    wxString before;
    wxString after;
};

// M8b2-T6b: a sheet symbol the push moves (the readable drawing places the root page's sheet symbols anew;
// a sheet can't be taken away and made again, since it holds its page). The same size only.
struct SheetMove
{
    SCH_SHEET* sheet = nullptr;
    SCH_SCREEN* screen = nullptr;
    VECTOR2I by;
};

// One push's items: built first (anything that can fail does so before the schematic changes), then staged
// into the commit, pushed, and kept so the push can be undone.
struct StagedPush
{
    std::unique_ptr<SCH_COMMIT> commit;
    std::vector<std::unique_ptr<SCH_ITEM>> newItems; // built, not yet in the commit
    std::vector<SCH_SCREEN*> newItemScreens;         // each new item's page, in the same order
    std::vector<OnPage> toRemove;                    // found, not yet in the commit
    std::vector<OnPage> added;                       // in the commit; the schematic owns them after the push
    std::vector<OnPage> removed; // in the commit; ours after the push (no DELETE_REMOVED_ITEMS)
    std::vector<TextChange> texts;
    std::vector<FieldChange> fields;
    std::vector<SheetMove> sheetMoves;
    bool areSheetsMoved = false; // the sheet moves are made on the objects (they are, once staged)

    StagedPush() = default;
    StagedPush(const StagedPush&) = delete;
    StagedPush& operator=(const StagedPush&) = delete;
    StagedPush(StagedPush&&) = delete;
    StagedPush& operator=(StagedPush&&) = delete;
    ~StagedPush();
};

// Builds every edit and field change of the push (nothing changes yet), then stages it all in one commit:
// removals, text and field changes, sheet moves, then the new items. A part symbol with field items in
// `layoutAfter` gets its fields placed by them (PlacePartFields); one with none is placed by KiCad's field
// placement, as part 1's plain drawing does. Throws core::EngineException as SchematicEditor::Apply says.
void StageEdits(SCHEMATIC& schematic, TOOL_MANAGER& toolManager,
                const std::vector<schematic::DrawEdit>& edits, const schematic::Design& intended,
                const schematic::SchematicLayout& layoutAfter, StagedPush& staged);

// Puts every label text, field and sheet place the push changed back as it was (the undo's second commit, or
// a throw before or during the push).
void PutChangedBack(StagedPush& staged);

// The undo's second commit for a pushed `staged`: added items go, removed ones come back (the same objects,
// with their IDs), changed items are set back.
void StageUndo(SCH_COMMIT& undo, StagedPush& staged);

// Every item on every page, by its ID: what it is, for the census (B533) and the messages.
struct CensusItem
{
    std::string description;
    bool isWire = false;
    VECTOR2I start;
    VECTOR2I end;
};
using ItemCensus = std::map<KIID, CensusItem>;

[[nodiscard]] ItemCensus TakeCensus(SCHEMATIC& schematic);
// What the pages must hold after the push: `before` less the removed items, plus the added ones.
[[nodiscard]] ItemCensus ExpectedAfterPush(ItemCensus before, const StagedPush& staged);
// K8's guard (B533): KiCad's clean-up in the push took or made items the drawing did not stage. Throws
// core::EngineException (k_Internal) naming the items and, from `layoutAfter` and the edits' added items, the
// nets of the wires it merged or took (M8b2-T6b: "the clean-up merged wires of nets A and B").
void CheckCleanUpChangedNothing(const ItemCensus& expected, const ItemCensus& actual,
                                const schematic::SchematicLayout& layoutAfter,
                                const std::vector<schematic::DrawEdit>& edits);

// The needed-junction guard (T2.10 rule 2, K6): on every page the push changed, KiCad's own list of needed
// junctions (SCH_SCREEN::GetNeededJunctions given every item of the page, as KiCad's load repair gives it,
// eeschema/schematic.cpp:2340-2353). Each point with the nets there: the wires, labels, junctions and power
// symbols of the layout and the edits at it, and the intended design's nets of KiCad's pins at it.
[[nodiscard]] std::vector<WouldJoin> FindNeededJunctions(SCHEMATIC& schematic, const StagedPush& staged,
                                                         const schematic::Design& intended,
                                                         const schematic::SchematicLayout& layoutAfter,
                                                         const std::vector<schematic::DrawEdit>& edits);

} // namespace perfboard::kicad_sch::push_detail
