// SchematicSaver: saves a copy of a loaded schematic project into a NEW folder (ADR-0030 point 8).
//
// What is written: every sheet file of the hierarchy, each at the same path relative to the project's folder
// as in the source (folders below it made as needed, at any depth), by KiCad's own sheet writer
// (SCH_API_SAVE::SaveSheetToFile, the writer of KiCad's own save, SCH_API_SAVE::SaveSchematic), and the
// project file (.kicad_pro, named after the root sheet), as KiCad's save brings it up to date
// (SCH_API_SAVE::UpdateProjectFile), written by KiCad's settings manager as a copy into the new folder. The
// project file matters: bus aliases live there, not in the sheets (the spike's S2). A project with no
// .kicad_pro gets none: KiCad then uses its default project, which every later load shares, so the save
// leaves it alone. Not copied: the project's local settings (.kicad_prl: the editors' view state, no design
// data; KiCad writes it or not depending on what the load found, so a copy of a copy would differ by it),
// library files, library tables and the board. A .kicad_sch carries a copy of every symbol it uses, so the
// copy opens on its own.
//
// It never writes over a file and never into the source: the folder must not exist or be empty, and must not
// be the project's own folder (a folder inside it, such as perfboard-out/..., is fine). Every sheet must lie
// inside the project's folder. If anything fails, what was written is removed again.
//
// A file our KiCad wrote saves to the same bytes again (the spike's L3: 17 of 17 demo folders from the second
// save on). The FIRST save of a file an older KiCad wrote may differ in more than its version line: KiCad's
// load changes some old files (B516, B517; the M8b plan's G1 note). So the result names every sheet that was
// written by an older file version, for the caller to say so.
//
// Changes the loaded project in memory as KiCad's save does (the ERC exclusions, the sheet list in the
// project file), never on disk.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/kicad_sch/SchematicLoader.hpp"

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace perfboard::kicad_sch {

// A sheet file of the source that an older KiCad wrote (its file format version is below ours). A sheet made
// in the session (no version recorded at load) is ours, never listed (M8b-T9).
struct OlderSheet
{
    std::string file;             // relative to the project's folder, '/' between folders
    std::int32_t fileVersion = 0; // e.g. 20250114
};

struct SavedCopy
{
    std::filesystem::path folder;    // the new folder, absolute
    std::filesystem::path rootSheet; // the copy's root sheet, absolute: open it with SchematicLoader
    // Every file written, relative to `folder` with '/' between folders, sorted (the sheets and the
    // .kicad_pro).
    std::vector<std::string> files;
    std::int32_t ourFileVersion = 0;     // the schematic file version our KiCad writes
    std::vector<OlderSheet> olderSheets; // sorted by file; empty if every sheet was ours already
};

// Saves a copy of `loader`'s project into `newFolder` (see the top of this file). Throws
// core::EngineException: k_Conflict if the folder exists and is not an empty folder; k_InvalidArgument if it
// is the project's own folder or a sheet lies outside the project's folder; k_IoError if a file can't be
// written.
[[nodiscard]] SavedCopy SaveSchematicCopy(SchematicLoader& loader, const std::filesystem::path& newFolder);

} // namespace perfboard::kicad_sch
