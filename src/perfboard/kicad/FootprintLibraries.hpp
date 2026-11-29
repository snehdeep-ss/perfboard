// FootprintLibraries: the footprint libraries KiCad's library checks compare a board's parts with (M5-T6,
// B1).
//
// KiCad's DRC checks each part against its copy in the footprint library the part names
// (drc_test_provider_library_parity.cpp): `lib_footprint_mismatch` when they differ, `lib_footprint_issues`
// when the library has no such footprint, or when the library can't be used at all (it is in no library
// table, it is disabled, or it isn't loaded). KiCad reads the project's own table (fp-lib-table, next to the
// board) when the project loads (SETTINGS_MANAGER::LoadProject calls LIBRARY_MANAGER::ProjectChanged), but
// loads the libraries in it only when asked. `kicad-cli pcb drc` asks just before its check
// (pcbnew_jobs_handler.cpp, JobExportDrc: AsyncLoad, then BlockUntilLoaded); without that, every library in
// the table reads "not loaded".
//
// The engine reads no global library table (KiCad's official libraries come with M9), only the project's:
// that is `kicad-cli` with an empty config folder. So a part whose library is in no table can't be compared.
// KiCad still reports it as `lib_footprint_issues`; the engine calls it "not checked", never a finding of the
// board.
//
// Internal: includes KiCad headers, so only this library's own .cpp files may include it.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <optional>
#include <string>

class BOARD;
class DRC_ITEM; // NOLINT(readability-identifier-naming): KiCad's class name
class PROJECT;  // NOLINT(readability-identifier-naming): KiCad's class name

namespace perfboard::kicad {

// Loads every enabled library of the project's footprint table, as kicad-cli does before its DRC, and waits
// for them (KiCad loads them on its thread pool). If KiCad's load skipped some library without a word (it
// does when another load holds its lock), it is asked once more. A library that can't be read is left
// unloaded with KiCad's error: KiCad's check then reports its parts. Call it once the project is loaded and
// active, on the thread that loaded it. Never throws for a bad library.
void LoadFootprintLibraries(PROJECT& project);

// Why a library can't be compared with: the library and the reason, in words.
struct UncheckedLibrary
{
    std::string library; // the library's name (KiCad's nickname, as the part's footprint ID gives it)
    // A fixed text, the same on every machine (B449): "not in the project's library table", "disabled in the
    // library table", "can't be read", or "not loaded by the engine (...)" (KiCad's load never reached it:
    // the engine's fault, not the board's)
    std::string reason;
    // For "can't be read": KiCad's own error text, for a person to read. It can name this machine's folders,
    // so no answer compares it and the API doesn't carry it; empty otherwise.
    std::string
        kicadMessage{}; // NOLINT(readability-redundant-member-init): see BoardInspector::ViolationItem
};

// For a `lib_footprint_issues` finding: the part's library and why KiCad couldn't compare the part with it,
// tested as KiCad's check tests it (no table row, then not enabled, then not loaded). Nothing for any other
// finding, and for a part whose library was loaded (then the finding is real: e.g. the library has no such
// footprint). Uses KiCad's item lookup: call it on the board's own thread, after the checks.
[[nodiscard]] std::optional<UncheckedLibrary> FindUncheckedLibrary(const BOARD& board, const DRC_ITEM& item);

} // namespace perfboard::kicad
