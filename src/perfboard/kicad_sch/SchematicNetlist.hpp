// SchematicNetlist: the netlist of a loaded schematic, by KiCad's own exporter, and the design it describes
// (ADR-0030 point 6: the drawing's side of the proof).
//
// KiCad's netlist exporter (NETLIST_EXPORTER_KICAD, the code behind `kicad-cli sch export netlist --format
// kicadsexpr`) runs with no KIWAY, so it asks no footprint service: every pin of every symbol is kept. With a
// KIWAY, `kicad-cli` leaves out a pin whose number is not a pad of its footprint (the M8b plan's K8; B513):
// the proof wants every pin. The text is read by perfboard::schematic's own reader into our types.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/schematic/Design.hpp"

#include <string>

class SCHEMATIC;

namespace perfboard::kicad_sch {

// KiCad's netlist of the schematic as it is in memory, in KiCad's s-expression form (the same text
// `kicad-cli sch export netlist` writes, unindented). Its header carries the time it was made (KiCad's own
// `(date ...)`), so two exports differ there; ReadDesign and the canonical netlist don't keep it. Throws
// core::EngineException (k_Internal) if KiCad's exporter fails.
[[nodiscard]] std::string ExportKicadNetlist(SCHEMATIC& kicadSchematic);

// The schematic's design: ExportKicadNetlist's text read by schematic::ReadKicadNetlist (canonical order).
// M8b2-T6a-1b D3: KiCad's netlist has no visible flag, so the shown marks are read from the placed symbols: a
// field is shown when it is visible on any unit of the part (on any sheet instance of that reference). Throws
// core::EngineException as those two do.
[[nodiscard]] schematic::Design ReadDesign(SCHEMATIC& kicadSchematic);

} // namespace perfboard::kicad_sch
