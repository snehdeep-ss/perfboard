// DrawingCompare: what KiCad drew set beside what the layout placed (M8b2-T6b; the lead's rules: T2.10 rule 1
// of docs/plan/milestones/M8b2-readable-drawing.md; BACKLOG B583, B590, B872). For every drawn item of the
// layout, KiCad's own item on the worker's schematic:
// - a part's unit: each pin's end where the layout's pin math puts it (schematic::LayoutPinEnds: K9's turn in
//   whole nm), and KiCad's body-and-pins box (GetBodyAndPinsBoundingBox) inside the layout's body box (A3);
// - every other item with a box (labels, power symbols, PWR_FLAGs, no-connect flags, fields, a power symbol's
//   Value, titles): how far KiCad's own box reaches past the layout's, by kind. Measured and said, not judged
//   here: the layout's boxes are T3's measured ones, rounded to whole nm, and a field's centre to KiCad's
//   unit;
// - B872: the layout's items that reach into KiCad's title block on their page (its default drawing sheet:
//   110 x 34 mm inside the 10 mm frame at the bottom right, so its top 44 mm above the paper's bottom edge).
// It changes nothing.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/schematic/Design.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"
#include "perfboard/schematic/SchematicLayout.hpp"

#include <cstdint>
#include <map>
#include <string>
#include <vector>

class SCHEMATIC;

namespace perfboard::kicad_sch {

// How far KiCad's own boxes of one kind of item reach past the layout's boxes of the same items.
struct BoxReach
{
    std::int64_t compared = 0;
    std::int64_t reachingOut = 0; // KiCad's box not inside the layout's
    std::int64_t worstNm = 0;     // the farthest any side reaches out
    std::string worst;            // that item, for the notes
};

struct DrawingCompare
{
    std::int64_t symbolsCompared = 0;
    std::int64_t pinsCompared = 0;
    std::vector<std::string> pinsOff; // "R1.2 on sheet s: KiCad at (x, y) nm, the layout at (x, y) nm"
    std::vector<std::string> bodiesNotHeld;
    // By kind: "field", "power value", "title", "local_label", "global_label", "power_symbol", "pwr_flag",
    // "no_connect".
    std::map<std::string, BoxReach> boxes;
    std::vector<std::string> inTitleBlock; // B872: the layout's items in the title block's box
    // A field item of the layout whose KiCad field was not found (its symbol, or the field on it): never
    // left out of the counts in silence.
    std::vector<std::string> fieldsNotFound;
};

// Sets the worker's schematic beside `layout` (the layout it was drawn from, with its design and symbol
// texts). Throws core::EngineException: k_Internal when a drawn item has no KiCad item (FindItem's rule);
// k_InvalidArgument when the layout's own pin math can't read a part (LayoutPinEnds, LayoutBoxOf).
[[nodiscard]] DrawingCompare CompareDrawing(SCHEMATIC& schematic, const schematic::SchematicLayout& layout,
                                            const schematic::Design& design,
                                            const schematic::SymbolTexts& symbolTexts);

} // namespace perfboard::kicad_sch
