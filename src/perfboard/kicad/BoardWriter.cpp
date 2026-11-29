// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/BoardWriter.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/KicadErrorText.hpp"
#include "perfboard/kicad/OwnKicadThread.hpp"
#include "perfboard/kicad/ScratchFolder.hpp"

#include <algorithm>
#include <array>
#include <board.h>
#include <ki_exception.h>
#include <pcb_io/pcb_io.h>
#include <pcb_io/pcb_io_mgr.h>
#include <pgm_base.h>
#include <project.h>
#include <settings/settings_manager.h>
#include <string>
#include <system_error>
#include <wildcards_and_files_ext.h>

namespace perfboard::kicad {

namespace {

std::filesystem::path WithExtension(std::filesystem::path path, const std::string& extension)
{
    return path.replace_extension("." + extension);
}

} // namespace

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the copy, then the folder it must be in, as named
std::filesystem::path CheckCopyPlace(const std::filesystem::path& target, const std::filesystem::path& root)
{
    const std::filesystem::path place = std::filesystem::weakly_canonical(std::filesystem::absolute(target));
    const std::filesystem::path inside = root.empty() ? root : std::filesystem::weakly_canonical(root);
    const auto [rootEnd, placeAt] = std::ranges::mismatch(inside, place);
    if (inside.empty() || rootEnd != inside.end() || placeAt == place.end()) {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    "a copy goes only under " + inside.string() + ", not " + target.string());
    }
    std::error_code error;
    if (std::filesystem::exists(place, error) || error) {
        throw core::EngineException(core::ErrorCode::k_Conflict,
                                    "won't write over " + target.string() + ": save to a new name");
    }
    return place;
}

void SaveBoardCopy(BOARD& board, const std::filesystem::path& target)
{
    const std::filesystem::path boardFile = std::filesystem::absolute(target);
    if (boardFile.extension() != "." + FILEEXT::KiCadPcbFileExtension) {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    "a saved board must end in .kicad_pcb: " + target.string());
    }
    const std::filesystem::path projectFile = WithExtension(boardFile, FILEEXT::ProjectFileExtension);
    const std::filesystem::path localFile =
        WithExtension(boardFile, FILEEXT::ProjectLocalSettingsFileExtension);
    const std::filesystem::path rulesFile = WithExtension(boardFile, FILEEXT::DesignRulesFileExtension);
    for (const std::filesystem::path& file : std::array{boardFile, projectFile, localFile, rulesFile}) {
        std::error_code error;
        if (std::filesystem::exists(file, error) || error) {
            throw core::EngineException(core::ErrorCode::k_Conflict,
                                        "won't write over " + file.string() + ": save to a new name");
        }
    }

    // As KiCad's own save: the nets' classes and the board's text variables brought up to date first.
    board.SynchronizeNetsAndNetClasses(/* aResetTrackAndViaSizes */ false);
    board.SynchronizeProperties();
    try {
        const IO_RELEASER<PCB_IO> writer(PCB_IO_MGR::FindPlugin(PCB_IO_MGR::KICAD_SEXP));
        writer->SaveBoard(wxString::FromUTF8(boardFile.string()), board, nullptr);
    } catch (const IO_ERROR& error) {
        throw core::EngineException(core::ErrorCode::k_IoError,
                                    "can't write " + boardFile.string() + ": " + KicadErrorText(error));
    }
    if (!Pgm().GetSettingsManager().SaveProjectCopy(wxString::FromUTF8(projectFile.string()),
                                                    board.GetProject())) {
        throw core::EngineException(core::ErrorCode::k_IoError, "can't write " + projectFile.string());
    }
    const std::filesystem::path rules(board.GetDesignRulesPath().ToStdString(wxConvUTF8));
    std::error_code error;
    if (!rules.empty() && std::filesystem::exists(rules, error)) {
        std::filesystem::copy_file(rules, rulesFile, error);
        if (error) {
            throw core::EngineException(core::ErrorCode::k_IoError,
                                        "can't write " + rulesFile.string() + ": " + error.message());
        }
    }
}

std::vector<ExportedFile> ExportBoardFiles(BOARD& board, const std::string& name)
{
    std::vector<ExportedFile> files;
    // L1-T3: the save draws KiCad IDs; on a thread of its own the board thread's next ID stays as it was.
    RunOnOwnKicadThread([&] {
        const ScratchFolder folder("export");
        SaveBoardCopy(board, folder.GetPathConst() / (name + "." + FILEEXT::KiCadPcbFileExtension));
        for (const std::filesystem::directory_entry& entry :
             std::filesystem::directory_iterator(folder.GetPathConst())) {
            if (entry.is_regular_file()) {
                const std::string fileName = entry.path().filename().string();
                files.push_back({fileName, folder.ReadFile(fileName)});
            }
        }
    });
    std::ranges::sort(files, {}, &ExportedFile::name);
    return files;
}

} // namespace perfboard::kicad
