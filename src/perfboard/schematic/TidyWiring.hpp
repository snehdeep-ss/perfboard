// TidyWiring: the readable drawing's wires (M8b2-T6a-2; the lead's rules: T2.9b W1 to W7 of
// docs/plan/milestones/M8b2-readable-drawing.md, on T2.8's router). T6a-1 lays a page out with a label on
// every piece of a net (its labelled form, FinishItems). Here the router (WireRouter.hpp) joins each net's
// pieces where its search finds a way, one label a piece stays and the others go. Nothing is placed or moved.
//
// - W1, W2: a net that is not a power net, with 2 or more pieces on the page, goes to the router. A piece is
//   a lone pin or a lane wire's piece (A14). Its terminals: a lone pin of an anchor, the end of its room (its
//   lane wire through the room is then drawn by rule, so its label can lie on it); a lone pin of a small
//   part, the end of its stub; a lane's piece, the free end of its lane and the points of the lane past the
//   room (a tee). A staggered pin (A5, the lead's stagger) is not given to the router: its label sits past
//   its neighbour's and can't lie on the lane at its end, so it keeps its labelled form (as T6a-1 gives it no
//   lane wire).
// - W3: the nets in one block first, block by block in A11's order (PageDrawing::blockOf), then the nets
//   between blocks; inside each, the router's own order (RouteSheet: the half-perimeter, then the name).
// - W4: RouteSheet on a grid of the sheet's own page (B868). A join that fails leaves its pieces as they
//   were.
// - W5: one label a piece. The net's label pin (an anchor pin, chosen before any wire); else the piece's
//   first anchor pin by the same order; else its first pin by PinRef. A pin can carry the label only when its
//   wire runs straight through its whole room (a lane's attach pin and a joined anchor pin always do) and it
//   is not staggered; the label then lies on the lane at the pin's end. A piece that is still one of the
//   labelled form's keeps that form's label. A piece of 2 or more with no pin that can carry it has its last
//   join taken back, again until each piece has one. A net with no name in one piece has no label.
// - W7: every wire end that joins nothing is taken back (PruneWires), the rest put in KiCad's form
//   (CanonicalWires), with a junction at every point of 3 or more exits.
// - W6 (PutBackFaultyNets): a check's finding that names a wired net puts that net back to its labelled form.
//
// Shared by the layout's files, used nowhere else (not API). Positions are on the page. The same page gives
// the same items: every list is in a fixed order, the router's search stops by a count.
#pragma once

#include "perfboard/schematic/TidyPage.hpp"
#include "perfboard/schematic/WireRouter.hpp"
#include "perfboard/schematic/WiringChecks.hpp"

#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace perfboard::schematic::tidy_detail {

// What W5 knows of one net given to the router: its pieces by the router's NetPiece::id, the pieces kept out
// (a staggered pin's), and its label pin (W5 point 1).
struct NetPieces
{
    std::vector<const DrawnPiece*> routed;
    std::vector<const DrawnPiece*> kept;
    PinRef labelPin;
    // T2.11 T7 rule 5 (B895): pins whose label was tried as the carrier of a piece and did not fit. W5 takes
    // the piece's next pin that can carry it, in its own order; when every such pin was tried, its first, as
    // with none tried. The router never sees it (its label pin stays the same, so its wires do too).
    std::set<PinRef> notCarriers;
};

// The nets the router is given on one page, in W3's groups (their pieces and terminals by W2), and what W5
// knows of each, by name.
struct SheetNets
{
    std::vector<NetToRoute> toRoute;
    std::map<std::string, NetPieces> pieces;
};
// `notCarriers`: NetPieces::notCarriers by net (empty but for the step's labels tried at another pin).
[[nodiscard]] SheetNets PlanNets(const SheetInputs& inputs, const PageDrawing& page, const PagePieces& pieces,
                                 const std::map<std::string, std::set<PinRef>>& notCarriers);

// W5 point 1's order of a net's anchor pins: first the pins of anchors that are not the home of a small part
// on the net, then of the anchor with more pins, then of the lower reference, then the lower pin by PinRef.
[[nodiscard]] bool IsAnchorPin(const SheetInputs& inputs, const PinPlace& pin);
[[nodiscard]] bool AnchorPinFirst(const SheetInputs& inputs, const std::string& net, const PinPlace& a,
                                  const PinPlace& b);

// The router's grid of the page (T2.8 rules 1 to 6) from the labelled form: the walls (body boxes; fields and
// titles rounded out to the grid, rule 2; power symbols, PWR_FLAGs, no-connect flags, sheet symbols), every
// connection point (pin ends, wire ends, junctions, label points, power symbols' points), every wire, every
// room's lane points (A5) and every label's box.
[[nodiscard]] RoutingGrid GridOfPage(const PageDrawing& page, PageSize size,
                                     const std::vector<DrawnItem>& labelled);

// One item's wall on that grid as its exact box (a power symbol's or flag's body, a no-connect flag, a
// field's, title's or sheet symbol's box as it is, not rounded out); none for an item that is no wall (a
// part's body box is its drawing's). GridOfPage closes a text box's grid points rounded out; the step's
// search for a moved label or power symbol opens the points at its start that only a rounding closed (T2.11
// rules 5b and 5d, BACKLOG B919).
[[nodiscard]] std::optional<Box> ExactWallOf(const DrawnItem& item);

// B577's proof, counted: the grid points that lie in the rooms of two or more pins of `nets` (the lane
// points each piece hands the router, NetPiece::roomPoints). A7 says none.
[[nodiscard]] std::int32_t CountSharedRoomPoints(const std::vector<NetToRoute>& nets);

// One routed net drawn by W5 and W7: its wires in KiCad's form, its junctions and its labels.
struct NetDrawing
{
    std::vector<DrawnItem> items;
    std::int32_t joins = 0;     // joins kept
    std::int32_t takenBack = 0; // joins W5 point 3 took back
    std::int32_t pieces = 0;    // its pieces on the page after the wiring, the kept ones too
    // The pins W5 point 2 chose to carry the label of a group of 2 pieces or more (CarrierOf): the only
    // labels a pin tried at another pin of its piece can move (T2.11 T7 rule 5, B895; B901 item 4).
    std::set<PinRef> carriers;
};
// `net` and `routed` are RouteSheet's (its pieces in their order, their ids NetPieces' places).
[[nodiscard]] NetDrawing DrawRoutedNet(const SheetInputs& inputs, const PageDrawing& page,
                                       const NetToRoute& net, const RoutedNet& routed,
                                       const NetPieces& pieces);

// One page after the wiring.
struct WiredPage
{
    std::vector<DrawnItem> items;
    // The labelled form's wires, junctions and labels of every net the wiring changed: W6 puts a net back by
    // them.
    std::map<std::string, std::vector<DrawnItem>> labelledForms;
    std::map<std::string, std::int32_t> joinsOf;        // the joins kept, of every net the wiring changed
    std::map<std::string, std::set<PinRef>> carriersOf; // NetDrawing::carriers of every net in joinsOf
    // Every net's pieces on the page in the labelled form, and now.
    std::map<std::string, std::int32_t> labelledPiecesOf;
    std::map<std::string, std::int32_t> piecesOf;
    SheetWiringNote note;
};

// W1 to W5 and W7 on one page: `pieces` its nets' pieces (PiecesOfPage), `labelled` the page's every item in
// its labelled form (FinishItems', each with its sheet), `size` its page, `notCarriers` PlanNets'. It never
// refuses: a join that fails keeps its labels.
[[nodiscard]] WiredPage WirePage(const SheetInputs& inputs, const PageDrawing& page, PageSize size,
                                 const PagePieces& pieces, const std::vector<DrawnItem>& labelled,
                                 const std::map<std::string, std::set<PinRef>>& notCarriers);

// The checks of a page's items (CheckLayoutPage's, on a layout that holds them).
using PageCheck = std::function<std::vector<WiringFinding>(const std::vector<DrawnItem>& items)>;

// W6: while a finding of `check` names a net the wiring changed, each such net is put back to its labelled
// form (its wires, junctions and labels as `labelledForms` holds them), named in the note's netsPutBack, and
// the check runs again. At most once a net, so it ends. A finding that names no such net is left as it is
// (A18: the caller's INTERNAL). The note's counts are set again from what is left.
void PutBackFaultyNets(WiredPage& page, const PageCheck& check);

} // namespace perfboard::schematic::tidy_detail
