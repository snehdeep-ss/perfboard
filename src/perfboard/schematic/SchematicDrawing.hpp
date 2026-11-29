// SchematicDrawing: a transaction drawn, as geometry in our own types. From a planned transaction
// (SchematicPlanner.hpp) and the layout before it, it works out the layout after it and the list of drawing
// edits for the KiCad side (kicad_sch puts them into the schematic in one SCH_COMMIT push, then the guards
// and the proof). A pure function: no KiCad, no file, no clock, no randomness; the same inputs give the same
// bytes.
//
// Since M8b2-T7 every transaction is drawn by the readable drawing, step by step (drawing method 2: T2.11 T7
// of docs/plan/milestones/M8b2-readable-drawing.md; TidyStep.hpp). Part 1's plain drawing (method 1, M8b-T6)
// is replaced, not kept (T2.11 rule 7); its journals are refused by their version (SchematicJournal.hpp). The
// types and the engine's own symbols here are shared by both ways of drawing (DrawTransaction and the tidy
// layout, TidyLayout.hpp).
//
// Facts of KiCad this rests on (KiCad 137344c0):
// - A library pin's (at x y angle) is its connection end; its body runs `length` from there in the angle's
//   direction (eeschema/sch_pin.cpp:908-928). The library's y is up; the page's y is down (the parser turns a
//   pin's y over: sch_io_kicad_sexpr_parser.h:203-212, parser.cpp:2105). SymbolText.hpp reads it so.
// - An unturned symbol has the identity transform (libs/kimath/include/transform.h:52-57; parser.cpp:3663,
//   angle 0), so a pin's page position is the symbol's position plus the library pin's position
//   (sch_pin.cpp:378-384). (The readable drawing turns them: TidyShapes.hpp.)
// - A placed symbol's angle (parser.cpp:3661-3667): 90 is TRANSFORM( 0, 1, -1, 0 ), which takes the page's
//   down to its right: a quarter turn counter-clockwise as the page is seen.
// - A global label's angle (parser.cpp:5530-5536): 0 is SPIN_STYLE::RIGHT, the label's body to the right of
//   its point (sch_label.cpp:446 "Horiz Normal Orientation", :1458 "Align left"), 90 UP, 180 LEFT, 270
//   BOTTOM.
// - A power symbol is a symbol with (power) (parser.cpp:398-411: a global power symbol), one hidden power_in
//   pin of length 0 at its origin (KiCad's demo demos/ecc83/ecc83-pp.kicad_sch, lines 1035-1121, "GND").

#pragma once

#include "perfboard/schematic/SchematicGeometry.hpp"
#include "perfboard/schematic/SchematicLayout.hpp"
#include "perfboard/schematic/SchematicPlanner.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::schematic {

// The engine's own symbols: power symbols ("power:<net>") and KiCad's PWR_FLAG.
inline constexpr std::string_view k_powerLibrary = "power";
inline constexpr std::string_view k_pwrFlagLibId = "power:PWR_FLAG";
inline constexpr std::string_view k_powerReferencePrefix = "#PWR";
inline constexpr std::string_view k_flagReferencePrefix = "#FLG";

// Why a transaction cannot be drawn (DrawResult::refusal's code). Stable strings, part of the API (M8b-T8
// maps them): never change one, only add.
namespace draw_error_code {
// A pin's end of a part is not on the 1.27 mm grid from the symbol's origin, so no stub can end on the grid.
inline constexpr std::string_view k_pinOffGrid = "PIN_OFF_GRID";
// A page has no free run of cells big enough for a part or a sheet symbol (or the part is bigger than a
// page).
inline constexpr std::string_view k_sheetFull = "SHEET_FULL";
// A part's symbol text is neither in the transaction nor in the texts the caller passed (a caller's bug).
inline constexpr std::string_view k_noSymbolText = "NO_SYMBOL_TEXT";
// A part's symbol text differs from the text another part of the design uses under the same library name
// (KiCad keeps one symbol per name in a schematic).
inline constexpr std::string_view k_symbolTextDiffers = "SYMBOL_TEXT_DIFFERS";
// A part's symbol text does not read, or lacks a pin the part has (the planner's code, for the same fault).
inline constexpr std::string_view k_badSymbol = "BAD_SYMBOL";
// A symbol whose own pins' stubs meet (T2.9 A4, A18), or two pins of one part that end at one point and are
// not all on one net (stacked pins, with their own hint): the symbol is at fault, not the sheet (T2.5 rule
// 9). Nothing is drawn.
inline constexpr std::string_view k_drawingOverlap = "DRAWING_OVERLAP";
// M8b2-T6a-1 (T2.9 A18): the readable drawing's own checks (CheckLayout) found a fault in a drawing it made:
// our own bug, named in the message. Nothing is drawn.
inline constexpr std::string_view k_internal = "INTERNAL";
// M8b2-T6a-1: LayoutSheets was asked for a sheet the design does not have.
inline constexpr std::string_view k_unknownSheet = "UNKNOWN_SHEET";
} // namespace draw_error_code

// One change to the drawn schematic, for kicad_sch.
struct DrawEdit
{
    enum class Action : std::uint8_t {
        k_Remove,  // take `item` out (as the layout before had it)
        k_SetText, // a global label's text becomes item.text (it was `oldText`); nothing moves
        k_Add,     // put `item` in
    };
    Action action = Action::k_Add;
    DrawnItem item;
    std::string oldText; // k_SetText only
    // k_Add of a k_Symbol, k_PowerSymbol or k_PwrFlag: the symbol's text to give KiCad (the part's own, or
    // the engine's MakePowerSymbolText / MakePwrFlagSymbolText).
    std::string symbolText;

    auto operator<=>(const DrawEdit&) const = default;
};

// What the readable drawing's LayoutSheets shows of one page it laid out (M8b2-T6a-1; shown, never judged).
// What the wiring did on one page (M8b2-T6a-2, T2.9b; T2.9's "DrawResult ... gains the wiring's counts").
struct SheetWiringNote
{
    // The nets of 2 or more pieces the router was given (W1), and of them: those with at least one join kept
    // (wired), those with none (each piece keeps its label: a failed join keeps its label, A15).
    std::int32_t netsRouted = 0;
    std::int32_t netsWired = 0;
    std::int32_t netsKeptAsLabels = 0;
    // W6: the wired nets a check put back to their labelled form, by name (exit check 2 wants none).
    std::vector<std::string> netsPutBack;
    std::int32_t joins = 0; // joins drawn and kept
    // Joins not drawn (T2.8 rule 13), by reason: no path, the visit limit, too long, too many crossings.
    std::int32_t failedNoPath = 0;
    std::int32_t failedVisitLimit = 0;
    std::int32_t failedTooLong = 0;
    std::int32_t failedTooManyCrossings = 0;
    std::int32_t joinsTakenBack = 0; // W5 point 3: a piece with no pin that could carry its label
    // Labels on the page before the wiring (the labelled form, T6a-1's) and after: one a piece (W5).
    std::int32_t labelsBefore = 0;
    std::int32_t labelsAfter = 0;
    // B577's proof, counted: grid points that lie in the rooms of two pins given to the router (A7: none).
    std::int32_t sharedRoomPoints = 0;
    // A15 point 5: the nets with no name drawn in 2 or more pieces, each piece showing the engine name.
    std::vector<std::string> unnamedNetsSplit;

    auto operator<=>(const SheetWiringNote&) const = default;
};

// M8b2-T8c (T2.11 rule 5c, the lead's rule of 2026-11-28): one side of one old part whose lone labels the
// step drew again by the at-once rule for a part's labels (A5's stagger and rooms), to make room for a
// changed net's label boxed in there by its neighbours' rooms. Only lone labels on stubs at that side moved:
// no part, nothing at another part, no routed wire. LabelsRedrawnNote says it in one sentence.
struct LabelsRedrawn
{
    std::string sheet;
    std::string refdes;
    std::int32_t unit = 1;
    Direction side = Direction::k_Left; // the way the side's pins point out of the part
    std::string net;                    // the changed net whose label needed the room
    // The pins of other nets whose label now stands elsewhere, by number, with its stub (B918: the changed
    // net's own pin is not among them; its label is drawn again anyway).
    std::vector<std::string> pins;
    std::int32_t lone = 0; // the lone labels at that side the rule drew (the others where they were)

    auto operator<=>(const LabelsRedrawn&) const = default;
};

// The sentence a caller reads for `redrawn`: which part, which side, how many labels were drawn again.
[[nodiscard]] std::string LabelsRedrawnNote(const LabelsRedrawn& redrawn);

// M8b2-T8f (T2.11 rule 5e, the lead's rule of 2026-11-28): a changed net's label at its pin's end on its own
// lane or wire (a lane's attach pin, or W5's carrier of a routed piece) that did not fit there, now carried
// by a short new stub of its own net that tees off that lane or wire past its part's body, with a junction.
// Nothing of another net, no part and no other wire moved. LabelTeedNote says it in one sentence.
enum class LabelReads : std::uint8_t {
    k_AwayFromItsPart,
    k_BackTowardItsPart, // the way away was not free
};
struct LabelTeed
{
    std::string sheet;
    std::string net;
    std::string pin;            // "U1.J4": the pin it stood at
    std::int32_t stepsOut = 0;  // the tee's point: grid steps from the pin's end out along its lane
    std::int32_t rowsAside = 0; // the new stub's length: grid rows aside of the lane
    LabelReads reads = LabelReads::k_AwayFromItsPart; // the way its text runs

    auto operator<=>(const LabelTeed&) const = default;
};

// The sentence a caller reads for `teed`: which net, which pin, where the tee stands.
[[nodiscard]] std::string LabelTeedNote(const LabelTeed& teed);

struct SheetLayoutNote
{
    std::string sheet;
    std::int32_t blocks = 0;
    std::int32_t staggeredPairs = 0; // labels staggered past a neighbour's (A5, the lead's decision)
    std::int32_t partsOffLane = 0;   // series, cluster and tap parts that found no place on their lane (A8)
    std::int32_t looseParts = 0;     // no group, or no place in their block (D5): the bottom row (A12)
    PointNm usedMinNm;               // the box round everything on the page
    PointNm usedMaxNm;
    // The page it is drawn on: A3, or A2 or A1 when the one before was full (Q103 a; SheetPageNotes says so).
    PageSize page = k_firstPage;
    SheetWiringNote wiring; // M8b2-T6a-2
    // M8b2-T7: the step-by-step drawing grew the page from this one, as the new parts did not fit it (a page
    // never shrinks during step-by-step edits: B873 item 2). Unset for LayoutSheets' notes.
    std::optional<PageSize> grownFrom;
    // M8b2-T8c: the step-by-step drawing drew a part's side's labels again (T2.11 rule 5c).
    std::vector<LabelsRedrawn> labelsRedrawn;
    // M8b2-T8f: the step-by-step drawing teed a label off its own lane or wire (T2.11 rule 5e).
    std::vector<LabelTeed> labelsTeed;

    auto operator<=>(const SheetLayoutNote&) const = default;
};

struct DrawResult
{
    // Set: the transaction cannot be drawn; layoutAfter is the layout before and there are no edits.
    std::optional<SchErrorInfo> refusal;
    SchematicLayout layoutAfter; // canonical order (SortLayout)
    // Every k_Remove (in the before layout's order), then every k_SetText, then every k_Add (in the after
    // layout's order).
    std::vector<DrawEdit> edits;
    // LayoutSheets only: one note for each page it laid out, by sheet name.
    std::vector<SheetLayoutNote> sheetNotes;
    // DrawTransaction only (M8b2-T8c, T2.11 rule 5c): each part side whose lone labels were drawn again, in
    // the pages' order.
    std::vector<LabelsRedrawn> labelsRedrawn;
    // DrawTransaction only (M8b2-T8f, T2.11 rule 5e): each label teed off its own lane or wire, in the pages'
    // order.
    std::vector<LabelTeed> labelsTeed;
};

// The symbol texts the caller holds for parts drawn before, by libId ("Device:R" -> "(symbol \"Device:R\"
// ...)"). A part added by this transaction uses the text its AddSymbol change carries.
using SymbolTexts = std::map<std::string, std::string>;

// Draws the transaction `plan` (its designBefore, designAfter and changes) on top of `before`, step by step
// (M8b2-T7; T2.11 T7 rules 1 to 6): nothing drawn before moves or turns; the new parts are laid out in the
// free space of their page (TidyStep.hpp); a net whose name or pins changed is drawn again whole, every other
// item stays byte for byte, but for these exceptions: a changed net's label boxed in at its pin by the rooms
// of its part's other pins may have that side's lone labels drawn again by the at-once rule (T2.11 rule 5c;
// the result's labelsRedrawn says so), and a changed net's power symbol or a changed part's fields that do
// not fit the room the old ones had are placed again nearby (T2.11 rule 5d); a part gone takes its own items.
// A plan with a transaction error or no changes gives `before` unchanged. A page never shrinks; it grows (A3,
// A2, A1) only when its new parts do not fit it, and the result's sheetNotes then hold that page's note
// (SheetPageNotes says it). Refusals, with `before` unchanged and no edits: NO_SYMBOL_TEXT,
// SYMBOL_TEXT_DIFFERS, BAD_SYMBOL, PIN_OFF_GRID, DRAWING_OVERLAP (a new symbol's own pins clash: A4),
// SHEET_FULL (a new part finds no free place on A1 either, or a label outgrew its room and the lane past it
// is taken: the only refusals a valid change meets, T2.5 rule 9), or INTERNAL (the checks found a fault in
// the drawing made: our own bug, the findings named).
[[nodiscard]] DrawResult DrawTransaction(const SchematicLayout& before, const SchematicPlan& plan,
                                         const SymbolTexts& symbolTexts);

// The library name of the engine's power symbol for a net: "power:" and the net's name with every character
// KiCad's LIB_ID refuses in a name (common/lib_id.cpp:33-37: < > " \ : tab, LF, CR), every other byte below
// 0x20, 0x7f, and "_" itself written "_xHH" (two capital hex digits), so each net has its own name ("VDD:IO"
// -> "power:VDD_x3AIO"). The symbol's Value keeps the net's name exactly: KiCad names the net from the Value
// (eeschema/sch_pin.cpp:1689-1695).
[[nodiscard]] std::string PowerSymbolLibId(std::string_view netName);

// The three shapes of the engine's power symbol (M8b2-T6a-1, T2.9 A13, B526), by the net's name: ground (a
// name the score calls ground, IsGroundNetName: GND, VSS, ...), a negative rail (a name that starts with '-'
// or is VEE) and a positive rail (every other power net; by T4's known limit a VSSA is drawn as one).
enum class PowerShape : std::uint8_t {
    k_Ground,
    k_NegativeRail,
    k_PositiveRail,
};
[[nodiscard]] PowerShape PowerShapeOf(std::string_view netName) noexcept;

// The way a power symbol's body points when it is unturned: down for ground and a negative rail, up for a
// positive rail.
[[nodiscard]] Direction PowerBodyDirection(PowerShape shape) noexcept;

// The engine's power symbol for a net: a KiCad (symbol PowerSymbolLibId(net) (power) ...) with one hidden
// power_in pin at its origin, its Value the net's name, in the form of KiCad's demo GND (above), in the shape
// PowerShapeOf gives: ground, a line and a bar down the page; a negative rail, a line and a triangle pointing
// down; a positive rail, a line and an arrow head up (KiCad's +3V3's shape).
[[nodiscard]] std::string MakePowerSymbolText(std::string_view netName);

// KiCad's PWR_FLAG, as its demo has it ((symbol "power:PWR_FLAG" (power) ...), one power_out pin at its
// origin). Its body points up the page when unturned.
[[nodiscard]] std::string MakePwrFlagSymbolText();

// The angle kicad_sch gives the item, in tenths of a degree (0, 900, 1800, 2700): a global or local label's
// by its spin (its text's direction), a power symbol's (by its net's shape) and a PWR_FLAG's by their turn
// from their unturned body direction; 0 for every other kind (a part's turn is its own: DrawnItem::turn).
[[nodiscard]] std::int32_t KicadAngleDdeg(const DrawnItem& item) noexcept;

// One finding of the checks.
struct DrawingProblem
{
    std::string kind; // CheckLayout's (WiringChecks.hpp's kinds, "pin_not_reached", "box_overlap")
    std::string text; // plain English, naming the items

    auto operator<=>(const DrawingProblem&) const = default;
};

} // namespace perfboard::schematic
