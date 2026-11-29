// SheetView: what one sheet of a schematic holds, in short form, for the AI (M8b-T8, BACKLOG B52: the
// `sheet` query). Its parts (reference, value, symbol, footprint, pin count), the nets its parts' pins are
// on (each with the pins on this sheet and how many are elsewhere), its labels and power symbols (kind, text,
// place in nm), the pins it marks no-connect, and every sheet of the project by path.
//
// MakeSheetView takes the parts and nets from a design read from KiCad's netlist (kicad_sch's ReadDesign:
// each part's sheet is KiCad's sheet path, "/" or "/power/"), and the labels from the caller (kicad_sch reads
// them from the sheet's page). ToSheetJson writes it as one JSON line in the board views' manner
// (docs/design/ai-views.md): lists capped, with "more_<key>" for what was left out.

#pragma once

#include "perfboard/schematic/Design.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace perfboard::schematic {

struct SheetPart
{
    std::string ref;
    std::string value;
    std::string libId;
    std::string footprint;
    std::size_t pins = 0;

    bool operator==(const SheetPart&) const = default;
};

struct SheetNet
{
    std::string name;              // KiCad's name; an unnamed net's is KiCad's own ("Net-(R1-Pad2)")
    std::vector<std::string> pins; // on this sheet, "R1.2", sorted
    std::size_t pinsElsewhere = 0; // on other sheets
    // A net with no name (Q99): KiCad's own name ("Net-(...") or, after its sheet path, the engine's ("N$3",
    // drawn with a label when it is in pieces). In the JSON as "unnamed": true, only when true.
    bool isUnnamed = false;

    bool operator==(const SheetNet&) const = default;
};

// A label or a power symbol on the sheet's page.
struct SheetLabel
{
    std::string kind; // "global", "local", "hierarchical", "power"
    std::string text; // the label's text, or a power symbol's net (its value)
    std::int64_t xNm = 0;
    std::int64_t yNm = 0;

    auto operator<=>(const SheetLabel&) const = default;
};

struct SheetView
{
    std::string sheetPath;                  // "/" for the root, "/power/"
    std::vector<std::string> sheets;        // every sheet of the project by path, sorted
    std::vector<SheetPart> parts;           // by reference (natural order)
    std::vector<SheetNet> nets;             // by name
    std::vector<SheetLabel> labels;         // by kind, text, place
    std::vector<std::string> noConnectPins; // "R1.2", sorted

    bool operator==(const SheetView&) const = default;
};

// The view of the sheet `sheetPath` from `design` (parts on it, the nets their pins are on), with `sheets`
// and `labels` as given (sorted here).
[[nodiscard]] SheetView MakeSheetView(const Design& design, std::string sheetPath,
                                      std::vector<std::string> sheets, std::vector<SheetLabel> labels);

// The view as one JSON line (no newline at its end): {"sheet", "sheets", "parts": [{ref, value, lib_id,
// footprint, pins}], "nets": [{name, pins, pins_elsewhere}], "labels": [{kind, text, x_nm, y_nm}],
// "no_connect": [...]}, each list after "sheet" capped at `maxItems` with "more_<key>" for the rest.
[[nodiscard]] std::string ToSheetJson(const SheetView& view, std::size_t maxItems);

// One line for the AI: "sheet /power/: 4 parts, 6 nets, 5 labels, 1 no-connect pin (of 3 sheets)", and
// "; lists capped at N" when one was cut.
[[nodiscard]] std::string SheetSummary(const SheetView& view, std::size_t maxItems);

// The worker's `sheet` answer (PipeProtocol.hpp): {"summary": SheetSummary, "view": ToSheetJson}, one line.
[[nodiscard]] std::string ToSheetResultJson(const SheetView& view, std::size_t maxItems);

} // namespace perfboard::schematic
