// ScratchFolder: a fresh numbered folder for scratch files under the engine's own data folder,
// EngineDataFolder()/<kind>/<process ID>/<n>, never next to a user's board. It is deleted when it goes out of
// scope (also on a failure), and so are the process's folder and the kind's folder once they are empty.
// Making one also removes the folders of engine processes of that kind that died without cleaning up. The
// picture renderer, the routing import, the route step, the export (D1-T17d) and the downgrade for an older
// KiCad (L1-T3) each use one.
//
// No KiCad here; internal to the kicad library (EngineDataFolder lives in it).
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <filesystem>
#include <string>

namespace perfboard::kicad {

class ScratchFolder
{
public:
    // `kind` names the folder's use ("render", "routing", "route-jobs", "export", "downgrade"). Throws
    // core::EngineException k_IoError if the folder can't be made.
    explicit ScratchFolder(const std::string& kind);
    ~ScratchFolder();
    ScratchFolder(const ScratchFolder&) = delete;
    ScratchFolder& operator=(const ScratchFolder&) = delete;
    ScratchFolder(ScratchFolder&&) = delete;
    ScratchFolder& operator=(ScratchFolder&&) = delete;

    [[nodiscard]] const std::filesystem::path& GetPathConst() const { return m_path; }

    // Writes `text` as the file `name` in this folder and returns its path. Throws core::EngineException
    // k_IoError if it can't.
    [[nodiscard]] std::filesystem::path WriteFile(const std::filesystem::path& name,
                                                  const std::string& text) const;
    // The bytes of the file `name` in this folder (D1-T17d: an export read back). Throws
    // core::EngineException k_IoError if it can't be read.
    [[nodiscard]] std::string ReadFile(const std::filesystem::path& name) const;

    // This process's folder for `kind`, EngineDataFolder()/<kind>/<process ID>: empty or gone once every
    // ScratchFolder of that kind has ended.
    [[nodiscard]] static std::filesystem::path ProcessFolder(const std::string& kind);

private:
    std::filesystem::path m_path;
};

} // namespace perfboard::kicad
