// TidyStep: the readable drawing step by step (M8b2-T7; the lead's rules: T2.11 T7 rules 1 to 6 of
// docs/plan/milestones/M8b2-readable-drawing.md). Each transaction lays out only its new parts, in the free
// space of the page as it is, and never moves or turns what is drawn: a new chip with its new small parts as
// a block (A8) at the free place nearest to the blocks it shares nets with, a new small part whose home is
// drawn already alone by A8 at its home, a part with no group in the bottom row. Only the changed nets are
// drawn again, whole: their lanes (A14) where the parts still sit in line, then their labels (A15) and the
// router (T2.9b); every other item stays byte for byte. Shared by the step's files, used nowhere else (not
// API); DrawTransaction (SchematicDrawing.hpp) is its entry.
//
// The page as it is ("live", T2.11 rule 2) is put on a canvas (TidyCanvas.hpp) with everything on it: each
// old part's body, pin ends and rooms, every item kept, and the lanes drawn again. The old items' nets are
// marked, so nothing new may touch them even on their own net: a new item that touched an old one would
// change how KiCad joins or merges it. Walls round the page's drawing area keep every new item inside it
// (H2).
#pragma once

#include "perfboard/schematic/SchematicDrawing.hpp"
#include "perfboard/schematic/TidyBlocks.hpp"
#include "perfboard/schematic/TidyLayout.hpp"
#include "perfboard/schematic/TidyPage.hpp"
#include "perfboard/schematic/TidyWiring.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace perfboard::schematic::tidy_detail {

// T2.11 T7 rule 5: a net is changed when its name or its set of pins differs before and after; a net with a
// pin of a part `gone` (removed, or its reference given again to a new part) is changed too. A changed power
// net that stays a power net, under its name or renamed (`renames`, the transaction's NameNet ops, old to
// new) to a name of the same power shape (PowerShapeOf), is not drawn again (T2.11 rule 5, the lead's
// decision of 2026-11-27; rule 4: a new rail part gets its own power symbols and is not wired into a row
// drawn before): a renamed one keeps every item where it is with its new name, and of both only the wire
// ends a removed part left joining nothing go. Every other changed net is drawn again whole, a power net
// renamed to another shape too (+3V3 to GND).
struct NetChanges
{
    std::set<std::string> redrawn;               // by the name after
    std::set<std::string> redrawnBefore;         // their names before, and the nets gone: their items go
    std::set<std::string> pruned;                // power nets kept as they are (by the name after)
    std::map<std::string, std::string> retexted; // power nets renamed: the name before -> after
};
[[nodiscard]] NetChanges FindNetChanges(const Design& before, const Design& after,
                                        const NetFacts& factsBefore, const NetFacts& factsAfter,
                                        const std::set<std::string>& gone,
                                        const std::map<std::string, std::string>& renames);

// What a transaction changes on the drawing before its pages are laid out (TidyStepChanges.cpp,
// DrawTransaction's first half). The parts the transaction adds, by reference; and those gone from the
// drawing: removed, or (a reference given again) added anew.
struct PartChanges
{
    std::set<std::string> added;
    std::set<std::string> gone;
};
[[nodiscard]] PartChanges PartChangesOf(const SchematicLayout& before, const SchematicPlan& plan);
// The transaction's renames, from each name before to its name after (a chain a -> b -> c is a -> c).
[[nodiscard]] std::map<std::string, std::string> RenamesOf(const SchematicPlan& plan);
// The pages the transaction touches: a new or removed part's, a changed net's (its items before, its pins
// after), a pin whose no-connect mark changed, a part a SetFields names; the root page for a new sheet's
// symbol. Sorted.
[[nodiscard]] std::set<std::string> TouchedSheets(const SchematicLayout& before, const SchematicPlan& plan,
                                                  const NetChanges& changes,
                                                  const std::set<std::string>& gone,
                                                  const NetFacts& factsBefore, const NetFacts& factsAfter);
// What goes before any page is laid out: the parts gone (their placements, symbols, fields, titles and their
// pins' items), every item of the nets drawn again (wires, junctions, labels; power symbols and flags of a
// net that is no longer the power net it was, with their Value fields).
void TakeAway(SchematicLayout& after, const std::set<std::string>& gone, const NetChanges& changes);
// A power net renamed and still a power net (NetChanges::retexted) keeps every item where it is: its wires,
// junctions, power symbols and PWR_FLAGs get the new name, and each power symbol's Value field its new text
// in a box of the same form at the same place.
void Retext(SchematicLayout& after, const NetChanges& changes);

// The layout's inputs of one sheet of `design` (its parts, each symbol's geometry); NO_SYMBOL_TEXT,
// BAD_SYMBOL or PIN_OFF_GRID when a part's symbol can't be read (TidyLayout.cpp, shared with LayoutSheets).
[[nodiscard]] std::variant<SheetInputs, SchErrorInfo>
MakeSheetInputs(const Design& design, const SymbolTexts& texts, const NetFacts& facts,
                const SheetRoles& roles, const std::string& sheet);

// The engine's references for the new power symbols and PWR_FLAGs (those with none yet) of `sheets`, counting
// up from the layout's numbers (TidyLayout.cpp, shared with LayoutSheets).
void NumberReferences(SchematicLayout& layout, const std::set<std::string>& sheets);

// The name the canvas gives an old item's net: never a new item's net, so nothing new touches it.
[[nodiscard]] std::string OldNet(const std::string& net);

// An item's points and boxes on a canvas (TidyCanvas.hpp's rules), its net named `net`: a wire's every grid
// point, a label's point and box, a power symbol's or flag's point and body box, a no-connect flag's box, a
// field's, title's or sheet symbol's box. A symbol adds nothing (its part's body and pins do).
void AddItemFootprint(const DrawnItem& item, const std::string& net, Footprint& footprint);

// One page as the step works on it: what stays and what is made again of the old drawing.
struct LivePage
{
    PageSize size = k_firstPage;
    std::vector<DrawnItem> kept; // the page's old items that stay, byte for byte
    // Every old part still on the page at its place (its pins and body boxes; no items): as DrawPartAlone
    // gives it, with the pins a rule-made wire met before as joined pins (B571).
    std::vector<PartDrawing> oldParts;
    std::vector<Lane> lanes;       // the lanes of the nets drawn again (A14), as they were but for parts gone
    std::vector<DrawnItem> remade; // the joined stubs of those nets, and the own items of each old pin whose
                                   // net is drawn again (a power pin's stub and symbols, a no-connect flag)
    std::set<PinRef> redrawnPins;  // those pins
};

// What the step knows of the page before: the layout before, its design and its texts; the nets and the parts
// that change.
struct StepInputs
{
    const SchematicLayout* before = nullptr;
    const Design* designBefore = nullptr;
    const NetFacts* factsBefore = nullptr;
    const SymbolTexts* textsBefore = nullptr; // the symbols of the design before
    const SymbolTexts* texts = nullptr;       // the symbols of the design after
    const NetChanges* changes = nullptr;
    std::set<std::string> newParts; // added by this transaction (a reference given again is new too)
};

// One pin of an old part where it is, with what the drawing before knew of it.
struct OldPin
{
    PinRef pin;
    std::int32_t unit = 1;
    PointNm atNm;
    Direction outward = Direction::k_Left;
    std::string netBefore; // empty: open, or marked no-connect
    std::string netAfter;  // the same, in the design after
    bool hasRoom = false;  // a room in the drawing before (CheckLayout's rule)
};

// The joined pins of each old part (by part, with their stubs) and the lanes of the nets drawn again (A14,
// found again from the drawing before), by attach pin.
struct Joins
{
    std::map<std::string, std::map<std::string, std::int32_t>> joined;
    std::map<PinRef, Lane> lanes;
};
// The joins of the page's old pins (TidyStepLanes.cpp): a signal pin with no room that a wire met before is
// joined (as it was, for a net kept; for a net drawn again only while its attach pin is still there on its
// net, and then on its lane again); a pin of a power net kept as it is, met by a wire and with no power
// symbol of its own, is a rail row's part (A9) unless it was given back (`givenBack`).
[[nodiscard]] Joins FindJoins(const SheetInputs& inputs, const StepInputs& step,
                              const std::vector<OldPin>& pins, const std::set<PinRef>& givenBack);

// Walls round the drawing area `area` (H2), outside it by one grid step: every new item stays inside it.
void AddWalls(const PageArea& area, Footprint& all);

// A power net kept as it is (NetChanges::pruned; T2.9b W7's form) on the page's `kept` items: its wire ends
// that join nothing taken away (a removed part's stub), the rest in KiCad's form. A piece of wire left with
// no power symbol or PWR_FLAG on it (a rail row whose symbol went with a removed part) goes too: its pins are
// given back (they get their own power symbols, A13). The net's items stay byte for byte when nothing was
// taken away. The pins given back.
[[nodiscard]] std::set<PinRef> PrunePowerNet(const std::string& net, const std::vector<OldPin>& pins,
                                             std::vector<DrawnItem>& kept);

// T2.11 rule 5 for a pin whose net turned into a power net (or whose no-connect mark changed): its own items
// made again (`ownItems`, by pin) must clear the page's kept items, its bodies and the walls; else SHEET_FULL
// ("the room it had", saying which of its items meets what), unless T2.11 rule 5d places them again
// (PlacePowerAgain, PlaceFieldsAgain: M8b2-T8d). And a renamed power net's Value fields
// (NetChanges::retexted), their boxes grown with a longer name: one that meets another item has its symbol
// placed again by rule 5d when that is a pin's own on a lone stub with no PWR_FLAG (CheckRetexted,
// TidyStepRetext.cpp), else it is "a name too long for its room", SHEET_FULL saying which reason holds.
[[nodiscard]] std::optional<SchErrorInfo>
CheckRemade(const SheetInputs& inputs, LivePage& page,
            const std::map<PinRef, std::vector<DrawnItem>>& ownItems);
[[nodiscard]] std::optional<SchErrorInfo> CheckRetexted(const SheetInputs& inputs, const StepInputs& step,
                                                        LivePage& page);

// The keys CheckRemade's map gives a part's fields placed again (RedrawFieldsIfChanged; the lead's decision
// of 2026-11-27 on T2.11 rule 1): first where they stand, with their new texts (a field newly shown at its A6
// place); when that does not fit, their second form, every field at its A6 place; then SHEET_FULL.
inline constexpr std::string_view k_fields = "#fields";
inline constexpr std::string_view k_fieldsByA6 = "#fields-by-a6";

// The live page of `inputs.sheet` on `size`: `kept` is the page's items left after the parts gone and the
// changed nets' items were taken away. A refusal (INTERNAL) when an old part can't be drawn again where it
// is: our own bug. SHEET_FULL when an old pin's power symbol, made again for its changed net, does not fit
// the room it had (T2.11 rule 5).
[[nodiscard]] std::variant<LivePage, SchErrorInfo>
MakeLivePage(const SheetInputs& inputs, const StepInputs& step, std::vector<DrawnItem> kept, PageSize size);

// The helper's reading of T2.11 rule 2 for a pin with no net yet (its room, A5, keeps only its lane points):
// the step's canvas also keeps, on the stub's end of each open pin with a room, the box of the longest label
// its room holds (local or global, both forms), so a part placed later is not put where the pin's label will
// go once the pin is joined to a net (an open pin joined to a net with a longer name can still need more:
// rule 5's refusal).
void AddOpenPinLabels(const PartDrawing& part, Footprint& footprint);

// Everything on the live page as one canvas, with walls round `area`.
[[nodiscard]] Canvas CanvasOf(const LivePage& page, const PageArea& area);

// The new parts laid out on the live page (T2.11 rules 2 to 4): their drawings, the lanes they use (new ones,
// and the live page's lanes they joined), the new blocks' own items (rail rows, titles) and the new sheets'
// symbols (on the root page).
struct NewParts
{
    std::vector<PartDrawing> parts;
    std::vector<Lane> lanes; // every lane of the page drawn again: the live page's and the new ones
    std::vector<DrawnItem> items;
    std::vector<SheetPlacement> sheetSymbols;
};
// On the live page's canvas (CanvasOf, inside `area`): the symbols of `newSheets` (the root page only) at the
// first free places in reading order; each new anchor with its new small parts as a block (A8) at the free
// place of the raster nearest to the middle of the drawn blocks it shares signal nets with, weighted by the
// nets shared (with none, the first free place in reading order); each new small part whose home was drawn
// before alone by A8 (SmallPlacer: on its attach pin's lane when the lane to it is free, else PlaceNear at
// its wanted place); a part with a group that found no place that way at the free place nearest to its home;
// a part with no group in the bottom row first, then anywhere. SHEET_FULL when one finds no free place in
// `area` (the caller grows the page, Q103 a).
[[nodiscard]] std::variant<NewParts, SchErrorInfo> PlaceNewParts(const SheetInputs& inputs,
                                                                 const StepInputs& step, const LivePage& page,
                                                                 const PageArea& area,
                                                                 const std::vector<std::string>& newSheets);

// The page's items after the step: the kept items, the new parts' items, and every changed net drawn again
// (its lanes, its labelled form, then the wiring, W6 as for the tidy layout). A refusal: SHEET_FULL for a
// name too long for its room (T2.11 rule 5) when every finding of the checks is about a changed net's label
// or room (WiringFinding::labels), naming the first one's net and pin; else INTERNAL (our own bug, T2.5
// rule 9: a wire that touches or joins another net is never a label's fault).
// `notes` gets the wiring's counts.
[[nodiscard]] std::variant<std::vector<DrawnItem>, SchErrorInfo>
DrawStepPage(const SheetInputs& inputs, const StepInputs& step, const LivePage& page, const NewParts& placed,
             SheetLayoutNote& note);

// T2.11 rule 5, "a label that outgrew its room" (M8b2-T7), its first answer, before the wiring: the label of
// a lone pin of a net in `nets` (the label at the end of its pin's stub) moved out along its pin's lane, past
// its room, its stub grown with it, to the first place out where the label and the room it then needs
// (CheckLayout's rule) are free of every other item, body, pin end and room (TidyStepOut.cpp). False when one
// finds none within k_placeScanSteps (the lane past the room is taken). A lane's label, at its attach pin
// with no stub of its own, stays.
[[nodiscard]] bool MoveLabelsOut(const PageDrawing& drawing, std::vector<DrawnItem>& items,
                                 const std::set<std::string>& nets);

// T2.11 rule 5b (the lead's rule of 2026-11-28, M8b2-T8b): after the wiring, while a finding of `check` is
// about a label of a changed net (WiringFinding::labels) not tried yet, and that label is a lone pin's (the
// label at the end of its pin's stub, the stub the only wire of its net at both ends), the label is drawn
// again at the first place the wiring search reaches from the end of the pin's stub (WireRouter: its prices,
// so no crossing where a free way exists, and its limits): first step 2, further out along the pin's lane or
// up to k_labelStaggerRows rows aside, its text running outward; then step 3, any free place within
// k_labelFreePlaceSteps of the pin, its text along x. A place is free on the page as it is (every other item,
// every part's body, pin ends and rooms, the open pins' labels to come, the walls round the drawing area).
// The new drawing is kept only when the checks no longer name the label, find fewer things, and find nothing
// that was not there before (IsBetter, TidyStepRoom.hpp); a place whose drawing is not kept is not tried
// again by either step, and a step gives up after k_labelPlaceTries such places. Only the label and its stub
// change: no other net's item, no part. A label of a lane or of a routed piece stays the wiring's (W5). The
// labels moved, and why each label tried stays (its refusal's message says so).
enum class LabelNotMoved : std::uint8_t {
    k_NotLone,     // a lane's or a routed piece's label: the wiring's own (W5)
    k_NoPlace,     // the wiring search reaches no free place from the pin, in step 2 or in step 3
    k_FailsChecks, // it reached a free place in step 2 or 3, and each one it reached failed the page's checks
                   // (a room, a box between grid points); the other step reached none, or failed too
    k_WireMeetsAWall, // each place it reached had its wire cross a box of the page as it is (MeetsAWall, the
                      // review of M8b2-T8f), and none failed the page's checks
};
[[nodiscard]] std::string_view ToText(LabelNotMoved why) noexcept;
struct LabelRoom
{
    std::int32_t moved = 0;
    std::map<FindingLabel, LabelNotMoved> notMoved;
};
LabelRoom MakeRoomForLabels(const PageDrawing& drawing, PageSize size, const NetChanges& changes,
                            const PageCheck& check, std::vector<DrawnItem>& items);

// T2.11 rule 5c (the lead's rule of 2026-11-28, M8b2-T8c), after rule 5b: for each label of a changed net
// that rule 5b left (LabelRoom::notMoved; not a lane's or routed piece's) and that a finding of `check` still
// names together with a label or room of another pin of the SAME part (boxed in by its neighbours' rooms),
// the lone labels at that part's pins on that side (one unit, the pins pointing the same way) are drawn again
// by the at-once rule for a part's labels: each at its pin's A5 place (PinPlace::labelSteps, the stagger
// DrawPartAlone worked out for the design after, global labels first), on a straight stub. Only lone labels
// (FindLoneLabel) and their stubs are drawn again: a lane's label, a routed piece, a power symbol and a wire
// that goes on to another pin stay. The new drawing is kept only when it is better (IsBetter: the label no
// longer named, fewer findings, none new); each side is tried once. Each side drawn again, and why each label
// tried stays.
enum class SideNotRedrawn : std::uint8_t {
    k_NotBoxedByItsPart, // what boxes the label in is not its own part's other pins
    k_NotLoneInTheWay,   // a label there is not a lone one and stands in the way (SideRefusal::inTheWay)
    k_DoesNotFit,        // the side's labels do not fit by the at-once rule either
};
struct SideRefusal
{
    SideNotRedrawn why = SideNotRedrawn::k_DoesNotFit;
    FindingLabel inTheWay; // k_NotLoneInTheWay: that label's net and pin
};
// The words a refusal's message gives `refusal` (after "its part's side not drawn again: ").
[[nodiscard]] std::string SideRefusalText(const SideRefusal& refusal);
struct SideRoom
{
    std::vector<LabelsRedrawn> redrawn; // each with `sheet` empty: the caller's page
    std::map<FindingLabel, SideRefusal> notRedrawn;
};
SideRoom RedrawPartSides(const PageDrawing& drawing, const LabelRoom& room, const PageCheck& check,
                         std::vector<DrawnItem>& items);

// T2.11 rule 5e (the lead's rule of 2026-11-28, M8b2-T8f; B911), after rules 5b and 5c, for each label of
// `labels` (a changed net's, that rule 5b left as k_NotLone and a finding of `check` still names as
// outgrown): when the label stands at its pin's end on its own lane or wire (a lane's attach pin, A14, or
// W5's carrier of a routed piece), it is carried by a short new stub of its own net that tees off that wire,
// with a junction. The tee's point is the nearest one of the wire out along the pin's lane, from the first
// point past its own unit's body to k_labelFreePlaceSteps from the pin, that is an inner point of one
// straight wire of the net (no wire end, junction, pin end or label there); the stub goes 1 to
// k_labelStaggerRows rows aside, either side; the label's text runs away from its part, else back. Nearest
// first: by the tee's steps out, then the rows aside. A place is tried only when the new stub and the label
// stand free on the exact canvas (LabelCanvasOf, the candidate on a net of its own:
// nothing of another net nor of its own, no body, box or other pin's room; only the wire teed off may lie
// under the label's box) and the stub meets no wall as it is (MeetsAWall); its drawing is kept only when it
// is better (IsBetter), at most k_labelPlaceTries drawings a label. Nothing of another net, no part and no
// other wire moves: the wire teed off is only cut at the tee in KiCad's form (CanonicalWires). The pin's room
// then holds no label, and the page's check allows exactly that one tee in it (WiringChecks.hpp,
// "tee_in_room"). Each label teed off (`sheet` empty: the caller's page), and why each label tried stays.
enum class TeeNotPlaced : std::uint8_t {
    k_NotOnItsWire, // it does not stand at its pin's end on a wire of its own net
    k_NoPlace,      // no point within reach has a free place one or more rows aside
    k_FailsChecks,  // each free place found failed the page's checks
};
[[nodiscard]] std::string_view ToText(TeeNotPlaced why) noexcept;
struct TeeRoom
{
    std::vector<LabelTeed> teed;
    std::map<FindingLabel, TeeNotPlaced> notTeed;
};
TeeRoom TeeOffWires(const PageDrawing& drawing, PageSize size, const std::vector<FindingLabel>& labels,
                    const PageCheck& check, std::vector<DrawnItem>& items);

// T2.11 rule 5's "a label that outgrew its room" (M8b2-T7), which the step tells from its own fault by this:
// the first label or room of a changed net that `finding` is about (WiringFinding::labels). A tee in a room
// ("tee_in_room", B927, M8b2-T8e) is about its room only when that room is larger than before the change
// (`grownRooms`, by pin "U1.3"; B929 item 2, M8b2-T8f): the room grew with its net's name over a tee of its
// own lane drawn before. A tee in a room that kept its size, and a finding with no changed net's label, are
// our own fault (T2.5 rule 9): nullopt.
[[nodiscard]] std::optional<FindingLabel> OutgrownLabel(const WiringFinding& finding,
                                                        const NetChanges& changes,
                                                        const std::set<std::string>& grownRooms);
// A page's rooms as B929 item 2 needs them: each pin's room (RoomsOf, by pin "U1.3") and the page's
// junctions, each with its net.
struct PageRooms
{
    std::map<std::string, PinRoom> rooms;
    std::set<std::pair<std::string, PointNm>> junctions;
};
// The pins whose room the change made larger over a tee drawn before it (B929 item 2 and the review of
// M8b2-T8f): the room is longer `after` than `before` (none before: 0), its part is drawn before (a part of
// `newParts` had no room before), and the room's lane holds a junction of its net, each one standing in
// `before` too. A tee the step's own new wire drew in a room that grew stays our own fault.
// NOLINTBEGIN(bugprone-easily-swappable-parameters): the page before and after, named at every call
[[nodiscard]] std::set<std::string> GrownRooms(const PageRooms& before, const PageRooms& after,
                                               const std::set<std::string>& newParts);
// NOLINTEND(bugprone-easily-swappable-parameters)

// T2.11 rule 5d (the lead's rule of 2026-11-28, M8b2-T8d), for CheckRemade: an old power pin `pin` whose own
// items `own` (A13's stub, power symbol and its Value field, made again for its changed net) do not fit the
// room the old ones had. The symbol is placed again like a label of rule 5b (SearchPlaces, with rule 5b's
// places: first further out along the pin's lane or up to k_labelStaggerRows rows aside, then any place
// within k_labelFreePlaceSteps of the pin), reached by a wire the wiring search finds from the end of the
// pin's stub; at each place A13's ways (PowerWays, never back over its wire) and its Value along its body,
// else across it. A place is kept only when the symbol, its Value text and every point of its wires clash
// with nothing on the live page's canvas (CanvasOf: every item, body, pin end, room and label to come; `page`
// must not hold `own`), so nothing of another net and no part moves. Its own items at the new place, or
// nullopt: no place is free, or `own` is not one power symbol with its Value (a PWR_FLAG is not this rule's).
// `why` says why none: k_NoPlace (the search reached no free place), k_FailsChecks (each place it reached
// was free but its wires were not), k_WireMeetsAWall (each place it reached had its wire cross a box of the
// page), k_NotLone (`own` is not this rule's).
// Whether a Value field among `items` (a power symbol's, as rule 5d places it) lies on one of their wires:
// the wire passes inside its box (its edge alone does not count). B923, M8b2-T8e: rule 5d never keeps such a
// place.
[[nodiscard]] bool IsValueOnOwnWires(const std::vector<DrawnItem>& items);
// Whether `own` is what rule 5d places again at `pin`: a power pin's items made of exactly one power symbol,
// its one Value field, and wires (B923, M8b2-T8e: a PWR_FLAG or a no-connect mark makes them not this
// rule's).
[[nodiscard]] bool IsOnePowerSymbol(const PinPlace& pin, const std::vector<DrawnItem>& own);
[[nodiscard]] std::optional<std::vector<DrawnItem>> PlacePowerAgain(const LivePage& page, const PinPlace& pin,
                                                                    const std::vector<DrawnItem>& own,
                                                                    LabelNotMoved& why);

// T2.11 rule 5d for a part's shown fields (CheckRemade): fields that fit neither where they stand (with their
// new texts) nor all at A6's places take, each in A6's order, the first free place of A6's list for it (its
// A6 place, then one step at a time out the way FieldAway gives, up to k_maxFieldMoveSteps), free on the live
// page's canvas (CanvasOf; `page` must not hold the part's own fields) and clear of the fields placed before
// it. As A6 has it (M8b2-T8e, B923), a unit's third field and each after it start one row under where the one
// before landed: from its A6 place moved down as far as the one before it moved. `byA6`: the fields at A6's
// places (k_fieldsByA6's items). The fields at their places, or nullopt.
[[nodiscard]] std::optional<std::vector<DrawnItem>> PlaceFieldsAgain(const LivePage& page,
                                                                     const PartDrawing& part, bool isTwoPins,
                                                                     const std::vector<DrawnItem>& byA6);

} // namespace perfboard::schematic::tidy_detail
