// TidyLayout: the readable drawing's placement, M8b-2's "lay out the whole sheet" (M8b2-T6a-1; the lead's
// rules: T2.9 of docs/plan/milestones/M8b2-readable-drawing.md, A1 to A19). From the design alone, as if
// every part came at once: each anchor with its small parts as a block, each small part at the free place
// nearest to where its role wants it, rail rows at the chips, connectors at the page's edges, blocks in rows
// by the nets they share, power symbols in three shapes, wires only where a rule makes them (lanes and rail
// rows), a label on every pin no such wire reaches, group titles: the labelled form. Then each page is wired
// (M8b2-T6a-2, TidyWiring.hpp): the router joins each net's pieces, one label a piece stays.
//
// Its drawing is legal by construction: every pin has a room for its label (A5), every part is put only where
// its whole footprint is free (A7), so H1 holds by how parts are placed. CheckLayout runs on every layout
// before it is given out (A18): a finding there is our own bug, refused as INTERNAL.
//
// A pure function, no KiCad: the same inputs give the same bytes. The KiCad half that draws it is M8b2-T6b's.
// A transaction draws by the same rules step by step (DrawTransaction, TidyStep.hpp, M8b2-T7); LayoutSheets
// lays whole sheets out at once for the KiCad-free runner (tests/unit/schematic/DesignScoreTest.cpp) and the
// tidy op of M8b2-T8.
#pragma once

#include "perfboard/schematic/Design.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"
#include "perfboard/schematic/SchematicLayout.hpp"

#include <map>
#include <set>
#include <string>
#include <vector>

namespace perfboard::schematic {

struct WiringFinding; // WiringChecks.hpp (not included here: its SheetLabel is not SheetView.hpp's)

// The named sheets of `design` (a sheet's name; "" is the root page) laid out anew on top of `before`: every
// part placement and item of those pages is forgotten and made again; other pages stay byte for byte; #PWR
// and #FLG numbers go on counting up from `before`'s. Each named sheet chooses its own page (Q103 a, T2.9 A1
// and A17): A3; only when A3 is refused SHEET_FULL, A2; then A1. The page taken is in the layout's page
// records and in the sheet's note; a sheet on A3 has no record. The texts of the design's symbols are
// `symbolTexts` (by libId). A refusal leaves `before` and gives no edits: UNKNOWN_SHEET (a name the design
// does not have), NO_SYMBOL_TEXT, BAD_SYMBOL, PIN_OFF_GRID, DRAWING_OVERLAP (a symbol's own pins or rooms
// clash: A4; or a part's field finds no free place: A6), SHEET_FULL (the page is full: the rows of blocks, a
// connector column, the sheet symbols or the loose row do not fit, or a block is bigger than its room, on A1
// too: the message says so, and the hint is the cure of the case found on A1; a part with no place in its
// block goes to the loose row instead, M8b2-T6a-1b D5; T2.5 rule 9), or INTERNAL (our own bug: CheckLayout
// found a fault in the drawing made, the findings named; or a rule the layout keeps did not hold, such as a
// pin a row or a lane needs that the drawing lacks). The edits are DiffLayouts(before, after).
//
// M8b2-T6a-2 (T2.9b): each page is then wired. Its labelled form (a label on every piece of a net) is what
// the router starts from: it joins each net's pieces where its search finds a way, one label a piece stays,
// and a net whose wires a check faults is put back to its labelled form (W6; the sheet's note names it). A
// failed join keeps its labels: the wiring never refuses. `options.isWired` false gives the labelled form
// alone.
struct LayoutOptions
{
    bool isWired = true;
};
[[nodiscard]] DrawResult LayoutSheets(const SchematicLayout& before, const Design& design,
                                      const SymbolTexts& symbolTexts, const std::vector<std::string>& sheets,
                                      const LayoutOptions& options = {});

// What the answer says of the pages (Q103 a): for each note of a sheet drawn on a page bigger than A3, in the
// notes' order, one plain sentence: "sheet power is drawn on A2: it did not fit A3", "the root page is drawn
// on A1: it did not fit A3 or A2". None when every page is A3. M8b2-T7: a note of a page the step-by-step
// drawing grew says so instead: "sheet power grew from A3 to A2: the new parts did not fit A3".
[[nodiscard]] std::vector<std::string> SheetPageNotes(const std::vector<SheetLayoutNote>& notes);

// The readable drawing's checks (A18, T2.8's "CheckLayout gains", B571) on the given pages of `layout`: each
// page is put into CheckWiring's plain form (WiringChecks.hpp) from the layout's items, the design's nets and
// the symbols' pins, and checked. Each pin that can carry a label has its room (A5) unless a rule-made wire
// joins it to another pin's lane (a tap's signal pin, a series part's pin that faces its attach pin): such a
// pin has its stub and no room (the lead's reading of A8, B571). The boxes are the layout's own (body boxes,
// fields, labels, power symbols, flags, titles, sheet symbols), so "box_overlap" is H1 on the layout's
// boxes. Sorted; empty when the pages hold every rule. Throws core::EngineException (k_InvalidArgument) when
// a drawn part is not in the design or its symbol text is missing or does not read.
[[nodiscard]] std::vector<DrawingProblem> CheckLayout(const SchematicLayout& layout, const Design& design,
                                                      const SymbolTexts& symbolTexts,
                                                      const std::vector<std::string>& sheets);

// CheckLayout's findings on one page, with the nets each names (WiringFinding::nets; a "pin_not_reached"
// names its pin's net, a "box_overlap" the nets of its labels): T2.9b W6 puts a wired net back by them.
// Sorted. Throws as CheckLayout does.
[[nodiscard]] std::vector<WiringFinding> CheckLayoutPage(const SchematicLayout& layout, const Design& design,
                                                         const SymbolTexts& symbolTexts,
                                                         const std::string& sheet);

// M8b2-T7: the pins of one page that have a room in `layout` (A5), by the rule above (a pin that can carry a
// label, unless a rule-made wire joins it to another pin's lane), as PinRef::ToText gives them ("R1.2").
// Throws as CheckLayout does.
[[nodiscard]] std::set<std::string> PinsWithRooms(const SchematicLayout& layout, const Design& design,
                                                  const SymbolTexts& symbolTexts, const std::string& sheet);
// M8b2-T8f (B929 item 2): the same pins, each with its room's net and lane points (they grow with its net's
// label: a longer name, a global label for a net that now crosses sheets). Throws as CheckLayout does.
struct PinRoom
{
    std::string net;
    std::vector<PointNm> lanePointsNm;
};
[[nodiscard]] std::map<std::string, PinRoom> RoomsOf(const SchematicLayout& layout, const Design& design,
                                                     const SymbolTexts& symbolTexts,
                                                     const std::string& sheet);

// The layout's own H1 (T2.5 rule 5) on one page: every pair of the layout's boxes that overlap, as
// "box_overlap" findings of CheckLayout give them (the same boxes, counted apart).
[[nodiscard]] std::int32_t CountOverlaps(const SchematicLayout& layout, const Design& design,
                                         const SymbolTexts& symbolTexts, const std::string& sheet);

// The edits that turn `before` into `after`, a pure function of the two (T2.9, "The layout's memory"; T7's
// undo needs it): items by their key; an item gone is removed, a new one added, one whose only change is a
// label's text gets a "set text" edit, any other change is a remove and an add. Removes in `before`'s order,
// then set texts, then adds in `after`'s order. An added symbol carries its text: a part's (its libId's text
// in `symbolTexts`, by `design`), or the engine's power symbol or PWR_FLAG.
[[nodiscard]] std::vector<DrawEdit> DiffLayouts(const SchematicLayout& before, const SchematicLayout& after,
                                                const Design& design, const SymbolTexts& symbolTexts);

} // namespace perfboard::schematic
