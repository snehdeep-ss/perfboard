// ProjectFolder: the folders the worker works in (M8b-T6): a temporary folder, removed when it goes (a
// session's scratch folder), and the root sheet of the one project in a folder. No KiCad here.
//
// License: GPL-3.0-or-later (part of the schematic worker, which links KiCad).

#pragma once

#include <filesystem>

namespace perfboard::kicad_sch {

// A new folder of this process under the system's temporary folder, removed (with everything in it) when the
// object goes. Throws core::EngineException (k_IoError) if it can't be made.
class TemporaryFolder
{
public:
    TemporaryFolder();
    ~TemporaryFolder();
    TemporaryFolder(const TemporaryFolder&) = delete;
    TemporaryFolder& operator=(const TemporaryFolder&) = delete;
    TemporaryFolder(TemporaryFolder&&) = delete;
    TemporaryFolder& operator=(TemporaryFolder&&) = delete;

    [[nodiscard]] const std::filesystem::path& GetPathConst() const noexcept { return m_folder; }

private:
    std::filesystem::path m_folder;
};

// The root sheet of the one project in `folder`: the .kicad_sch named like its .kicad_pro. Throws
// core::EngineException (k_InvalidArgument) unless the folder holds exactly one .kicad_pro.
[[nodiscard]] std::filesystem::path ProjectRootIn(const std::filesystem::path& folder);

} // namespace perfboard::kicad_sch
