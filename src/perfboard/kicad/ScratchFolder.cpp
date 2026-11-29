// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/ScratchFolder.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/HeadlessProgram.hpp" // EngineDataFolder

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstdint>
#include <fstream>
#include <sstream>
#include <system_error>
#include <unistd.h>

namespace perfboard::kicad {

namespace {

// Removes the folders of engine processes that ended without cleaning up (killed: no destructor ran). A
// folder whose process still runs, or whose name is no process ID, stays; a reused process ID only keeps an
// old folder.
// (An engine in another PID namespace sharing this HOME would look dead: the engine doesn't run that way.)
void RemoveDeadProcessFolders(const std::filesystem::path& kindFolder)
{
    std::error_code error;
    for (auto entry = std::filesystem::directory_iterator(kindFolder, error);
         !error && entry != std::filesystem::directory_iterator(); entry.increment(error)) {
        const std::string name = entry->path().filename().string();
        if (name.empty() || name.find_first_not_of("0123456789") != std::string::npos || name.size() > 9) {
            continue;
        }
        const auto pid = static_cast<pid_t>(std::stol(name));
        if (pid != getpid() && kill(pid, 0) != 0 && errno == ESRCH) {
            std::error_code removeError; // a folder we can't remove stays; the loop goes on
            std::filesystem::remove_all(entry->path(), removeError);
        }
    }
}

} // namespace

ScratchFolder::ScratchFolder(const std::string& kind)
{
    static std::atomic<std::uint64_t> s_count{0};
    RemoveDeadProcessFolders(EngineDataFolder() / kind);
    m_path = ProcessFolder(kind) / std::to_string(++s_count);
    // A folder left behind by an earlier process with the same ID goes first.
    std::error_code error;
    std::filesystem::remove_all(m_path, error);
    if (!std::filesystem::create_directories(m_path, error) || error) {
        throw core::EngineException(core::ErrorCode::k_IoError, "can't make the scratch folder " +
                                                                    m_path.string() + ": " + error.message());
    }
}

ScratchFolder::~ScratchFolder()
{
    // A folder we can't delete is left behind, never thrown about from here. remove() only removes an empty
    // folder, so the process's and the kind's folders go only once nothing else is in them.
    std::error_code error;
    std::filesystem::remove_all(m_path, error);
    std::filesystem::remove(m_path.parent_path(), error);
    std::filesystem::remove(m_path.parent_path().parent_path(), error);
}

std::filesystem::path ScratchFolder::WriteFile(const std::filesystem::path& name,
                                               const std::string& text) const
{
    const std::filesystem::path path = m_path / name;
    std::ofstream out(path, std::ios::binary | std::ios::trunc);
    out << text;
    if (!out) {
        throw core::EngineException(core::ErrorCode::k_IoError,
                                    "can't write the scratch file " + path.string());
    }
    return path;
}

std::string ScratchFolder::ReadFile(const std::filesystem::path& name) const
{
    const std::filesystem::path path = m_path / name;
    const std::ifstream in(path, std::ios::binary);
    if (!in.is_open()) {
        throw core::EngineException(core::ErrorCode::k_IoError,
                                    "can't read the scratch file " + path.string());
    }
    std::ostringstream bytes;
    bytes << in.rdbuf();
    return bytes.str();
}

std::filesystem::path ScratchFolder::ProcessFolder(const std::string& kind)
{
    return EngineDataFolder() / kind / std::to_string(getpid());
}

} // namespace perfboard::kicad
