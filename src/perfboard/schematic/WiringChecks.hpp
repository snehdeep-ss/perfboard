// WiringChecks: the checks CheckLayout gains for the readable drawing (M8b2-T5; the lead's T2.8, "CheckLayout
// gains", with H2 and H3 of the plan's "Hard rules", in docs/plan/milestones/M8b2-readable-drawing.md). They
// run on a plain form of one drawn page, SheetWiring, so the layout (T6a-1: from its layout text version 2)
// and the tests fill it alike; T6a-1 calls CheckWiring from CheckLayout. No KiCad.
//
// What each finding means (`kind`):
// - "off_grid", "outside_area": a wire end, junction, label point or pin end off the 1.27 mm grid, or outside
//   H2's area (T2.5 rule 6) of the sheet's own page (SheetWiring::page). "not_straight": a wire not along x
//   or y. "zero_length": a wire of length 0.
// - "joins_other_net": connection points of two nets at one point (K1 joins them).
// - "touches_other_net": a wire passes over or ends on a connection point of another net: a pin end (an open
//   pin, or one marked no-connect, is another net to every net), a wire end or bend, a junction, a label
//   point, a power symbol's point (T2.8 rule 3; K6).
// - "along_other_net": two nets' wires share a length (rule 4; K7 merges them). Rule 5 needs no check of its
//   own: a crossing that is not straight through at inner points of both is one of these.
// - "in_other_room": an item of one net (a wire point, a label, a junction, a pin end) on a lane point of
//   another net's room (rule 6, A5). "rooms_meet": one lane point in the rooms of two nets.
// - "in_other_label_box": a wire point of one net inside or on the edge of another net's label box, where the
//   point is no lane point of the wire's own net (A5: a lane point belongs to its own pin's room only).
// - For one net: "own_overlap" (two of its wires share a length), "not_merged" (two of its wires in one line
//   touch end to end where fewer than 3 exits meet: KiCad's clean-up would merge them, K7), "own_crossing"
//   (two of its wires cross), "over_own_pin" (its wire passes over its own pin end), "pin_end_joined" (more
//   than one of its wires ends on a pin end; a PWR_FLAG's pin, which sits on a stub with the junction three
//   pins need, T2.9 A13, may have two), "dangling_end" (a wire end that joins nothing),
//   "label_not_on_one_end" (a label's point is not where exactly one wire of its net ends).
// - "tee_in_room": 3 or more exits on a lane point of a room of that point's own net (rule 8: a stub and a
//   wire in a room are closed but at their terminal, which takes one wire end; so no tee on a stub and no
//   second wire joining the wire under a label). The rooms here are the pins' rooms of A5, not A14's lanes
//   kept past a room's end, where a tap's tee belongs. So the layout gives NO room to a pin that a rule-made
//   wire meets in a tee or at a shared point: a tap's signal pin (A8: its stub ends on the lane, A14 joins it
//   by rule), two units' pins stacked on one point, and the pin of a series part that faces its attach pin.
//   Such a pin has its stub and no room (the lead's reading of A8, BACKLOG B571). If a case is ever found
//   that needs a room there, this check's rule changes first, not the drawing. One tee is allowed (T2.11
//   rule 5e, M8b2-T8f): when a room holds no label of its net, its one point of 3 exits with a junction,
//   where a wire leaves the lane sideways to the net's label at its other end (a label teed off its lane).
// - "in_other_label_box" is given once for each wire and label box, at the first grid point under the box.
// - "junction_missing" (3 or more exits by KiCad's count, CountExits, and no junction), "junction_extra" (a
//   junction where fewer than 3 meet), "four_exits" (4 or more exits at one point: never drawn).
// - "box_overlap": two boxes overlap by H1's test (T2.5 rule 5; BoxOverlaps.hpp), on the layout's own boxes;
//   it names the net of each label among the two (OverlapBox::net).
// Walls (T2.8 rule 2) are not checked here (BACKLOG B576).
#pragma once

#include "perfboard/schematic/BoxOverlaps.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"
#include "perfboard/schematic/SchematicGeometry.hpp"
#include "perfboard/schematic/SchematicPage.hpp"
#include "perfboard/schematic/WireTree.hpp"

#include <compare>
#include <cstdint>
#include <string>
#include <vector>

namespace perfboard::schematic {

enum class SheetPinKind : std::uint8_t {
    k_Part,        // a pin of a part (or of a sheet symbol)
    k_PowerSymbol, // the one pin of a power symbol
    k_PwrFlag,     // the one pin of a PWR_FLAG
};

// One pin on the page.
struct SheetPin
{
    // The symbol item it belongs to (a part's unit, "#PWR3", "#FLG1"): KiCad counts one exit per symbol at a
    // point (WireTree.hpp).
    std::string symbol;
    std::string pin; // its number, for the findings' words
    std::string net; // empty: an open pin or one marked no-connect, another net to every net
    PointNm endNm;
    SheetPinKind kind = SheetPinKind::k_Part;
    // false for a pin of KiCad's type no_connect: KiCad does not count it as an exit.
    bool isConnectable = true;
};

struct SheetWire
{
    std::string net;
    WireNm wire;
};

// A label (local, global or hierarchical) at its point.
struct SheetLabel
{
    std::string net;
    PointNm atNm;
    // Its pin, "U1.3" (empty: none).
    // NOLINTNEXTLINE(readability-redundant-member-init): "{}" for GCC, as in SchematicDrawing.hpp
    std::string pin{};
};

struct SheetJunction
{
    std::string net;
    PointNm atNm;
};

// A label's box on the page (A5): the box T3 measured for that label there, not rounded to the grid.
struct SheetLabelBox
{
    std::string net;
    ScoredBoxNm boxNm;
    // Its label's pin, "U1.3" (empty: none).
    // NOLINTNEXTLINE(readability-redundant-member-init): "{}" for GCC, as in SchematicDrawing.hpp
    std::string pin{};
};

// A pin's room: its lane points (T2.9 A5).
struct SheetRoom
{
    std::string net; // empty: an open pin's room
    std::string pin; // "U1.3", for the findings' words
    std::vector<PointNm> lanePointsNm;
};

// One drawn page, as the checks need it.
struct SheetWiring
{
    std::vector<SheetPin> pins;
    std::vector<SheetWire> wires;
    std::vector<SheetLabel> labels;
    std::vector<SheetJunction> junctions;
    std::vector<SheetRoom> rooms;
    std::vector<SheetLabelBox> labelBoxes; // each label's box (A5, measured, not rounded)
    std::vector<OverlapBox> boxes; // H1's boxes (each symbol's body and pins, each field apart, labels, ...)
    PageSize page = k_firstPage;   // H2's area is this page's (SchematicPage.hpp; Q103 a)
};

// A label, or a pin's room, that a finding is about: its net and its pin ("U1.3"; empty for a label with no
// pin). The step-by-step drawing tells "a name too long for its room" from its own fault by these (M8b2-T7,
// T2.11 rule 5; T2.5 rule 9).
struct FindingLabel
{
    std::string net;
    std::string pin;

    auto operator<=>(const FindingLabel&) const = default;
};

struct WiringFinding
{
    std::string kind;
    std::string text;              // plain English, naming the point and the nets
    std::vector<std::string> nets; // the nets it names, sorted (T2.9b W6 puts a routed net back by them)
    // The labels and rooms it is about, sorted: "in_other_room" the room's (and the item's, when the item is
    // a label), "rooms_meet" each room's, "tee_in_room" the room's (M8b2-T8e), "in_other_label_box" the box's
    // label, "box_overlap" each label among the two boxes. Empty for every other kind: a wire, junction or
    // pin that touches or joins another net is never a label's fault.
    // NOLINTNEXTLINE(readability-redundant-member-init): "{}" for GCC, as in SchematicDrawing.hpp
    std::vector<FindingLabel> labels{};

    auto operator<=>(const WiringFinding&) const = default;
};

// Every finding above, sorted, each once. Empty when the page holds every rule.
[[nodiscard]] std::vector<WiringFinding> CheckWiring(const SheetWiring& sheet);

// The findings in CheckLayout's form.
[[nodiscard]] std::vector<DrawingProblem> ToDrawingProblems(const std::vector<WiringFinding>& findings);

} // namespace perfboard::schematic
