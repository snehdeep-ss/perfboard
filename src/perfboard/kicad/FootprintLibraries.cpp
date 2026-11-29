// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/FootprintLibraries.hpp"

#include "perfboard/kicad/KicadIds.hpp"
#include "perfboard/kicad/KicadThreads.hpp"

#include <board.h>
#include <board_item.h>
#include <drc/drc_item.h>
#include <footprint.h>
#include <footprint_library_adapter.h>
#include <kiid.h>
#include <lib_id.h>
#include <libraries/library_table.h>
#if defined(__GLIBC__)
#include <malloc.h>
#endif
#include <optional>
#include <project.h>
#include <project_pcb.h>
#include <string>
#include <vector>
#include <wx/string.h>

namespace perfboard::kicad {

namespace {

// The enabled libraries of the table that are neither loaded nor marked with a load error: those KiCad's load
// never reached. Empty after a load that ran.
std::vector<wxString> NotReached(FOOTPRINT_LIBRARY_ADAPTER& adapter)
{
    std::vector<wxString> missed;
    for (const LIBRARY_TABLE_ROW* row : adapter.Rows()) {
        if (!row->Disabled() && !adapter.IsLibraryLoaded(row->Nickname()) &&
            !adapter.LibraryError(row->Nickname()).has_value()) {
            missed.push_back(row->Nickname());
        }
    }
    return missed;
}

// Why a library in the table, enabled, isn't loaded, as a fixed reason, and KiCad's own error text when it
// kept one (B449: that text can name this machine's folders, so it stays out of the reason).
UncheckedLibrary LoadFailure(const FOOTPRINT_LIBRARY_ADAPTER& adapter, const wxString& library)
{
    const std::optional<LIBRARY_ERROR> error = adapter.LibraryError(library);
    if (!error.has_value()) {
        return {.library = ToText(library),
                .reason = "not loaded by the engine (KiCad's load never reached it)"};
    }
    return {.library = ToText(library), .reason = "can't be read", .kicadMessage = ToText(error->message)};
}

} // namespace

void LoadFootprintLibraries(PROJECT& project)
{
    FOOTPRINT_LIBRARY_ADAPTER* adapter = PROJECT_PCB::FootprintLibAdapter(&project);
    if (adapter == nullptr) { // KiCad's own check failed (it asserts and returns null): nothing to load
        return;
    }
    SizeKicadThreadPool(ThreadUse::k_All); // M5-T7a: a scoped DRC may have left the pool at its own size
    adapter->AsyncLoad();
    adapter->BlockUntilLoaded();
    // KiCad's AsyncLoad returns at once, saying nothing, when another load holds its lock or an earlier
    // load's jobs are still listed (library_manager.cpp, AsyncLoad and asyncLoadLocked). Then some libraries
    // were never tried: try once more, after the earlier jobs are done. A library still not tried after that
    // is named by FindUncheckedLibrary as the engine's fault, never as "can't be read".
    if (!NotReached(*adapter).empty()) {
        adapter->AsyncLoad();
        adapter->BlockUntilLoaded();
    }
#if defined(__GLIBC__)
    // KiCad parses each library on one of its pool threads and keeps it until the next project replaces it,
    // so a library's memory is made and freed on whichever pool thread got the job. glibc keeps freed memory
    // in that thread's own heap ("arena"), and over many opens every pool thread's heap holds an old copy:
    // measured on the build machine (16 cores), 50 opens and closes of cm5 grew by 85-96 MB, but by 1.6-2.0
    // MB with one heap (MALLOC_ARENA_MAX=1). Handing the free pages of every heap back to the system after
    // each load brings it back to main's range (12.9, 24.8 and 21.0 MB in three runs; BACKLOG B444).
    static_cast<void>(malloc_trim(0));
#endif
}

std::optional<UncheckedLibrary> FindUncheckedLibrary(const BOARD& board, const DRC_ITEM& item)
{
    if (item.GetErrorCode() != DRCE_LIB_FOOTPRINT_ISSUES || board.GetProject() == nullptr) {
        return std::nullopt;
    }
    const BOARD_ITEM* found = board.ResolveItem(item.GetMainItemID(), /* aAllowNullptrReturn */ true);
    if (found == nullptr || found->Type() != PCB_FOOTPRINT_T) { // KiCad names the part itself
        return std::nullopt;
    }
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): type checked as KiCad does (§9.1).
    const wxString library = static_cast<const FOOTPRINT*>(found)->GetFPID().GetLibNickname().wx_str();
    FOOTPRINT_LIBRARY_ADAPTER* adapter = PROJECT_PCB::FootprintLibAdapter(board.GetProject());
    if (adapter == nullptr) {
        return std::nullopt;
    }
    // The same three tests, in the same order, as KiCad's check (drc_test_provider_library_parity.cpp, Run).
    const std::optional<LIBRARY_TABLE_ROW*> row = adapter->GetRow(library);
    if (!row.has_value()) {
        return UncheckedLibrary{.library = ToText(library), .reason = "not in the project's library table"};
    }
    if (!adapter->HasLibrary(library, /* aCheckEnabled */ true)) { // disabled, or its load failed
        return (*row)->Disabled()
                   ? UncheckedLibrary{.library = ToText(library), .reason = "disabled in the library table"}
                   : LoadFailure(*adapter, library);
    }
    if (!adapter->IsLibraryLoaded(library)) {
        return LoadFailure(*adapter, library);
    }
    return std::nullopt; // the library was there: the finding is about the part (e.g. no such footprint)
}

} // namespace perfboard::kicad
