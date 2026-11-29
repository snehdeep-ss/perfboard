// KicadNetlist: reads the netlist KiCad writes (`kicad-cli sch export netlist --format kicadsexpr`, and
// NETLIST_EXPORTER_KICAD in process) into a Design. This is how the proof reads the drawing (ADR-0030, point
// 6), and how a reference design is taken from an engineer's schematic. Only the text is needed: no KiCad.
//
// What is read (the form: eeschema/netlist_exporters/netlist_exporter_xml.cpp at KiCad 137344c0, written as
// s-expressions by netlist_exporter_kicad.cpp):
// - (design (sheet (name "/power/") ...)): the sheets, by their path; a sheet's parent is the path one
//   level up, the root "/" has none.
// - (components (comp ...)), required: each part's ref, value, footprint, datasheet, description,
//   (libsource (lib) (part)) as libId "lib:part", the sheet from (sheetpath (names)), and its fields: the
//   comp's (fields (field (name "N") "V")) when it has them (newer files), else its (property (name "N")
//   (value "V")) entries (older files). KiCad's own fields fill the members the comp's own (value),
//   (footprint), ... left empty (an older file's description comes from its libsource); Reference, Sheetname,
//   Sheetfile and ki_* are dropped; only the rest go to Part::fields.
// - (libparts (libpart (lib) (part) (pins (pin (num) (name) (type))))): each part's pins, by its
//   libsource (an older file's (aliases (alias)) too). A pin number a libpart lists twice is read once (the
//   first). A pin of a (node) its libpart lacks is added from the node, its name from the node's pinfunction.
// - (nets (net (name) (node (ref) (pin) (pinfunction) (pintype))))), required: the nets. KiCad writes a pin
//   with a no-connect mark as pintype "<type>+no_connect". A net of one such pin is not kept as a net: its
//   pin goes to the design's no-connect pins (KiCad names that net itself). Stacked pins (several pins of one
//   part at one place, each with its own number) are read as the separate pins they are; when KiCad marks a
//   stacked group no-connect, it writes one net of all of them with the mark on each: that net is kept and
//   the mark dropped, since the pins are joined. (M8b-1's own designs have no stacked pins: Design.hpp.)
// Everything else (dates, title blocks, libraries, classes, variants) is skipped. The netlist has no field's
// visible flag, so every part gets the default shown marks (M8b2-T6a-1b D3: the Value shown, user fields
// hidden); kicad_sch's ReadDesign reads the marks from the placed symbols.

#pragma once

#include "perfboard/schematic/Design.hpp"

#include <string_view>

namespace perfboard::schematic {

// The netlist's design, in canonical order (SortDesign). Throws core::EngineException (k_InvalidArgument) on
// a bad text, naming the line and what was expected: not an s-expression (SExpression.hpp), not an (export
// ...), no (components ...) or no (nets ...), a comp with no ref, a node with no ref or pin, an unknown pin
// type. It does not check the design's
// own consistency: run Validate for that.
[[nodiscard]] Design ReadKicadNetlist(std::string_view text);

} // namespace perfboard::schematic
