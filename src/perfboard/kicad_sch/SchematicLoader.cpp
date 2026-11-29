// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad_sch/SchematicLoader.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad_sch/KicadSchText.hpp"

#include <eeschema_helpers.h>
#include <fstream>
#include <ki_exception.h>
#include <kiid.h>
#include <pgm_base.h>
#include <project.h>
#include <reporter.h>
#include <sch_io/sch_io.h>
#include <sch_io/sch_io_mgr.h>
#include <sch_sheet.h>
#include <schematic.h>
#include <settings/settings_manager.h>
#include <string>
#include <wildcards_and_files_ext.h>
#include <wx/filename.h>

namespace perfboard::kicad_sch {

namespace {

// True while a SchematicLoader exists (see the header: only one at a time).
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): process-wide by nature.
bool s_isLoaded = false;

// Why KiCad's loader gave no schematic. The loader reports some reasons (a sub-sheet given as the root), but
// it swallows a parse error whole (eeschema_helpers.cpp: `catch( ... )`). So the root file is parsed once
// more, alone, only to get KiCad's own message, with the file and line. Runs only after a failed load.
std::string ParseErrorOf(const wxString& rootSheet, PROJECT& project)
{
    SCHEMATIC scratch(&project);
    std::string reason;
    try {
        scratch.CreateDefaultScreens();
        const IO_RELEASER<SCH_IO> plugin(SCH_IO_MGR::FindPlugin(SCH_IO_MGR::SCH_KICAD));
        const std::unique_ptr<SCH_SHEET> sheet(plugin->LoadSchematicFile(rootSheet, &scratch));
    } catch (const IO_ERROR& error) {
        reason = ErrorText(error);
    }
    scratch.SetProject(nullptr); // as KiCad's loader does before it drops a schematic
    return reason;
}

} // namespace

SchematicLoader::SchematicLoader(const std::filesystem::path& rootSheet)
    : m_rootSheet(std::filesystem::absolute(rootSheet).lexically_normal())
{
    PB_ASSERT_ALWAYS(!s_isLoaded, "only one SchematicLoader may exist at a time");

    if (!std::filesystem::is_regular_file(m_rootSheet)) {
        throw core::EngineException(core::ErrorCode::k_NotFound,
                                    "schematic not found: " + rootSheet.string());
    }
    if (m_rootSheet.extension() != ".kicad_sch") {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    "not a KiCad schematic (.kicad_sch): " + rootSheet.string());
    }
    if (!std::ifstream(m_rootSheet)) {
        throw core::EngineException(core::ErrorCode::k_IoError,
                                    "can't read schematic: " + rootSheet.string());
    }

    const wxString rootFile = ToWx(m_rootSheet);
    wxFileName projectFile(rootFile);
    projectFile.SetExt(FILEEXT::ProjectFileExtension);
    SETTINGS_MANAGER& settings = Pgm().GetSettingsManager();

    s_isLoaded = true; // from here on, every failure path goes through UnloadProject()
    SCHEMATIC* loaded = nullptr;
    WX_STRING_REPORTER reporter;
    try {
        KIID::SeedGenerator(k_itemIdSeed); // same IDs for items saved without one (see the header)
        // As kicad-cli with no project open: make the project active, no forced default project, no project
        // given, build connectivity, report root problems.
        loaded = EESCHEMA_HELPERS::LoadSchematic(
            rootFile, /* aSetActive */ true, /* aForceDefaultProject */ false,
            /* aProject */ nullptr, /* aCalculateConnectivity */ true, &reporter);
    } catch (const IO_ERROR& error) {
        settings.ReleaseProjectLocks();
        m_project = settings.GetProject(projectFile.GetFullPath());
        UnloadProject();
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    "not a valid schematic: " + rootSheet.string() + ": " + ErrorText(error));
    } catch (...) {
        settings.ReleaseProjectLocks();
        m_project = settings.GetProject(projectFile.GetFullPath());
        UnloadProject();
        throw;
    }
    settings.ReleaseProjectLocks(); // remove the lock file now (see the header)
    // Null when there is no .kicad_pro: KiCad then used its default project, which is not ours to unload.
    m_project = settings.GetProject(projectFile.GetFullPath());
    m_schematic.reset(loaded);
    m_loadMessages = ToText(reporter.GetMessages());

    if (!m_schematic) {
        std::string reason = m_loadMessages;
        if (reason.empty()) {
            reason = ParseErrorOf(rootFile, m_project != nullptr ? *m_project : settings.Prj());
        }
        UnloadProject();
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    "not a valid schematic: " + rootSheet.string() + ": " +
                                        (reason.empty() ? std::string("KiCad could not load it") : reason));
    }
}

SchematicLoader::~SchematicLoader()
{
    if (m_schematic) {
        m_schematic->SetProject(nullptr); // as EESCHEMA_JOBS_HANDLER::ClearCachedSchematic
        m_schematic.reset();              // the schematic goes before its project
    }
    UnloadProject();
}

bool SchematicLoader::IsAnyOpen() noexcept
{
    return s_isLoaded;
}

PROJECT& SchematicLoader::GetProject() noexcept
{
    return m_schematic->Project();
}

// noexcept on purpose: if KiCad throws while unloading, the process stops (std::terminate). Don't "fix" that
// with an empty catch: the settings manager would be left in a broken state.
void SchematicLoader::UnloadProject() noexcept
{
    if (m_project != nullptr) {
        static_cast<void>(Pgm().GetSettingsManager().UnloadProject(m_project, /* aSave */ false));
        m_project = nullptr;
    }
    s_isLoaded = false;
}

} // namespace perfboard::kicad_sch
