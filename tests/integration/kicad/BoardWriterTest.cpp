// BoardWriter (D1-T17): a saved copy loads back as the same board (the same model; saved again, the same
// lines: KiCad's load reverses the tracks' order, so not the same fingerprint) with the same rules (its
// project, its custom rules file, the same DRC by type); the writer never writes over a file or takes another
// extension, and a copy goes only inside its root.
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/BoardWriter.hpp"

#include "TestBoards.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/ModelBuilder.hpp"
#include "perfboard/model/Digest.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <gtest/gtest.h>
#include <map>
#include <sstream>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

using perfboard::core::EngineException;
using perfboard::core::ErrorCode;
using perfboard::kicad::BoardLoader;
using perfboard::kicad::SaveBoardCopy;

// A fresh folder for this test's files, removed at the end.
class BoardWriterTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        m_folder =
            std::filesystem::temp_directory_path() / ("perfboard-writer-test-" + std::to_string(::getpid()));
        std::filesystem::remove_all(m_folder);
        std::filesystem::create_directories(m_folder);
    }
    void TearDown() override { std::filesystem::remove_all(m_folder); }
    [[nodiscard]] const std::filesystem::path& GetFolderConst() const { return m_folder; }

private:
    std::filesystem::path m_folder;
};

std::string ReadAll(const std::filesystem::path& file)
{
    const std::ifstream in(file);
    std::stringstream text;
    text << in.rdbuf();
    return text.str();
}

// A file's lines in sorted order: the same items in any order give the same lines.
std::vector<std::string> SortedLines(const std::filesystem::path& file)
{
    std::ifstream in(file);
    std::vector<std::string> lines;
    for (std::string line; std::getline(in, line);) {
        lines.push_back(line);
    }
    std::ranges::sort(lines);
    return lines;
}

ErrorCode CodeOf(const std::function<void()>& call)
{
    try {
        call();
    } catch (const EngineException& error) {
        return error.GetCode();
    }
    return ErrorCode::k_Ok;
}

TEST_F(BoardWriterTest, ACopyLoadsBackAsTheSameBoard)
{
    const std::filesystem::path& folder = GetFolderConst();
    const std::filesystem::path copy = folder / "ecc83-copy.kicad_pcb";
    std::uint64_t digest = 0;
    {
        BoardLoader loaded(perfboard::test_boards::FindTestBoard("ecc83-pp").path);
        digest = perfboard::model::Digest(perfboard::kicad::BuildModel(loaded.GetBoard()).model);
        SaveBoardCopy(loaded.GetBoard(), copy);
        EXPECT_TRUE(std::filesystem::exists(folder / "ecc83-copy.kicad_pro")); // the rules come along
        // Never over a file: the board, or its project alone; nothing is written then.
        EXPECT_EQ(CodeOf([&] { SaveBoardCopy(loaded.GetBoard(), copy); }), ErrorCode::k_Conflict);
        std::filesystem::rename(copy, folder / "moved.kicad_pcb");
        EXPECT_EQ(CodeOf([&] { SaveBoardCopy(loaded.GetBoard(), copy); }), ErrorCode::k_Conflict);
        EXPECT_FALSE(std::filesystem::exists(copy));
        std::filesystem::rename(folder / "moved.kicad_pcb", copy);
        EXPECT_EQ(CodeOf([&] { SaveBoardCopy(loaded.GetBoard(), folder / "board.txt"); }),
                  ErrorCode::k_InvalidArgument);
    }
    BoardLoader again(copy);
    EXPECT_EQ(perfboard::model::Digest(perfboard::kicad::BuildModel(again.GetBoard()).model), digest);
    const std::filesystem::path second = folder / "second.kicad_pcb";
    SaveBoardCopy(again.GetBoard(), second);
    EXPECT_EQ(SortedLines(second), SortedLines(copy)); // nothing lost or added on the way
}

// The rules come along: a board of KiCad's own tests with a custom rules file (clearances by courtyard) gives
// the same DRC, type by type, as its copy, and the rules file is copied as it is.
TEST_F(BoardWriterTest, ACopyKeepsTheBoardsRules)
{
    const std::filesystem::path board =
        std::filesystem::path(PERFBOARD_REPO_ROOT) / "third_party/kicad/qa/data/pcbnew/issue16182.kicad_pcb";
    const std::filesystem::path copy = GetFolderConst() / "rules-copy.kicad_pcb";
    std::map<std::string, std::int64_t> before;
    {
        BoardLoader loaded(board);
        before = perfboard::kicad::BoardInspector(loaded.GetBoard()).RunFullDrc().countByType;
        SaveBoardCopy(loaded.GetBoard(), copy);
    }
    EXPECT_EQ(ReadAll(GetFolderConst() / "rules-copy.kicad_dru"),
              ReadAll(board.parent_path() / "issue16182.kicad_dru"));
    BoardLoader again(copy);
    EXPECT_EQ(perfboard::kicad::BoardInspector(again.GetBoard()).RunFullDrc().countByType, before);
    EXPECT_FALSE(before.empty());
}

// Where a copy may go: inside the root and new; the absolute path comes back.
TEST_F(BoardWriterTest, ACopyGoesOnlyInsideItsRootAndNeverOverAFile)
{
    const std::filesystem::path& folder = GetFolderConst();
    EXPECT_EQ(perfboard::kicad::CheckCopyPlace(folder / "sub" / ".." / "new.kicad_pcb", folder),
              folder / "new.kicad_pcb");
    EXPECT_EQ(CodeOf([&] {
                  static_cast<void>(perfboard::kicad::CheckCopyPlace("/tmp/elsewhere.kicad_pcb", folder));
              }),
              ErrorCode::k_InvalidArgument);
    EXPECT_EQ(CodeOf([&] { static_cast<void>(perfboard::kicad::CheckCopyPlace(folder, folder)); }),
              ErrorCode::k_InvalidArgument); // the root itself is not a file inside it
    EXPECT_EQ(
        CodeOf([&] { static_cast<void>(perfboard::kicad::CheckCopyPlace(folder / "x.kicad_pcb", {})); }),
        ErrorCode::k_InvalidArgument);
    std::ofstream(folder / "taken.kicad_pcb") << "x";
    EXPECT_EQ(CodeOf([&] {
                  static_cast<void>(perfboard::kicad::CheckCopyPlace(folder / "taken.kicad_pcb", folder));
              }),
              ErrorCode::k_Conflict);
}

} // namespace
