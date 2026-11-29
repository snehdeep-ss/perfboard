// Design: the intended schematic, as plain data with no KiCad: its parts with their pins and fields, the nets
// that join pins, the sheets, and the pins marked "no connect". The schematic ops (M8b-T5) change it; the
// drawing (M8b-T6) is made from it; the proof (NetlistCompare.hpp) checks the drawing against it.
//
// Lists keep the order they were given in. SortDesign puts every list in its canonical order (Digest and
// ReadKicadNetlist use it), so two designs that differ only in the order of their items are equal after it.
//
// Not supported in M8b-1: stacked pins (several pins of one part with one number). The op rules (M8b-T5)
// refuse such a symbol (BAD_SYMBOL), and Validate reports a pin number used twice on one part.

#pragma once

#include "perfboard/schematic/PinType.hpp"

#include <compare>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::schematic {

// One pin of one part, e.g. R1 pin 2. Ordered by refdes, then pin, by plain bytes (so "R10" before "R2").
struct PinRef
{
    std::string refdes; // "R1"
    std::string pin;    // the pin's number as KiCad writes it: "2", "A3", "EP"

    // "R1.2"
    [[nodiscard]] std::string ToText() const;

    auto operator<=>(const PinRef&) const = default;
};

struct Pin
{
    std::string number; // "2"
    std::string name;   // "GND"; may be empty
    PinType type = PinType::k_Passive;

    auto operator<=>(const Pin&) const = default;
};

struct Field
{
    std::string name; // "MPN"
    std::string value;
    // M8b2-T6a-1b D3: the field is drawn on the sheet. A user's own field is hidden unless marked.
    bool isShown = false;

    // NOLINTNEXTLINE(readability-implicit-bool-conversion): the defaulted order compares isShown too
    auto operator<=>(const Field&) const = default;
};

struct Part
{
    std::string refdes;      // "U1"
    std::string libId;       // the symbol, "lib:name" ("Device:R")
    std::string value;       // "10k"
    std::string footprint;   // "lib:name" ("Resistor_SMD:R_0402_1005Metric"); may be empty
    std::string datasheet;   // a link or a document name; may be empty
    std::string description; // may be empty
    // The name of the sheet it is on (Sheet::name); empty: the root, when the design names no sheets.
    std::string sheet;
    // The user's own fields only ("MPN"), canonical order: by name. KiCad's own fields (Reference, Value,
    // Footprint, Datasheet, Description) are the members above, never in this list; neither are Sheetname,
    // Sheetfile or KiCad's hidden ki_* fields.
    std::vector<Field> fields;
    std::vector<Pin> pins; // canonical order: by number
    // M8b2-T6a-1b D3: the Value is drawn on the sheet (shown unless marked hidden). The Reference is always
    // shown; Footprint, Datasheet and Description never are.
    bool isValueShown = true;
    // D3: a shown mark was given to this part (by an op, or read from a drawing that is not the default).
    // Only then do the marks decide KiCad's visible flags; a part never marked keeps its library's flags, as
    // before D3 (kicad_sch SetPartFields).
    bool hasShownMarks = false;

    // NOLINTNEXTLINE(readability-implicit-bool-conversion): the defaulted order compares the bools too
    auto operator<=>(const Part&) const = default;
};

// D3: the part's shown fields in the order the layout draws them: the Reference ("Reference", the refdes),
// then the Value when shown, then each shown user field by name. Each with `isShown` true.
[[nodiscard]] std::vector<Field> ShownFieldsOf(const Part& part);

// A named connection between pins. A pin is on one net at most.
struct Net
{
    std::string name;         // "GND"
    std::vector<PinRef> pins; // canonical order: sorted

    auto operator<=>(const Net&) const = default;
};

struct Sheet
{
    std::string name;   // as the design names it; KiCad's netlist gives its path, "/power/"
    std::string parent; // the parent sheet's name; empty for the root

    auto operator<=>(const Sheet&) const = default;
};

struct Design
{
    std::vector<Part> parts;   // canonical order: by refdes
    std::vector<Net> nets;     // canonical order: by name, then pins
    std::vector<Sheet> sheets; // canonical order: by name
    // Pins marked "no connect": left open on purpose. Canonical order: sorted.
    std::vector<PinRef> noConnectPins;

    auto operator<=>(const Design&) const = default;
};

// Puts every list of the design in its canonical order (above). Changes no item, keeps duplicates.
void SortDesign(Design& design);

// A net with no name (Q99, M8b2-T4): a `Connect` with an empty name makes one, and the design keeps it under
// an engine name, "N$" and a number (the planner's; callers can't use such a name). This is the one test
// every other piece of code uses for "this net has no name".
inline constexpr std::string_view k_engineNetPrefix = "N$";
[[nodiscard]] bool IsEngineNetName(std::string_view name) noexcept;

} // namespace perfboard::schematic
