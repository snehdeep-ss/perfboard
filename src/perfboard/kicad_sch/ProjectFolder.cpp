// License: GPL-3.0-or-later (part of the schematic worker, which links KiCad).

#include "perfboard/kicad_sch/ProjectFolder.hpp"

#include "perfboard/core/EngineException.hpp"

#include <cstdlib>
#include <string>
#include <system_error>
#include <vector>

namespace perfboard::kicad_sch {

TemporaryFolder::TemporaryFolder()
{
    std::string pattern =
        (std::filesystem::temp_directory_path() / "perfboard-schematic-new-XXXXXX").string();
    if (mkdtemp(pattern.data()) == nullptr) {
        throw core::EngineException(core::ErrorCode::k_IoError,
                                    "can't make a temporary folder for a new project");
    }
    m_folder = pattern;
}

TemporaryFolder::~TemporaryFolder()
{
    std::error_code error;
    std::filesystem::remove_all(m_folder, error);
}

std::filesystem::path ProjectRootIn(const std::filesystem::path& folder)
{
    std::vector<std::filesystem::path> projects;
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator(folder, error)) {
        if (entry.path().extension() == ".kicad_pro") {
            projects.push_back(entry.path());
        }
    }
    if (error || projects.size() != 1) {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    "not a folder with one KiCad project (.kicad_pro): " + folder.string());
    }
    return std::filesystem::path(projects.front()).replace_extension(".kicad_sch");
}

} // namespace perfboard::kicad_sch
