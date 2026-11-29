// SchematicProgram: starts KiCad's core for the schematic worker with no windows, and shuts it down again
// (ADR-0030 point 1).
//
// Creating one starts wxWidgets with no display, installs the worker's program object (SchematicPgm), starts
// KiCad's settings manager, registers KiCad's program settings (KICAD_SETTINGS: KiCad's library tables need
// them, library_manager.cpp:605-608), starts the worker's own kiface (SchematicKiface: the schematic editor's
// and the symbol editor's settings, as eeschema starts), loads the global library tables as `kicad-cli` does
// (kicad/kicad_cli.cpp:552-557), and loads KiCad's default font. Destroying it shuts all of that down in
// reverse order. Create it first in main(), and let everything that uses KiCad end before it.
//
// KiCad's config and cache folders are the worker's own (WorkerDataFolder()), never the user's desktop
// KiCad's. With an empty config folder there is no global library table, as for `kicad-cli` with an empty
// config: only a project's own tables are read.
//
// It never makes a window. CountTopLevelWindows() lets a program check that at its end.
//
// KiCad keeps process-wide singletons, so only one SchematicProgram may exist per process.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <cstddef>
#include <filesystem>
#include <memory>

namespace perfboard::kicad_sch {

class SchematicPgm;

// The worker's own data folder: the engine's data folder (PERFBOARD_ENGINE_DATA when set and not empty, a
// relative name taken from the current folder; else ~/.local/share/perfboard/engine, /tmp/... if HOME is
// unset) with "schematic" added. KiCad's config and cache folders live in it. The engine's data folder is
// worked out the same way as the board half's kicad::EngineDataFolder(), which this program cannot link.
// Worked out once, at the first call; doesn't create the folder.
[[nodiscard]] std::filesystem::path WorkerDataFolder();

// How many top-level windows exist now. The worker makes none, so anything but 0 is a bug.
[[nodiscard]] std::size_t CountTopLevelWindows();

class SchematicProgram
{
public:
    // Throws core::EngineException (k_Internal) if KiCad can't start. argc/argv are passed on to wxWidgets.
    SchematicProgram(int argc, char** argv);
    ~SchematicProgram();

    SchematicProgram(const SchematicProgram&) = delete;
    SchematicProgram& operator=(const SchematicProgram&) = delete;
    SchematicProgram(SchematicProgram&&) = delete;
    SchematicProgram& operator=(SchematicProgram&&) = delete;

private:
    // Undoes whatever the constructor got done, in reverse order (the destructor, or a failed constructor).
    void Shutdown() noexcept;

    std::unique_ptr<SchematicPgm> m_program;
    bool m_isWxStarted = false;
    bool m_isKifaceStarted = false;
};

} // namespace perfboard::kicad_sch
