// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/BoardLoader.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/FootprintLibraries.hpp"
#include "perfboard/kicad/KicadErrorText.hpp"
#include "perfboard/kicad/KicadIds.hpp"

#include <board.h>
#include <board_loader.h>
#include <chrono>
#include <ki_exception.h>
#include <kiid.h>
#include <netinfo.h>
#include <pcb_io/pcb_io_mgr.h>
#include <pgm_base.h>
#include <project.h>
#include <set>
#include <settings/settings_manager.h>
#include <string>
#include <vector>
#include <wildcards_and_files_ext.h>
#include <wx/filename.h>
#include <zone.h>

namespace perfboard::kicad {

namespace {

using Clock = std::chrono::steady_clock;

// True while a BoardLoader exists (see the header: only one at a time).
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): process-wide by nature.
bool s_isLoaded = false;

double MsSince(const Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// B601: each zone with the null ID, or with an ID an earlier zone already has, gets a new one (see the
// header). Drawn from the seeded generator on the loading thread, so the same file gives the same IDs;
// nothing is drawn on a board whose zones all have their own ID. Returns the new IDs, in the board's zone
// order (B613: the pours whose fill order these IDs decide).
std::vector<std::string> GiveZonesTheirOwnIds(BOARD& board)
{
    std::vector<std::string> given;
    std::set<KIID> taken{niluuid}; // KiCad reads the null ID as "no item" (BOARD::ResolveItem)
    for (ZONE* zone : board.Zones()) {
        if (taken.insert(zone->m_Uuid).second) {
            // A later zone with the same ID pushed this one out of KiCad's ID index at load: put it back. The
            // later one gets a new ID below.
            board.CacheItemById(*zone);
            continue;
        }
        KIID fresh;
        while (board.IsItemIndexedById(fresh)) { // never seen, but an ID must stay one item's
            fresh = KIID();
        }
        board.RebindItemUuid(*zone, fresh); // KiCad's own repair's call: the index learns the new ID too
        given.push_back(IdText(fresh));
    }
    return given;
}

} // namespace

std::string DrawKicadItemId()
{
    return IdText(KIID());
}

BoardLoader::BoardLoader(const std::filesystem::path& boardPath)
{
    PB_ASSERT_ALWAYS(!s_isLoaded, "only one BoardLoader may exist at a time");

    wxFileName boardFile(wxString::FromUTF8(boardPath.string()));
    boardFile.MakeAbsolute();

    if (!boardFile.FileExists()) {
        throw core::EngineException(core::ErrorCode::k_NotFound, "board not found: " + boardPath.string());
    }

    // 1. The project next to the board.
    Clock::time_point start = Clock::now();
    wxFileName projectFile(boardFile);
    projectFile.SetExt(FILEEXT::ProjectFileExtension);

    SETTINGS_MANAGER& settings = Pgm().GetSettingsManager();
    // `false` means there is no .kicad_pro, or it didn't read: KiCad then uses default settings, which is
    // fine, and the API says so (B484).
    m_isProjectFileRead = settings.LoadProject(projectFile.GetFullPath(), /* aSetActive */ true);
    settings.ReleaseProjectLocks(); // remove the lock file now (see the header)
    m_project = settings.GetProject(projectFile.GetFullPath());
    PB_ASSERT_ALWAYS(m_project != nullptr, "KiCad loaded no project, not even a default one");
    s_isLoaded = true; // from here on, every failure path goes through UnloadProject()
    m_timings.projectLoadMs = MsSince(start);

    // 2. The board. The destructor won't run if we throw from here, so unload the project first.
    start = Clock::now();
    try {
        // KiCad makes its shared "orphaned net" object the first time it builds any item that can carry
        // a net (pad, track, via, zone; board_connected_item.cpp:41), and that takes 3 values from the
        // generator. Make it now, before seeding, or a process's first load gets different IDs
        // from every later load (measured on line_ending_drc_pass: 492 field IDs differed).
        static_cast<void>(NETINFO_LIST::OrphanedItem());
        KIID::SeedGenerator(k_itemIdSeed); // same IDs for items saved without one (see the header)
        m_board = BOARD_LOADER::Load(boardFile.GetFullPath(), PCB_IO_MGR::KICAD_SEXP, m_project);
        if (m_board) {
            m_zonesGivenIds = GiveZonesTheirOwnIds(*m_board);
        }
    } catch (const PARSE_ERROR& error) { // the file was read, but isn't a valid board
        UnloadProject();
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    "not a valid board: " + KicadErrorText(error));
    } catch (const IO_ERROR& error) { // the file couldn't be read at all
        UnloadProject();
        throw core::EngineException(core::ErrorCode::k_IoError, "can't read board: " + KicadErrorText(error));
    } catch (...) {
        UnloadProject();
        throw;
    }

    if (!m_board) {
        UnloadProject();
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    "board failed to load: " + boardPath.string());
    }
    m_timings.boardLoadMs = MsSince(start);

    LoadLibraries();
}

// 3. The project's footprint libraries, for KiCad's library checks (M5-T6, B1). KiCad reads them on its
// thread pool, so this thread's seeded ID generator isn't moved on: the board's IDs stay as they were. Part
// of the constructor: on a failure it undoes the board and the project itself.
void BoardLoader::LoadLibraries()
{
    const Clock::time_point start = Clock::now();
    try {
        LoadFootprintLibraries(*m_project);
    } catch (...) {
        m_board.reset();
        UnloadProject();
        throw;
    }
    m_timings.libraryLoadMs = MsSince(start);
}

BoardLoader::~BoardLoader()
{
    m_board.reset(); // the board goes before its project
    UnloadProject();
}

// noexcept on purpose: if KiCad throws while unloading, the process stops (std::terminate).
// Don't "fix" that with an empty catch: the settings manager would be left in a broken state.
void BoardLoader::UnloadProject() noexcept
{
    if (m_project != nullptr) {
        static_cast<void>(Pgm().GetSettingsManager().UnloadProject(m_project, /* aSave */ false));
        m_project = nullptr;
    }
    s_isLoaded = false;
}

} // namespace perfboard::kicad
