// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad_sch/NewFolder.hpp"

#include "perfboard/core/EngineException.hpp"

#include <system_error>

namespace perfboard::kicad_sch {

namespace fs = std::filesystem;

bool MakeNewFolder(const fs::path& folder, const std::string& what)
{
    std::error_code error;
    const bool exists = fs::exists(folder, error);
    if (error) {
        throw core::EngineException(core::ErrorCode::k_IoError,
                                    what + ": can't read " + folder.string() + ": " + error.message());
    }
    if (exists) {
        const bool isEmptyFolder = fs::is_directory(folder, error) && fs::is_empty(folder, error);
        if (error || !isEmptyFolder) {
            throw core::EngineException(
                core::ErrorCode::k_Conflict,
                what + ": the folder exists and is not an empty folder: " + folder.string());
        }
        return false;
    }
    if (!fs::create_directories(folder, error) || error) {
        throw core::EngineException(core::ErrorCode::k_IoError, what + ": can't make the folder " +
                                                                    folder.string() + ": " + error.message());
    }
    return true;
}

void RemoveFailedWrite(const fs::path& folder, const bool isFolderMade) noexcept
{
    std::error_code error;
    if (isFolderMade) {
        fs::remove_all(folder, error);
        return;
    }
    for (const fs::directory_entry& entry : fs::directory_iterator(folder, error)) {
        fs::remove_all(entry.path(), error);
    }
}

} // namespace perfboard::kicad_sch
