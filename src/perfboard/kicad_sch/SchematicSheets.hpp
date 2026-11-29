// SchematicSheets: one sheet of a loaded schematic, for the engine's `sheet` query and its pictures (M8b-T8,
// BACKLOG B52 and B42's schematic part).
//
// A sheet is named by its path as KiCad writes it ("/", "/power/"), its path without the last slash
// ("/power"), or its own name ("power"; the root: "" or "/"). A name no sheet has, or one that two nested
// sheets share, is refused (core::EngineException k_NotFound) with the project's sheet paths.
//
// ViewSheet: the sheet's parts and nets from KiCad's own netlist of the schematic as it is (ReadDesign), and
// its labels and power symbols read from its page (schematic::SheetView).
//
// PlotSheet: a picture of the sheet by KiCad's own plotter (SCH_PLOTTER, K9), as `kicad-cli sch export
// png|svg` makes one (eeschema/eeschema_jobs_handler.cpp, InitRenderSettings and JobExportPlot: the default
// colour theme, the drawing sheet, the default font, the plot job's pen width), with no window and no
// display. A drawing sheet the project names by a relative path is found in the project's folder, never in
// the worker's working folder; one that can't be loaded is told on the standard error and KiCad's default
// frame is drawn, as kicad-cli goes on too. The file goes into a scratch folder the caller names, is read
// back and removed. A PNG's resolution is the whole number of dpi that makes its width nearest `widthPx`
// (KiCad's limits: 72 to 2,400 dpi). An SVG's title loses the date KiCad writes into it; but KiCad's plotter
// writes the same strokes in another grouping and order from one picture to the next (seen at M8b-T8), so two
// SVGs of one sheet can differ in their bytes, never in what they draw.
//
// Neither changes the schematic as saved (plotting sets KiCad's current sheet and page numbers in memory,
// which it sets back).
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/schematic/PipeProtocol.hpp"
#include "perfboard/schematic/SchematicLayout.hpp"
#include "perfboard/schematic/SheetView.hpp"

#include <cstdint>
#include <filesystem>
#include <string>

class SCHEMATIC;

namespace perfboard::kicad_sch {

inline constexpr std::int32_t k_defaultSheetWidthPx = 1'600; // as the board's pictures
inline constexpr std::int32_t k_maxSheetWidthPx = 8'000;

// The view of `sheet` (see the top). Throws core::EngineException: k_NotFound for an unknown sheet, and as
// ReadDesign does.
[[nodiscard]] schematic::SheetView ViewSheet(SCHEMATIC& schematic, const std::string& sheet);

// A picture of `sheet` (see the top), written into and read back from `scratchFolder` (made here, removed
// after). `widthPx` 0: k_defaultSheetWidthPx. Throws core::EngineException: k_NotFound for an unknown sheet,
// k_InvalidArgument for a width out of range, k_IoError if KiCad's plotter wrote no file.
[[nodiscard]] schematic::RenderedSheet PlotSheet(SCHEMATIC& schematic, const std::string& sheet, bool isSvg,
                                                 std::int32_t widthPx,
                                                 const std::filesystem::path& scratchFolder);

// Q103 a: each sheet whose page differs between the layout `before` and the layout `after` (its page records,
// schematic::PageOfSheet) gets KiCad's paper of that page's name, landscape ("A3", "A2", "A1";
// common/page_info.cpp), set on its screen (SCH_SCREEN::SetPageSettings), so the saved file carries it and
// KiCad opens the sheet with the right frame. A sheet whose page did not change keeps the paper it has, a
// person's own too. Not an item of the drawing: the push, its proof and the netlist do not see it. A sheet
// with a page record only in `before` that the schematic no longer has is skipped (B873 item 3: gone with its
// page). Throws core::EngineException k_NotFound for a sheet `after` names that the schematic does not have.
void SetSheetPages(SCHEMATIC& schematic, const schematic::SchematicLayout& before,
                   const schematic::SchematicLayout& after);

} // namespace perfboard::kicad_sch
