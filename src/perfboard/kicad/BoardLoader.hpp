// BoardLoader: opens a KiCad board and its project, and keeps both loaded while it lives.
//
// KiCad keeps a board's settings, net classes and design rules in the project file
// (.kicad_pro, next to the .kicad_pcb), so the project is loaded first, then the board.
// Loading also builds connectivity (which pads are joined) and starts the DRC engine. Last, the
// footprint libraries in the project's own table (fp-lib-table) are loaded, as `kicad-cli pcb drc`
// loads them, so KiCad's library checks can compare each part with its library (M5-T6,
// FootprintLibraries.hpp). No global table is read: KiCad's official libraries come with M9.
//
// Repeatable loading: some files hold items saved without an ID, and KiCad gives each a new random
// ID at every load. So right before every load, KiCad's item-ID generator is seeded with
// k_itemIdSeed (on the loading thread: the generator is per thread). Then the same file gives the
// same board, and the same fingerprint, in every process (ADR-0012). The seed changes the IDs those
// items get, so it is a fixed engine constant; change it only together with every saved journal.
//
// Zones that share an ID (B601): KiCad 5 saved zones with "(tstamp 0)", so several zones of one old board can
// load with the same ID, the null one. KiCad's zone fill breaks a tie between two zones of the same priority
// by their IDs (ZONE::HigherPriority); with equal IDs neither is higher, so two touching zones of different
// nets on one layer each wait for the other's fill and the fill never ends. KiCad also reads the null ID as
// "no item" (BOARD::ResolveItem), and our saved fills find their zones by ID. So, right after the load, each
// zone with the null ID or with an ID an earlier zone (in the board's order) already has gets a new ID from
// the same seeded generator. A board whose zones all have their own ID is not changed at all.
// Only the board's own zones are looked at, not zones inside footprints: KiCad 5 files keep keepout areas
// there at most, and KiCad's fill takes the board's zones. This is a repair at load, before any commit or
// undo record exists, so it does not break "only BoardEditor changes the board". It changes the board's text,
// so the load fingerprint of such a board differs from an older engine's (a journal from before is refused).
// Other kinds of item with the null or a shared ID are not repaired (BACKLOG B612): L1-F3 finds the parts,
// tracks and vias among them at open (kicad::FindSharedIdItems), and the Session then refuses every change.
//
// The engine never writes the user's files:
// - When a BoardLoader is destroyed, the project is unloaded WITHOUT saving.
// - KiCad writes a lock file (~<name>.kicad_pro.lck) next to the project while loading it. We
//   release it at once, so it exists only for a few milliseconds and isn't left behind if the
//   engine is killed. (The engine never saves, so it doesn't need the lock.)
//
// Needs a running HeadlessProgram, which must outlive this object. Only ONE BoardLoader may
// exist at a time: loading a second project makes KiCad free the first one.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <vector>

class BOARD;
class PROJECT;

namespace perfboard::kicad {

// The seed for KiCad's item-ID generator before every load (see the top of this file).
inline constexpr std::uint32_t k_itemIdSeed = 1;

// For tests (M5-T6, B447): one new ID drawn from KiCad's item-ID generator of this thread, as text. Two equal
// draws after the same steps show the steps left the generator where it was.
[[nodiscard]] std::string DrawKicadItemId();

class BoardLoader
{
public:
    // How long each loading step took, measured on a steady clock.
    struct Timings
    {
        double projectLoadMs = 0.0;
        double boardLoadMs = 0.0;
        double libraryLoadMs = 0.0; // M5-T6: the project's footprint libraries
    };

    // Throws core::EngineException: k_NotFound if the board file doesn't exist, k_IoError if it
    // can't be read (e.g. no permission), k_InvalidArgument if it isn't a valid board file.
    explicit BoardLoader(const std::filesystem::path& boardPath);
    ~BoardLoader();

    BoardLoader(const BoardLoader&) = delete;
    BoardLoader& operator=(const BoardLoader&) = delete;
    BoardLoader(BoardLoader&&) = delete;
    BoardLoader& operator=(BoardLoader&&) = delete;

    [[nodiscard]] BOARD& GetBoard() noexcept { return *m_board; }
    [[nodiscard]] const Timings& GetTimingsConst() const noexcept { return m_timings; }
    // B484: whether KiCad read the project file beside the board (false: there is none, or it didn't read,
    // and KiCad's default settings are used).
    [[nodiscard]] bool IsProjectFileRead() const noexcept { return m_isProjectFileRead; }
    // B613: the IDs the load gave zones that had none of their own, or another zone's (see the top of this
    // file), in the board's zone order; empty for a board whose zones all have their own ID.
    [[nodiscard]] const std::vector<std::string>& GetZonesGivenIdsConst() const noexcept
    {
        return m_zonesGivenIds;
    }

private:
    void LoadLibraries(); // the constructor's last step (M5-T6)
    void UnloadProject() noexcept;

    PROJECT* m_project = nullptr; // owned by KiCad's settings manager; we only unload it
    std::unique_ptr<BOARD> m_board;
    Timings m_timings;
    bool m_isProjectFileRead = false;
    std::vector<std::string> m_zonesGivenIds;
};

} // namespace perfboard::kicad
