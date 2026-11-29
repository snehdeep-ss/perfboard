// SchematicLoader: opens a KiCad schematic project read only, as `kicad-cli` opens it, and keeps it loaded
// while it lives (ADR-0030; the M8b plan's K4).
//
// The load is KiCad's own CLI loader (EESCHEMA_HELPERS::LoadSchematic, eeschema/eeschema_helpers.cpp), called
// as `kicad-cli sch ...` calls it with no project open (eeschema_jobs_handler.cpp:265-268): it loads the
// project file beside the root sheet (the .kicad_pro: bus aliases, text variables, ERC settings live there),
// every sheet of the hierarchy, links each symbol to the copy the file carries, repairs junctions of an older
// file, cleans up connections with a bare commit and builds connectivity. So the netlist and ERC see what
// `kicad-cli` sees.
//
// Repeatable loading: KiCad's item-ID generator is seeded with k_itemIdSeed right before every load (on the
// loading thread: the generator is per thread), as the board half's BoardLoader does. Items an older file
// saved without an ID then get the same ID in every load and every process (ADR-0030 point 9).
//
// It never changes the user's files (one file is made and removed in their folder, as kicad-cli does):
// - When it is destroyed, the project is unloaded WITHOUT saving.
// - KiCad writes a lock file (~<name>.kicad_pro.lck) next to the project while loading it. It is released at
//   once, so it exists only for a moment and isn't left behind if the worker is killed.
// - A copy is saved only into a new folder (SchematicSaver.hpp).
//
// Known leak (B518): KiCad's loader makes a bare TOOL_MANAGER for its clean-up commit and never frees it
// (eeschema_helpers.cpp:362). Its pointer never leaves KiCad's function, so it can't be freed from here
// without changing KiCad: one per load.
//
// Needs a running SchematicProgram, which must outlive this object. Only ONE SchematicLoader may exist at a
// time: KiCad keeps one active project.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

class PROJECT;
class SCHEMATIC;

namespace perfboard::kicad_sch {

// The seed for KiCad's item-ID generator before every load. It changes the IDs that items saved without one
// get, so it is a fixed constant; change it only together with every saved journal.
inline constexpr std::uint32_t k_itemIdSeed = 1;

class SchematicLoader
{
public:
    // Opens the project whose root sheet is `rootSheet` (a .kicad_sch). Throws core::EngineException:
    // k_NotFound if the file doesn't exist, k_InvalidArgument if it isn't a .kicad_sch or KiCad can't load it
    // (the message carries KiCad's own reason), k_IoError if it can't be read.
    explicit SchematicLoader(const std::filesystem::path& rootSheet);
    ~SchematicLoader();

    SchematicLoader(const SchematicLoader&) = delete;
    SchematicLoader& operator=(const SchematicLoader&) = delete;
    SchematicLoader(SchematicLoader&&) = delete;
    SchematicLoader& operator=(SchematicLoader&&) = delete;

    // Whether a SchematicLoader exists now (only one may).
    [[nodiscard]] static bool IsAnyOpen() noexcept;

    [[nodiscard]] SCHEMATIC& GetSchematic() noexcept { return *m_schematic; }
    // KiCad's project of the schematic: the .kicad_pro beside the root sheet, or KiCad's default project when
    // there is none (HasProjectFile()).
    [[nodiscard]] PROJECT& GetProject() noexcept;
    // The root sheet, absolute.
    [[nodiscard]] const std::filesystem::path& GetRootSheetConst() const noexcept { return m_rootSheet; }
    // The project's folder: the root sheet's folder. Every sheet of a project that can be saved lies in it.
    [[nodiscard]] std::filesystem::path GetProjectFolder() const { return m_rootSheet.parent_path(); }
    // Whether KiCad read a .kicad_pro beside the root sheet (false: there is none, and KiCad's defaults
    // hold).
    [[nodiscard]] bool HasProjectFile() const noexcept { return m_project != nullptr; }
    // What KiCad's loader reported while loading (warnings), as text; usually empty.
    [[nodiscard]] const std::string& GetLoadMessagesConst() const noexcept { return m_loadMessages; }

private:
    void UnloadProject() noexcept;

    std::filesystem::path m_rootSheet;
    PROJECT* m_project =
        nullptr; // the .kicad_pro's project, owned by KiCad's settings manager; we only unload it
    std::unique_ptr<SCHEMATIC> m_schematic;
    std::string m_loadMessages;
};

} // namespace perfboard::kicad_sch
