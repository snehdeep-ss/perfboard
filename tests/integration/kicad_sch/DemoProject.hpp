// DemoProject: a copy of one of KiCad's demo folders (third_party/kicad/demos/) in a fresh temporary folder,
// so a test never touches the demos themselves; deleted when it goes out of scope. And small helpers to read
// a folder's files, for "the source is untouched" and "the same bytes" checks.
//
// No KiCad here.

#pragma once

#include <filesystem>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::test_schematics {

class DemoProject
{
public:
    // Copies what the tests need of third_party/kicad/demos/<demoFolder> into a new temporary folder: the
    // .kicad_sch, .kicad_pro, .kicad_sym and .kicad_pcb files and the library tables, at any depth (an
    // allow-list, M8b-T7's review). Never a KiCad lock file (~<name>.kicad_pro.lck: one left in the tree by a
    // crashed KiCad, or made for a moment by a board test that opens the same demo in place, would make the
    // copy look locked or vanish while it is copied); a file that vanishes while the folder is walked is
    // skipped. Throws std::runtime_error if the demo is missing or a copy fails.
    explicit DemoProject(std::string_view demoFolder);
    ~DemoProject();
    DemoProject(const DemoProject&) = delete;
    DemoProject& operator=(const DemoProject&) = delete;
    DemoProject(DemoProject&&) = delete;
    DemoProject& operator=(DemoProject&&) = delete;

    // The copy of the demo's folder.
    [[nodiscard]] const std::filesystem::path& GetFolderConst() const { return m_folder; }
    // A path beside the copy (not inside it) for a test's own output, e.g. a saved copy; not made.
    [[nodiscard]] std::filesystem::path Beside(std::string_view name) const { return m_scratch / name; }

private:
    std::filesystem::path m_scratch; // the temporary folder, holding the copy and the test's output
    std::filesystem::path m_folder;
};

// Every regular file under `folder`, by its path relative to it ('/' between folders), with its bytes.
[[nodiscard]] std::map<std::string, std::string> ReadFolder(const std::filesystem::path& folder);

// The files of `folder` whose bytes differ from `before` (an earlier ReadFolder of it), or that only one side
// has, sorted: empty if nothing changed.
[[nodiscard]] std::vector<std::string> ChangedFiles(const std::map<std::string, std::string>& before,
                                                    const std::filesystem::path& folder);

// The bytes of one file. Throws std::runtime_error if it can't be read.
[[nodiscard]] std::string ReadFile(const std::filesystem::path& file);

// KiCad's lock files (names ending in ".lck") under `folder`, relative to it.
[[nodiscard]] std::vector<std::string> LockFilesIn(const std::filesystem::path& folder);

} // namespace perfboard::test_schematics
