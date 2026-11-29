// SchematicErc: KiCad's ERC (electrical rule check) on a loaded project, as `kicad-cli sch erc` runs it, with
// its findings in our own form (schematic::ErcReport; M8b-T4, ADR-0030 point 7, the M8b plan's K7).
//
// The steps are kicad-cli's (EESCHEMA_JOBS_HANDLER::JobSchErc, eeschema/eeschema_jobs_handler.cpp): the
// project's symbol libraries are loaded first and waited for (the library checks compare with them), the
// drawing sheet is made as kicad-cli makes it (its text variables are checked), then KiCad's ERC_TESTER runs
// with no frame, no progress reporter and NO footprint service (cvpcb: the worker never loads the footprint
// side). Its findings are read as kicad-cli's JSON report reads them with `--severity-all` (errors, warnings
// and the project's exclusions): the same type key, severity, text and sheet.
//
// What can't run as kicad-cli runs it is named in engineSkippedRules, never just missing, each only when the
// project has the check on (the spike's note, part 2):
// - footprint_link_issues: KiCad skips the whole check with no footprint service;
// - pin_map_bad_pad, pin_map_unmapped_pin: the pin-map check runs, but these two need the footprints' pads
//   and are skipped silently with none. (pin_map_stale_pin and pin_map_duplicate_pad run in full.)
// They come with the footprint libraries in the worker (B513).
//
// Exclusions: those the project file keeps (KiCad's "exclude this violation") are found as kicad-cli finds
// them and kept apart in excludedFindings, with the designer's comment; they count in no error or warning.
//
// ERC adds KiCad's markers to the loaded schematic in memory (as kicad-cli does); nothing is written.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/schematic/ErcReport.hpp"

namespace perfboard::kicad_sch {

class SchematicLoader;

// Runs ERC on the loaded project and returns every finding, sorted (schematic::MakeErcReport). Throws
// core::EngineException (k_Internal) if KiCad's ERC throws or gives a severity it has no word for.
[[nodiscard]] schematic::ErcReport RunErc(SchematicLoader& loader);

// Takes ERC's markers off every page again (M8b-T8). A session that goes on editing after an ERC calls it:
// the report holds the findings, and a marker left on a page would be one more item for the next commit's
// item count (SchematicEditor) and for a picture of the sheet.
void RemoveErcMarkers(SchematicLoader& loader);

} // namespace perfboard::kicad_sch
