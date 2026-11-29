// EmptyProject: a new, empty KiCad schematic project (one empty root sheet and a project file), written into
// a new folder, for a schematic the engine draws from nothing (M8b-T6 on).
//
// Made as KiCad makes a new schematic and saves it (SCHEMATIC::CreateDefaultScreens, then the steps of
// SCH_API_SAVE::SaveSchematicAs): KiCad's own writer, our KiCad's file version. KiCad's item-ID generator is
// seeded first (k_itemIdSeed), so the same name gives the same bytes in every process. Open the result with
// SchematicLoader; a file our KiCad wrote saves to the same bytes again. Its root page is A3, landscape
// (B869, M8b2-T6b: the drawing's own area is A3's; KiCad's new screen would be A4).
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <filesystem>
#include <string>

namespace perfboard::kicad_sch {

// Writes <name>.kicad_sch and <name>.kicad_pro into `folder` and returns the root sheet's absolute path.
// `folder` must not exist or be an empty folder; `name` is letters, digits, '-' and '_'. Needs a running
// SchematicProgram and no open SchematicLoader (KiCad keeps one active project). Throws
// core::EngineException: k_InvalidArgument for a bad name, k_Conflict if the folder is not new or empty,
// k_IoError if a file can't be written (what was written is removed again).
[[nodiscard]] std::filesystem::path MakeEmptyProject(const std::filesystem::path& folder,
                                                     const std::string& name);

} // namespace perfboard::kicad_sch
