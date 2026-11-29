// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad_sch/SchematicSaver.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad_sch/KicadSchText.hpp"
#include "perfboard/kicad_sch/NewFolder.hpp"

#include <algorithm>
#include <api/sch_api_save.h>
#include <base_screen.h>
#include <exception>
#include <pgm_base.h>
#include <project.h>
#include <project/project_file.h>
#include <sch_file_versions.h>
#include <sch_screen.h>
#include <sch_sheet.h>
#include <sch_sheet_path.h>
#include <schematic.h>
#include <schematic_settings.h>
#include <settings/settings_manager.h>
#include <system_error>
#include <utility>
#include <wildcards_and_files_ext.h>
#include <wx/filename.h>

namespace perfboard::kicad_sch {

namespace {

namespace fs = std::filesystem;

// One sheet file to write: KiCad's sheet and screen, and its path relative to the project's folder.
struct SheetFile
{
    SCH_SHEET* sheet = nullptr;
    SCH_SCREEN* screen = nullptr;
    fs::path relative;
};

constexpr const char* k_saveWhat = "can't save a copy";

[[nodiscard]] core::EngineException SaveError(const core::ErrorCode code, const std::string& message)
{
    return {code, std::string(k_saveWhat) + ": " + message};
}

// A path with every link and "." or ".." resolved as far as it exists; a path that can't be resolved (no
// permission to read a folder on the way) is refused with a clear message rather than compared wrongly.
[[nodiscard]] fs::path Resolved(const fs::path& path)
{
    std::error_code error;
    fs::path resolved = fs::weakly_canonical(path, error);
    if (error) {
        throw SaveError(core::ErrorCode::k_IoError,
                        "can't resolve " + path.string() + ": " + error.message());
    }
    return resolved;
}

// Checks the new folder (see the header) and makes it. Returns whether it was made here (else it existed,
// empty).
[[nodiscard]] bool MakeCopyFolder(const fs::path& folder, const fs::path& projectFolder)
{
    if (Resolved(folder) == Resolved(projectFolder)) {
        throw SaveError(core::ErrorCode::k_InvalidArgument,
                        "the copy never goes into the project's own folder: " + folder.string());
    }
    return MakeNewFolder(folder, k_saveWhat);
}

// Every sheet file of the hierarchy (each screen once), with its path relative to the project's folder, in
// KiCad's screen order. Sets each screen's virtual page number as KiCad's own save does
// (SCH_API_SAVE::SaveSchematic). Refuses a sheet outside the project's folder before anything is written.
std::vector<SheetFile> ListSheetFiles(SCHEMATIC& schematic, const fs::path& projectFolder)
{
    const fs::path base = Resolved(projectFolder);
    SCH_SCREENS screens(schematic.Root());
    screens.BuildClientSheetPathList();
    std::vector<SheetFile> files;
    for (unsigned int i = 0; i < screens.GetCount(); ++i) {
        SCH_SCREEN* screen = screens.GetScreen(i);
        SCH_SHEET* sheet = screens.GetSheet(i);
        if (screen == nullptr || sheet == nullptr || sheet->IsVirtualRootSheet() ||
            screen->GetFileName().IsEmpty()) {
            continue;
        }
        const fs::path file = Resolved(fs::path(ToText(screen->GetFileName())));
        fs::path relative = file.lexically_relative(base);
        if (relative.empty() || *relative.begin() == "..") {
            throw SaveError(core::ErrorCode::k_InvalidArgument, "the sheet " + file.string() +
                                                                    " lies outside the project's folder " +
                                                                    base.string());
        }
        screen->SetVirtualPageNumber(screen->GetClientSheetPaths().size() == 1 ? 1 : 0);
        files.push_back({.sheet = sheet, .screen = screen, .relative = std::move(relative)});
    }
    if (files.empty()) {
        throw SaveError(core::ErrorCode::k_InvalidArgument, "the schematic has no sheet file");
    }
    return files;
}

// KiCad's SCH_API_SAVE::UpdateProjectFile (eeschema/api/sch_api_save.cpp:83-168) without its last line, which
// saves the .kicad_pro over the source's. The project is brought up to date in memory only; WriteProjectFile
// then writes a copy into the new folder.
void UpdateProjectInMemory(SCHEMATIC& schematic, PROJECT& project)
{
    SCH_SCREEN* rootScreen = schematic.RootScreen();
    if (rootScreen == nullptr) {
        return;
    }
    PROJECT_FILE& projectFile = project.GetProjectFile();
    schematic.RecordERCExclusions();
    projectFile.m_SchematicSettings->m_SchDrawingSheetFileName = BASE_SCREEN::m_DrawingSheetFileName;
    projectFile.m_IP2581Bom.schRevision = rootScreen->GetTitleBlock().GetRevision();

    const std::vector<SCH_SHEET*>& topLevelSheets = schematic.GetTopLevelSheets();
    if (!topLevelSheets.empty()) {
        std::vector<TOP_LEVEL_SHEET_INFO>& projectSheets = projectFile.GetTopLevelSheets();
        projectSheets.clear();
        const wxString projectPath = project.GetProjectPath();
        for (SCH_SHEET* sheet : topLevelSheets) {
            TOP_LEVEL_SHEET_INFO info;
            info.uuid = sheet->m_Uuid;
            info.name = sheet->GetName();
            wxFileName sheetFile(sheet->GetScreen() != nullptr ? sheet->GetScreen()->GetFileName()
                                                               : wxString());
            if (sheetFile.IsAbsolute()) {
                sheetFile.MakeRelativeTo(projectPath);
            }
            info.filename = sheetFile.GetFullPath();
            projectSheets.push_back(std::move(info));
        }
    }

    std::vector<FILE_INFO_PAIR>& sheets = projectFile.GetSheets();
    sheets.clear();
    if (!schematic.HasHierarchy()) {
        schematic.RefreshHierarchy();
    }
    for (const SCH_SHEET_PATH& sheetPath : schematic.Hierarchy()) {
        SCH_SHEET* sheet = sheetPath.Last();
        if (sheet != nullptr && !sheet->IsVirtualRootSheet()) {
            sheets.emplace_back(sheet->m_Uuid, sheet->GetName());
        }
    }
}

// The project file into the new folder, through KiCad's settings manager (SETTINGS_MANAGER::SaveProjectCopy).
// The folder is new, so KiCad's "nothing changed and the file exists, skip it" (json_settings.cpp:505-510)
// can't happen; the file is checked anyway. SaveProjectCopy also writes the project's local settings
// (.kicad_prl: the editors' view state, no design data) "best effort", and whether it writes them depends on
// what the load found, so a copy of a copy would differ by that file alone (seen on the demos). It is taken
// out again: a copy holds the sheets and the project file only.
void WriteProjectFile(SCHEMATIC& schematic, PROJECT& project, const fs::path& target)
{
    UpdateProjectInMemory(schematic, project);
    static_cast<void>(Pgm().GetSettingsManager().SaveProjectCopy(ToWx(target), &project));
    if (!fs::is_regular_file(target)) {
        throw SaveError(core::ErrorCode::k_IoError,
                        "KiCad did not write the project file " + target.string());
    }
    fs::path localSettings = target;
    localSettings.replace_extension(".kicad_prl");
    std::error_code error;
    fs::remove(localSettings, error);
    if (error) {
        throw SaveError(core::ErrorCode::k_IoError, "can't take out the local settings " +
                                                        localSettings.string() + ": " + error.message());
    }
}

std::vector<std::string> ListFiles(const fs::path& folder)
{
    std::vector<std::string> files;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(folder)) {
        if (entry.is_regular_file()) {
            files.push_back(fs::relative(entry.path(), folder).generic_string());
        }
    }
    std::ranges::sort(files);
    return files;
}

std::vector<OlderSheet> ListOlderSheets(const std::vector<SheetFile>& sheetFiles)
{
    std::vector<OlderSheet> older;
    for (const SheetFile& file : sheetFiles) {
        // 0: the sheet was not read from a file but made in this session (a new sheet starts at 0; the loader
        // reads only KiCad's s-expression files, whose parser always records their version), so it is ours.
        const int version = file.screen->GetFileFormatVersionAtLoad();
        if (version > 0 && version < SEXPR_SCHEMATIC_FILE_VERSION) {
            older.push_back({.file = file.relative.generic_string(), .fileVersion = version});
        }
    }
    std::ranges::sort(older, {}, &OlderSheet::file);
    return older;
}

// Writes the sheets and the project file into `folder` (checked and made already). The sheet's own folder is
// made here: KiCad's writer makes only the last folder level (SaveSheetToFile's wxMkdir), so a sheet two
// folders down would fail. A project with no .kicad_pro gets none: KiCad then holds its default project,
// shared by every later load, and the save must not change it (so its ERC exclusions are not recorded
// either).
void WriteCopy(SchematicLoader& loader, const std::vector<SheetFile>& sheetFiles, const fs::path& folder)
{
    SCHEMATIC& schematic = loader.GetSchematic();
    for (const SheetFile& file : sheetFiles) {
        const fs::path target = folder / file.relative;
        if (fs::exists(target)) { // two screens with one file: never write over a file
            throw SaveError(core::ErrorCode::k_Conflict, "two sheets would be written to " + target.string());
        }
        std::error_code error;
        fs::create_directories(target.parent_path(), error);
        if (error) {
            throw SaveError(core::ErrorCode::k_IoError, "can't make the folder " +
                                                            target.parent_path().string() + ": " +
                                                            error.message());
        }
        if (!SCH_API_SAVE::SaveSheetToFile(file.sheet, schematic, ToWx(target))) {
            throw SaveError(core::ErrorCode::k_IoError, "KiCad could not write " + target.string());
        }
    }
    if (loader.HasProjectFile()) {
        const fs::path projectFile =
            folder / loader.GetRootSheetConst().filename().replace_extension(".kicad_pro");
        WriteProjectFile(schematic, loader.GetProject(), projectFile);
    }
}

} // namespace

SavedCopy SaveSchematicCopy(SchematicLoader& loader, const std::filesystem::path& newFolder)
{
    const fs::path folder = fs::absolute(newFolder).lexically_normal();
    const fs::path projectFolder = loader.GetProjectFolder();
    // Every check that needs no writing comes first, so a refusal leaves nothing behind.
    const std::vector<SheetFile> sheetFiles = ListSheetFiles(loader.GetSchematic(), projectFolder);
    const bool isFolderMade = MakeCopyFolder(folder, projectFolder);
    try {
        WriteCopy(loader, sheetFiles, folder);
    } catch (const core::EngineException&) {
        RemoveFailedWrite(folder, isFolderMade);
        throw;
    } catch (const IO_ERROR& error) {
        RemoveFailedWrite(folder, isFolderMade);
        throw SaveError(core::ErrorCode::k_IoError, ErrorText(error));
    } catch (const std::exception& error) {
        RemoveFailedWrite(folder, isFolderMade);
        throw SaveError(core::ErrorCode::k_IoError, error.what());
    }

    SavedCopy saved;
    saved.folder = folder;
    saved.rootSheet = folder / loader.GetRootSheetConst().filename();
    saved.files = ListFiles(folder);
    saved.ourFileVersion = SEXPR_SCHEMATIC_FILE_VERSION;
    saved.olderSheets = ListOlderSheets(sheetFiles);
    return saved;
}

} // namespace perfboard::kicad_sch
