// NewFolder: the one way this library makes the folder it writes a copy or a new project into, and takes back
// what it wrote when a write fails. The folder must not exist, or be an empty folder: never over a file.
//
// Internal: no KiCad, but only this library's own .cpp files use it.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <filesystem>
#include <string>

namespace perfboard::kicad_sch {

// Makes `folder` (absolute), or takes it as it is if it is an empty folder. Returns whether it was made here.
// Throws core::EngineException: k_Conflict if it exists and is not an empty folder, k_IoError if it can't be
// made or read. `what` starts each message ("can't save a copy").
[[nodiscard]] bool MakeNewFolder(const std::filesystem::path& folder, const std::string& what);

// Takes back what a failed write put into `folder`: everything in it, and the folder itself if MakeNewFolder
// made it. Never throws.
void RemoveFailedWrite(const std::filesystem::path& folder, bool isFolderMade) noexcept;

} // namespace perfboard::kicad_sch
