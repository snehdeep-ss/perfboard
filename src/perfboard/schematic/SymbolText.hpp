// SymbolText: reads one KiCad symbol, as a schematic's lib_symbols or a .kicad_sym library holds it
// ("(symbol \"Device:R\" ... (symbol \"R_1_1\" (pin passive line ... (number \"1\" ...))))"), into what the
// planner needs: its name, whether it is a power symbol, its pins and its default fields. It follows KiCad's
// own reader (eeschema/sch_io/kicad_sexpr/sch_io_kicad_sexpr_parser.cpp, parseLibSymbol and parseSymbolPin,
// KiCad 137344c0) for the parts it reads; the drawn shapes only as boxes (SymbolShapes.hpp, M8b2-T6a-1);
// everything else in the text (fills, text sizes of pins) is skipped.
//
// - Units: the pins of every unit (a unit's pins sit in a sub-symbol "<name>_<unit>_<body style>"; unit 0
//   holds what all units share).
// - Body styles: the pins of the first body style only (body style 1, and 0: what all styles share). A
//   second body style (KiCad's "De Morgan" form) draws the same pins again, so reading it would count each
//   pin twice.
// - A derived symbol (`extends`) has no pins of its own: it is refused; send the full symbol.
// - Pin names and numbers are kept as written. (KiCad reads "~" as "no name" only in files older than its
//   format of 2025-03-18; a symbol sent with an op goes into a new file, where "~" is a name.)
// - Where each pin is (M8b-T6): its connection end and the way it points out of the symbol (PinEnd). In
//   KiCad's library a pin's (at x y angle) IS its connection end, and its body runs `length` from there in
//   the angle's direction (eeschema/sch_pin.cpp:908-928, SCH_PIN::GetPinRoot: PIN_RIGHT is position plus
//   length in x). So a wire leaves the end the other way. The library's y is up; KiCad's reader turns it
//   over (parseXY( true ) for a pin's at: sch_io_kicad_sexpr_parser.cpp:2105 and its .h:203-212), and so
//   does this reader: a PinEnd is in the page's axes, y down. Values are decimal mm, read exactly into nm
//   (ParseMmAsNm). The angle must be 0, 90, 180 or 270 (KiCad: parser.cpp:2107-2114).
// The text itself is not changed or kept here: the planner hands it on as given (M8b-T6 gives it to KiCad).

#pragma once

#include "perfboard/schematic/Design.hpp"
#include "perfboard/schematic/SchematicGeometry.hpp"
#include "perfboard/schematic/SymbolShapes.hpp"

#include <cstdint>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace perfboard::schematic {

// Where one pin connects, relative to the symbol's origin, as the symbol is drawn unturned and unmirrored.
struct PinEnd
{
    std::string number;    // as Pin::number
    std::int32_t unit = 1; // the unit it belongs to; 0: shared by all units (KiCad's "<name>_0_<style>")
    PointNm endNm;         // the connection end, page axes (y down), from the symbol's origin
    Direction outward = Direction::k_Left; // the way a wire leaves the end: away from the pin's body
    std::int64_t lengthNm = 0;             // the pin's body, from the end against `outward`
    // (hide yes), or the bare `hide` of older files (parser.cpp:2089-2094 and :2124-2127).
    bool isHidden = false;

    // The other end of the pin, where it meets the symbol's body.
    [[nodiscard]] PointNm RootNm() const noexcept;

    auto operator<=>(const PinEnd&) const = default;
};

struct SymbolInfo
{
    std::string name;            // as the text names it: "Device:R", or "R" in a library file
    bool isPower = false;        // the text has (power): a power symbol, not a part
    std::vector<Pin> pins;       // in the order the text gives them; not checked for repeats here
    std::vector<PinEnd> pinEnds; // one for each of `pins`, in the same order
    // M8b2-T6a-1 (T2.9 A3): the box of each drawn shape (SymbolShapes.hpp), of the same units and body style
    // as the pins, in the order the text gives them.
    std::vector<ShapeBox> shapeBoxes;
    // KiCad's own fields as the symbol sets them (its "Value", "Footprint", "Datasheet", "Description"
    // properties); empty when the text has none. A part placed from the symbol starts with these.
    std::string value;
    std::string footprint;
    std::string datasheet;
    std::string description;
    // The library hides its Value: a part placed from it and never marked keeps it hidden (D3: a part never
    // marked keeps its library's flags).
    bool isValueHidden = false;
};

// The symbol, or a plain-English reason the text is not one KiCad symbol: not an s-expression, not a
// (symbol "name" ...), a sub-symbol whose name is not "<name>_<unit>_<body style>", a pin with an unknown
// electrical type or no number, a pin whose (at x y angle) or (length) does not read (a number that is not
// plain decimal mm, an angle not 0, 90, 180 or 270), a drawn shape whose points do not read, or `extends`.
// A pin with no (at) is read at 0 0, angle 0; one with no (length), as length 0 (KiCad writes both for every
// pin).
[[nodiscard]] std::variant<SymbolInfo, std::string> ReadSymbolText(std::string_view text);

} // namespace perfboard::schematic
