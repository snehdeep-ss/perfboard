#include "DemoProject.hpp"

#include <algorithm>
#include <atomic>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <system_error>
#include <unistd.h>

namespace perfboard::test_schematics {

namespace {

namespace fs = std::filesystem;

fs::path NewScratchFolder()
{
    // NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): a counter for unique names.
    static std::atomic<int> s_count{0};
    const fs::path folder =
        fs::temp_directory_path() /
        ("perfboard-kicad-sch-test-" + std::to_string(getpid()) + "-" + std::to_string(s_count++));
    fs::remove_all(folder);
    fs::create_directories(folder);
    return folder;
}

// Only what the tests need: the schematic's own files and its library tables (and the boards, which one test
// offers the loader as a wrong kind of file). Never a KiCad lock file or anything else that comes and goes:
// the board's integration tests open the same demo boards in place, and KiCad makes and removes files beside
// them while this copy walks the folder.
bool IsCopied(const fs::path& file)
{
    const std::string name = file.filename().string();
    const std::string extension = file.extension().string();
    return name == "sym-lib-table" || name == "fp-lib-table" || extension == ".kicad_sch" ||
           extension == ".kicad_pro" || extension == ".kicad_sym" || extension == ".kicad_pcb";
}

} // namespace

DemoProject::DemoProject(const std::string_view demoFolder) : m_scratch(NewScratchFolder())
{
    const fs::path source = fs::path(PERFBOARD_REPO_ROOT) / "third_party/kicad/demos" / demoFolder;
    if (!fs::is_directory(source)) {
        throw std::runtime_error("no demo folder " + source.string());
    }
    m_folder = m_scratch / source.filename();
    fs::create_directories(m_folder);
    std::error_code error;
    for (fs::recursive_directory_iterator entry(source, error), end; !error && entry != end;
         entry.increment(error)) {
        std::error_code kindError;
        if (!entry->is_regular_file(kindError) || !IsCopied(entry->path())) {
            continue; // a folder, a file the tests don't need, or one that just vanished
        }
        const fs::path target = m_folder / fs::relative(entry->path(), source);
        fs::create_directories(target.parent_path());
        std::error_code copyError;
        fs::copy_file(entry->path(), target, copyError);
        if (copyError && copyError != std::errc::no_such_file_or_directory) {
            throw std::runtime_error("can't copy " + entry->path().string() + ": " + copyError.message());
        }
    }
    if (error) {
        throw std::runtime_error("can't read the demo folder " + source.string() + ": " + error.message());
    }
}

DemoProject::~DemoProject()
{
    std::error_code error;
    fs::remove_all(m_scratch, error);
}

std::string ReadFile(const fs::path& file)
{
    const std::ifstream in(file, std::ios::binary);
    if (!in) {
        throw std::runtime_error("can't read " + file.string());
    }
    std::ostringstream bytes;
    bytes << in.rdbuf();
    return bytes.str();
}

std::map<std::string, std::string> ReadFolder(const fs::path& folder)
{
    std::map<std::string, std::string> files;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(folder)) {
        if (entry.is_regular_file()) {
            files[fs::relative(entry.path(), folder).generic_string()] = ReadFile(entry.path());
        }
    }
    return files;
}

std::vector<std::string> ChangedFiles(const std::map<std::string, std::string>& before,
                                      const fs::path& folder)
{
    const std::map<std::string, std::string> after = ReadFolder(folder);
    std::vector<std::string> changed;
    for (const auto& [name, bytes] : before) {
        const auto found = after.find(name);
        if (found == after.end() || found->second != bytes) {
            changed.push_back(name);
        }
    }
    for (const auto& [name, bytes] : after) {
        if (!before.contains(name)) {
            changed.push_back(name);
        }
    }
    std::ranges::sort(changed);
    return changed;
}

std::vector<std::string> LockFilesIn(const fs::path& folder)
{
    std::vector<std::string> locks;
    for (const fs::directory_entry& entry : fs::recursive_directory_iterator(folder)) {
        if (entry.path().filename().string().ends_with(".lck")) {
            locks.push_back(fs::relative(entry.path(), folder).generic_string());
        }
    }
    return locks;
}

} // namespace perfboard::test_schematics
