// TidyParts: one part of the readable drawing drawn alone, with its whole footprint (M8b2-T6a-1, T2.9 A2 to
// A7, A13): its units side by side, each pin's room with its label's box (A5, with the lead's stagger), its
// two shown fields (A6), its power pins' stubs, power symbols and PWR_FLAGs (A13), its no-connect flags.
// Shared by the layout's files, used nowhere else (not API). Positions are from the part's origin.
#pragma once

#include "perfboard/schematic/TidyCanvas.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <variant>
#include <vector>

namespace perfboard::schematic::tidy_detail {

// What the drawing knows of each pin of the design.
struct NetFacts
{
    std::map<PinRef, std::string> netOf;
    std::set<std::string> powerNets; // by FindPowerNets (part 1's rule)
    std::set<PinRef> flagPins;       // the first feed pin of each net that needs a PWR_FLAG
    std::set<PinRef> noConnects;
    std::set<std::string> crossSheetNets; // nets with pins on 2 or more sheets: global labels
};
[[nodiscard]] NetFacts FactsOfDesign(const Design& design);

// The net name a footprint gives a pin on no net: another net to every net.
[[nodiscard]] std::string OpenNetOf(const PinRef& pin);

enum class PinKind : std::uint8_t {
    k_Room,      // a pin that can carry a label (A5): on a net that is not a power net, or open
    k_Power,     // its stub and its power symbol (and its PWR_FLAG)
    k_NoConnect, // KiCad's flag on its end
    k_Joined,    // met by a rule-made wire (A8, A14): its stub only (of `stubSteps`), no room
    k_Stacked,   // a pin at the same point as a pin before it of the same unit, served by that pin's items
};

struct PinPlace
{
    PinRef pin;
    std::int32_t unit = 1;
    PointNm atNm;
    Direction outward = Direction::k_Left;
    std::string net; // empty: open, or marked no-connect
    PinKind kind = PinKind::k_Room;
    std::int32_t roomSteps = 0;  // k_Room: its lane points run from its end for this many steps
    std::int32_t labelSteps = 0; // k_Room: where its label sits on its end form: k_stubSteps, or more when
                                 // staggered
    bool isStaggered = false;
    bool isGlobal = false;      // k_Room: the label it needs is a global one
    std::int32_t stubSteps = 0; // k_Power, k_Joined: the stub's length
};

struct PartDrawing
{
    std::string refdes;
    std::string sheet;
    SymbolTurn turn;
    std::map<std::int32_t, PointNm> unitOrigins; // by unit; unit 1's (or the first's) is the part's origin
    std::vector<PinPlace> pins;
    Footprint footprint;
    // Symbols, fields, no-connect flags, power stubs, power symbols and PWR_FLAGs. Labels and the stubs of
    // pins with rooms come later, when the drawing knows which pins rule-made wires join (A15).
    std::vector<DrawnItem> items;
    std::int32_t staggeredPairs = 0;
    std::map<std::int32_t, Box> pinsBoxes; // R4's box of each unit
    std::map<std::int32_t, Box> bodyBoxes;
};

// `joined`: pins met by a rule-made wire, with the length of their stub (0: the wire ends on the pin).
// `fieldRow` (M8b2-T6a-1b D2): for a part of 2 pins lying on a lane, the side of it (up or down for a lane
// along x, left or right for one along y) where its shown fields stand in one text row; nullopt: A6's places.
// A refusal (DRAWING_OVERLAP) when the symbol's own pins clash: two pins of one unit that end at one point
// and are not on one net (B525), a pin's stub on another pin, or two pins' rooms that meet (A4, A18).
[[nodiscard]] std::variant<PartDrawing, SchErrorInfo>
DrawPartAlone(const NetFacts& facts, const Part& part, const SymbolGeometry& geometry, SymbolTurn turn,
              const std::map<std::string, std::int32_t>& joined, std::optional<Direction> fieldRow);

// The pin that stands for pin `number` on the drawing: the pin itself, or the leader of its place when it is
// stacked under another pin (B525); nullptr when the drawing has no such pin.
[[nodiscard]] const PinPlace* LeaderOf(const PartDrawing& drawing, const std::string& number);

// Moves every position of the part (its items, pins, footprint and boxes) by `by`.
void MovePart(PartDrawing& drawing, PointNm by);

} // namespace perfboard::schematic::tidy_detail
