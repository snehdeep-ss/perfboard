// M5-T6 (B1): KiCad's library checks against the project's own footprint table, as `kicad-cli pcb drc` runs
// them with an empty config. ecc83 keeps all 15 of its parts in its project's library ("Footprints"), and
// kicad-cli finds none different. Copies of its folder: one library footprint changed and one taken away give
// one real finding of each kind; no library table, the library switched off in it, or its folder missing
// leave every part "not checked", with the reason, never counted. And (B447) a DRC there moves its thread's
// ID generator.
//
// License: GPL-3.0-or-later (links KiCad).

#include "TestBoards.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/BoardLoader.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

using perfboard::kicad::BoardInspector;
using perfboard::kicad::BoardLoader;

constexpr std::int64_t k_ecc83Parts = 15;

std::filesystem::path Ecc83()
{
    return perfboard::test_boards::FindTestBoard("ecc83-pp").path;
}

// A copy of ecc83's board, project, library table and library in a fresh folder, removed again at the end.
class Ecc83Copy
{
public:
    explicit Ecc83Copy(const std::string& name)
        : m_folder(std::filesystem::temp_directory_path() /
                   ("perfboard-library-checks-" + std::to_string(getpid()) + "-" + name))
    {
        const std::filesystem::path from = Ecc83().parent_path();
        std::filesystem::remove_all(m_folder);
        std::filesystem::create_directories(m_folder);
        for (const char* file : {"ecc83-pp.kicad_pcb", "ecc83-pp.kicad_pro", "fp-lib-table"}) {
            std::filesystem::copy_file(from / file, m_folder / file);
        }
        std::filesystem::copy(from / "footprints.pretty", m_folder / "footprints.pretty",
                              std::filesystem::copy_options::recursive);
    }
    ~Ecc83Copy()
    {
        std::error_code ignored; // a folder left in the temp folder is no failure of the test
        std::filesystem::remove_all(m_folder, ignored);
    }
    Ecc83Copy(const Ecc83Copy&) = delete;
    Ecc83Copy& operator=(const Ecc83Copy&) = delete;
    Ecc83Copy(Ecc83Copy&&) = delete;
    Ecc83Copy& operator=(Ecc83Copy&&) = delete;

    [[nodiscard]] std::filesystem::path Board() const { return m_folder / "ecc83-pp.kicad_pcb"; }
    void Remove(const std::filesystem::path& file) const
    {
        ASSERT_TRUE(std::filesystem::remove(m_folder / file));
    }
    // Writes `file` again with its first `from` changed to `to`.
    void Change(const std::filesystem::path& file, const std::string& from, const std::string& to) const
    {
        std::string text;
        {
            const std::ifstream in(m_folder / file);
            std::stringstream read;
            read << in.rdbuf();
            text = read.str();
        }
        const std::size_t at = text.find(from);
        ASSERT_NE(at, std::string::npos) << from << " in " << file;
        text.replace(at, from.size(), to);
        std::ofstream out(m_folder / file, std::ios::trunc);
        out << text;
        out.flush();
        ASSERT_TRUE(out.good()) << file;
    }

private:
    std::filesystem::path m_folder;
};

BoardInspector::DrcResult Drc(const std::filesystem::path& board)
{
    BoardLoader loaded(board);
    BoardInspector::DrcResult drc = BoardInspector(loaded.GetBoard()).RunFullDrc();
    EXPECT_TRUE(drc.failure.empty()) << drc.failure;
    return drc;
}

std::vector<const BoardInspector::DrcViolation*> LibraryFindings(const BoardInspector::DrcResult& drc)
{
    std::vector<const BoardInspector::DrcViolation*> found;
    for (const BoardInspector::DrcViolation& violation : drc.violations) {
        if (violation.type.starts_with("lib_footprint_")) {
            found.push_back(&violation);
        }
    }
    return found;
}

TEST(LibraryChecksTest, EveryEcc83PartMatchesItsProjectLibrary)
{
    const BoardInspector::DrcResult drc = Drc(Ecc83());
    EXPECT_TRUE(LibraryFindings(drc).empty()); // kicad-cli with an empty config: none either
    EXPECT_TRUE(drc.librariesNotChecked.empty());
}

TEST(LibraryChecksTest, AChangedAndAMissingLibraryFootprintAreRealFindings)
{
    const Ecc83Copy copy("changed");
    // U1's footprint: one pad's hole made smaller in the library.
    copy.Change("footprints.pretty/Valve_ECC-83-1.kicad_mod", "(drill 1.02)", "(drill 0.8)");
    // C1's footprint taken out of the library.
    copy.Remove("footprints.pretty/CP_Radial_D10.0mm_P5.00mm.kicad_mod");

    const BoardInspector::DrcResult drc = Drc(copy.Board());
    const std::vector<const BoardInspector::DrcViolation*> found = LibraryFindings(drc);
    ASSERT_EQ(found.size(), 2U);
    for (const BoardInspector::DrcViolation* violation : found) {
        ASSERT_EQ(violation->items.size(), 1U);
        EXPECT_TRUE(violation->uncheckedLibrary.empty()) << violation->message;
        const std::string& refdes = violation->items.front().refdes;
        if (violation->type == "lib_footprint_mismatch") {
            EXPECT_EQ(refdes, "U1");
        } else {
            EXPECT_EQ(violation->type, "lib_footprint_issues");
            EXPECT_EQ(refdes, "C1");
            EXPECT_EQ(violation->message,
                      "Footprint 'CP_Radial_D10.0mm_P5.00mm' not found in library 'Footprints'");
        }
    }
    EXPECT_EQ(drc.countByType.at("lib_footprint_mismatch"), 1);
    EXPECT_EQ(drc.countByType.at("lib_footprint_issues"), 1);
    EXPECT_TRUE(drc.librariesNotChecked.empty());
}

TEST(LibraryChecksTest, PartsWhoseLibraryIsInNoTableAreNotCheckedNotCounted)
{
    const BoardInspector::DrcResult checked = Drc(Ecc83());
    BoardInspector::DrcResult drc;
    {
        const Ecc83Copy copy("no-table");
        copy.Remove("fp-lib-table");
        drc = Drc(copy.Board());
    }
    const std::vector<const BoardInspector::DrcViolation*> found = LibraryFindings(drc);
    EXPECT_EQ(static_cast<std::int64_t>(found.size()), k_ecc83Parts); // KiCad reports each part, as kicad-cli
    for (const BoardInspector::DrcViolation* violation : found) {
        EXPECT_EQ(violation->uncheckedLibrary, "Footprints") << violation->message;
    }
    ASSERT_EQ(drc.librariesNotChecked.size(), 1U);
    EXPECT_EQ(drc.librariesNotChecked.front(),
              (BoardInspector::LibraryNotChecked{.library = "Footprints",
                                                 .reason = "not in the project's library table",
                                                 .parts = k_ecc83Parts}));
    // Not findings: the counts are those of the board with its table.
    EXPECT_EQ(drc.countByType, checked.countByType);
    EXPECT_EQ(drc.errors, checked.errors);
    EXPECT_EQ(drc.warnings, checked.warnings);

    // The next project's libraries are read again: the original board, opened after the copy, is checked in
    // full.
    const BoardInspector::DrcResult again = Drc(Ecc83());
    EXPECT_TRUE(again.librariesNotChecked.empty());
    EXPECT_TRUE(LibraryFindings(again).empty());
}

// The library in the table but switched off there: every part not checked, with that reason.
TEST(LibraryChecksTest, PartsOfADisabledLibraryAreNotChecked)
{
    BoardInspector::DrcResult drc;
    {
        const Ecc83Copy copy("disabled");
        copy.Change("fp-lib-table", "(descr \"\"))", "(descr \"\")(disabled))");
        drc = Drc(copy.Board());
    }
    ASSERT_EQ(drc.librariesNotChecked.size(), 1U);
    EXPECT_EQ(drc.librariesNotChecked.front(),
              (BoardInspector::LibraryNotChecked{.library = "Footprints",
                                                 .reason = "disabled in the library table",
                                                 .parts = k_ecc83Parts}));
    EXPECT_FALSE(drc.countByType.contains("lib_footprint_issues"));
}

// The library in the table, enabled, but its folder isn't there: every part not checked. The reason is a
// fixed text with no path of this machine in it (B449); KiCad's own error, which names the folder, is kept
// apart.
TEST(LibraryChecksTest, PartsOfALibraryThatCantBeReadAreNotChecked)
{
    BoardInspector::DrcResult drc;
    {
        const Ecc83Copy copy("no-folder");
        copy.Change("fp-lib-table", "footprints.pretty", "no-such-folder.pretty");
        drc = Drc(copy.Board());
    }
    ASSERT_EQ(drc.librariesNotChecked.size(), 1U);
    const BoardInspector::LibraryNotChecked& library = drc.librariesNotChecked.front();
    EXPECT_EQ(library.library, "Footprints");
    EXPECT_EQ(library.parts, k_ecc83Parts);
    EXPECT_EQ(library.reason, "can't be read");
    EXPECT_NE(library.kicadMessage.find("no-such-folder.pretty"), std::string::npos) << library.kicadMessage;
    EXPECT_FALSE(drc.countByType.contains("lib_footprint_issues"));
}

// B447: KiCad's library check clones each library footprint on the thread that runs the DRC, and a clone
// draws new IDs there. So a DRC on ecc83 (all 15 parts compared) moves this thread's ID generator; without
// the DRC, two loads leave it at the same place. SessionDrcReplayTest checks that this changes no journal.
TEST(LibraryChecksTest, ADrcMovesTheIdGeneratorOfItsThread)
{
    const auto idAfterLoad = [](const bool shouldRunDrc) {
        BoardLoader loaded(Ecc83());
        if (shouldRunDrc) {
            EXPECT_TRUE(BoardInspector(loaded.GetBoard()).RunFullDrc().failure.empty());
        }
        return perfboard::kicad::DrawKicadItemId();
    };
    const std::string plain = idAfterLoad(false);
    EXPECT_EQ(idAfterLoad(false), plain);
    EXPECT_NE(idAfterLoad(true), plain);
}

} // namespace
