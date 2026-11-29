// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad_sch/EmptyProject.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad_sch/KicadSchText.hpp"
#include "perfboard/kicad_sch/NewFolder.hpp"
#include "perfboard/kicad_sch/SchematicItems.hpp"
#include "perfboard/kicad_sch/SchematicLoader.hpp"

#include <algorithm>
#include <api/sch_api_save.h>
#include <cctype>
#include <ki_exception.h>
#include <kiid.h>
#include <pgm_base.h>
#include <project.h>
#include <sch_screen.h>
#include <sch_sheet.h>
#include <schematic.h>
#include <settings/settings_manager.h>
#include <system_error>

namespace perfboard::kicad_sch {

namespace {

namespace fs = std::filesystem;

[[nodiscard]] bool IsGoodName(const std::string& name)
{
    return !name.empty() && std::ranges::all_of(name, [](const char letter) {
        return std::isalnum(static_cast<unsigned char>(letter)) != 0 || letter == '-' || letter == '_';
    });
}

// The steps of SCH_API_SAVE::SaveSchematicAs (eeschema/api/sch_api_save.cpp) on a schematic made new: the
// root's file names, then KiCad's save of every sheet and of the project file (SaveSchematic,
// UpdateProjectFile).
[[nodiscard]] bool WriteEmptySchematic(PROJECT& project, const fs::path& rootSheet)
{
    SCHEMATIC schematic(&project);
    KIID::SeedGenerator(k_itemIdSeed); // the root sheet's and screen's IDs: the same in every process
    schematic.CreateDefaultScreens();
    items::SetNewPagePaper(*schematic.RootScreen()); // B869: A3, the drawing's page, not a new screen's A4
    schematic.Root().SetFileName(ToWx(rootSheet.filename()));
    schematic.RootScreen()->SetFileName(ToWx(rootSheet));
    bool isSaved = false;
    try {
        isSaved = SCH_API_SAVE::SaveSchematic(schematic, project);
    } catch (...) {
        schematic.SetProject(nullptr);
        throw;
    }
    schematic.SetProject(nullptr); // as KiCad's loader does before it drops a schematic
    return isSaved;
}

} // namespace

fs::path MakeEmptyProject(const fs::path& folder, const std::string& name)
{
    PB_ASSERT_ALWAYS(!SchematicLoader::IsAnyOpen(), "MakeEmptyProject needs no open SchematicLoader");
    if (!IsGoodName(name)) {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    "a project name is letters, digits, '-' and '_': '" + name + "'");
    }
    const fs::path absolute = fs::absolute(folder).lexically_normal();
    const fs::path rootSheet = absolute / (name + ".kicad_sch");
    const fs::path projectFile = absolute / (name + ".kicad_pro");
    const bool isFolderMade = MakeNewFolder(absolute, "can't make a new project");

    SETTINGS_MANAGER& settings = Pgm().GetSettingsManager();
    // No file there yet: KiCad makes the project in memory with its default settings.
    static_cast<void>(settings.LoadProject(ToWx(projectFile), /* aSetActive */ true));
    settings.ReleaseProjectLocks();
    PROJECT* project = settings.GetProject(ToWx(projectFile));
    PB_ASSERT_ALWAYS(project != nullptr, "KiCad made no project for a new schematic");

    bool isWritten = false;
    std::string problem;
    try {
        isWritten = WriteEmptySchematic(*project, rootSheet);
    } catch (const IO_ERROR& error) {
        problem = ErrorText(error);
    } catch (...) { // anything else: the project is unloaded and the folder taken back all the same
        static_cast<void>(settings.UnloadProject(project, /* aSave */ false));
        RemoveFailedWrite(absolute, isFolderMade);
        throw;
    }
    static_cast<void>(settings.UnloadProject(project, /* aSave */ false));
    // KiCad's save also writes the local settings (.kicad_prl: view state, no design data); a project of ours
    // holds the sheets and the project file only, as a saved copy does (SchematicSaver.hpp).
    std::error_code removeError;
    fs::remove(absolute / (name + ".kicad_prl"), removeError);

    if (!isWritten || !fs::is_regular_file(rootSheet) || !fs::is_regular_file(projectFile)) {
        RemoveFailedWrite(absolute, isFolderMade);
        throw core::EngineException(core::ErrorCode::k_IoError, "KiCad could not write a new project into " +
                                                                    absolute.string() +
                                                                    (problem.empty() ? "" : ": " + problem));
    }
    return rootSheet;
}

} // namespace perfboard::kicad_sch
