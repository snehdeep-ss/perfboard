// BoardDowngrade (L1-T3): a board for an older KiCad through KiCad's own downgrade. A board with nothing
// newer than the target is written in the target's format, with its project, and loads back as the same
// board, the same bytes every time; a board KiCad must approximate on is refused unless the loss is accepted,
// and then every loss is listed; a board the target can't hold is refused with KiCad's report; an unknown
// target is the caller's mistake.
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/BoardDowngrade.hpp"

#include "TestBoards.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/BoardWriter.hpp"
#include "perfboard/kicad/ModelBuilder.hpp"
#include "perfboard/model/Digest.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

namespace {

using perfboard::core::EngineException;
using perfboard::core::ErrorCode;
using perfboard::kicad::BoardLoader;
using perfboard::kicad::Downgrade;
using perfboard::kicad::DowngradeChange;
using perfboard::kicad::DowngradeChangeKind;
using perfboard::kicad::DowngradeOutcome;
using perfboard::kicad::ExportedFile;

std::filesystem::path KicadQaBoard(const std::string& name)
{
    return std::filesystem::path(PERFBOARD_REPO_ROOT) / "third_party/kicad/qa/data/pcbnew" / name;
}

// The board at `board` for `target`, through a load and an export as the Session does it.
Downgrade DowngradeOf(const std::filesystem::path& board, const std::string& target,
                      const bool shouldAcceptLoss = false)
{
    BoardLoader loaded(board);
    const std::string name = board.stem().string();
    return perfboard::kicad::DowngradeBoardFiles(perfboard::kicad::ExportBoardFiles(loaded.GetBoard(), name),
                                                 name, {target, shouldAcceptLoss});
}

std::vector<std::string> Names(const std::vector<ExportedFile>& files)
{
    std::vector<std::string> names;
    names.reserve(files.size());
    for (const ExportedFile& file : files) {
        names.push_back(file.name);
    }
    return names;
}

bool Has(const std::vector<std::string>& names, const std::string& name)
{
    return std::ranges::find(names, name) != names.end();
}

bool HasChange(const Downgrade& downgrade, const DowngradeChangeKind kind, const std::string& feature)
{
    return std::ranges::any_of(downgrade.changes, [&](const DowngradeChange& change) {
        return change.kind == kind && change.feature == feature && change.count > 0;
    });
}

// A fresh folder for this test's files, removed at the end.
class BoardDowngradeTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        m_folder = std::filesystem::temp_directory_path() /
                   ("perfboard-downgrade-test-" + std::to_string(::getpid()));
        std::filesystem::remove_all(m_folder);
        std::filesystem::create_directories(m_folder);
    }
    void TearDown() override { std::filesystem::remove_all(m_folder); }
    [[nodiscard]] const std::filesystem::path& GetFolderConst() const { return m_folder; }

private:
    std::filesystem::path m_folder;
};

// ecc83 is a KiCad 9 board (file 20241229): written back for KiCad 9.0 with nothing changed, its project
// beside it, the same bytes twice, and loaded again it is the same board.
TEST_F(BoardDowngradeTest, AKicad9BoardGoesBackAsAKicad9FileThatLoadsAsTheSameBoard)
{
    const std::filesystem::path board = perfboard::test_boards::FindTestBoard("ecc83-pp").path;
    std::uint64_t digest = 0;
    {
        BoardLoader loaded(board);
        digest = perfboard::model::Digest(perfboard::kicad::BuildModel(loaded.GetBoard()).model);
    }
    const Downgrade downgrade = DowngradeOf(board, "9.0");
    EXPECT_EQ(downgrade.outcome, DowngradeOutcome::k_Written) << downgrade.reason;
    EXPECT_EQ(downgrade.target, (perfboard::kicad::KicadTarget{"KiCad 9.0", "9.0", 20241229}));
    EXPECT_TRUE(downgrade.changes.empty());
    EXPECT_TRUE(downgrade.reason.empty());
    const std::vector<std::string> names = Names(downgrade.files);
    ASSERT_TRUE(Has(names, "ecc83-pp.kicad_pcb"));
    EXPECT_TRUE(Has(names, "ecc83-pp.kicad_pro"));  // the rules come along
    EXPECT_FALSE(Has(names, "ecc83-pp.kicad_prl")); // view settings stay behind, as in KiCad
    for (const ExportedFile& file : downgrade.files) {
        if (file.name.ends_with(".kicad_pcb")) {
            EXPECT_NE(file.bytes.find("(version 20241229)"), std::string::npos);
        }
        std::ofstream(GetFolderConst() / file.name, std::ios::binary) << file.bytes;
    }
    EXPECT_EQ(DowngradeOf(board, "KiCad 9.0").files, downgrade.files); // the same bytes every time
    BoardLoader again(GetFolderConst() / "ecc83-pp.kicad_pcb");
    EXPECT_EQ(perfboard::model::Digest(perfboard::kicad::BuildModel(again.GetBoard()).model), digest);
}

// KiCad's own test board with barcodes (a KiCad 10 file): KiCad 9 has none, so they would become plain
// polygons. Refused for 9.0 unless the loss is accepted; for 10.0 nothing changes.
TEST_F(BoardDowngradeTest, ALossyBoardIsRefusedUnlessTheLossIsAccepted)
{
    const std::filesystem::path board = KicadQaBoard("issue24525/issue24525.kicad_pcb");
    const Downgrade refused = DowngradeOf(board, "9.0");
    EXPECT_EQ(refused.outcome, DowngradeOutcome::k_RefusedLoss);
    EXPECT_TRUE(HasChange(refused, DowngradeChangeKind::k_Approximate, "Barcodes"));
    EXPECT_TRUE(refused.files.empty());
    EXPECT_FALSE(refused.reason.empty());

    const Downgrade accepted = DowngradeOf(board, "9.0", true);
    EXPECT_EQ(accepted.outcome, DowngradeOutcome::k_Written) << accepted.reason;
    EXPECT_EQ(accepted.changes, refused.changes); // every loss listed
    EXPECT_TRUE(Has(Names(accepted.files), "issue24525.kicad_pcb"));

    const Downgrade kicad10 = DowngradeOf(board, "10.0");
    EXPECT_EQ(kicad10.outcome, DowngradeOutcome::k_Written) << kicad10.reason;
    EXPECT_FALSE(HasChange(kicad10, DowngradeChangeKind::k_Approximate, "Barcodes"));
}

// KiCad's own test board with a backdrill: KiCad 9 can't represent one, so nothing is written for it, also
// with the loss accepted; KiCad 10 can.
TEST_F(BoardDowngradeTest, ABoardTheTargetCantHoldIsRefusedWithKicadsReport)
{
    const std::filesystem::path board = KicadQaBoard("odbpp/pad_backdrill.kicad_pcb");
    const Downgrade refused = DowngradeOf(board, "9.0", true);
    EXPECT_EQ(refused.outcome, DowngradeOutcome::k_RefusedBlocked);
    EXPECT_TRUE(HasChange(refused, DowngradeChangeKind::k_Block, "Backdrill / tertiary drill"));
    EXPECT_TRUE(refused.files.empty());
    EXPECT_FALSE(refused.reason.empty());
    EXPECT_EQ(DowngradeOf(board, "10.0").outcome, DowngradeOutcome::k_Written);
}

// B487: KiCad's loader gives each of One-Air-Max's 410 vias (a KiCad 9 file) via protection "off", and
// KiCad's report would call that a loss. KiCad 9.0 has no via protection, so the board goes back with nothing
// dropped, the vias named in a note, and loads again as the same board. KiCad 10.0 has the feature: nothing
// is cleared.
TEST_F(BoardDowngradeTest, AKicad9BoardWithItsOwnViasGoesBackWithNothingDropped)
{
    const std::filesystem::path board = perfboard::test_boards::FindTestBoard("One-Air-Max").path;
    std::uint64_t digest = 0;
    {
        BoardLoader loaded(board);
        digest = perfboard::model::Digest(perfboard::kicad::BuildModel(loaded.GetBoard()).model);
    }
    const Downgrade downgrade = DowngradeOf(board, "9.0");
    ASSERT_EQ(downgrade.outcome, DowngradeOutcome::k_Written) << downgrade.reason;
    EXPECT_TRUE(downgrade.changes.empty());
    ASSERT_EQ(downgrade.notes.size(), 1U);
    EXPECT_NE(downgrade.notes.front().find(" 410 vias had it switched off"), std::string::npos)
        << downgrade.notes.front();
    for (const ExportedFile& file : downgrade.files) {
        std::ofstream(GetFolderConst() / file.name, std::ios::binary) << file.bytes;
    }
    {
        BoardLoader again(GetFolderConst() / "One-Air-Max.kicad_pcb");
        EXPECT_EQ(perfboard::model::Digest(perfboard::kicad::BuildModel(again.GetBoard()).model), digest);
    }

    // The judgement changes only the yes/no gate, never the file: written with the loss accepted (KiCad's
    // force, as `kicad-cli pcb downgrade --force`), the files are the same, byte for byte.
    EXPECT_EQ(DowngradeOf(board, "9.0", true).files, downgrade.files);

    const Downgrade kicad10 = DowngradeOf(board, "10.0");
    EXPECT_EQ(kicad10.outcome, DowngradeOutcome::k_Written) << kicad10.reason;
    EXPECT_TRUE(kicad10.notes.empty());
}

// One-Air-Max's newest-format files, with the first "(filling no)" after `after` (a line start in the board
// file) made "(filling yes)".
std::vector<ExportedFile> OneAirMaxFillingOn(const std::string& after)
{
    std::vector<ExportedFile> files;
    {
        BoardLoader loaded(perfboard::test_boards::FindTestBoard("One-Air-Max").path);
        files = perfboard::kicad::ExportBoardFiles(loaded.GetBoard(), "One-Air-Max");
    }
    const auto boardFile =
        std::ranges::find(files, std::string("One-Air-Max.kicad_pcb"), &ExportedFile::name);
    EXPECT_NE(boardFile, files.end());
    if (boardFile == files.end()) {
        return files;
    }
    const std::size_t from = boardFile->bytes.find(after);
    const std::size_t filling = boardFile->bytes.find("(filling no)", from);
    EXPECT_NE(from, std::string::npos);
    EXPECT_NE(filling, std::string::npos);
    if (from != std::string::npos && filling != std::string::npos) {
        boardFile->bytes.replace(filling, std::string_view("(filling no)").size(), "(filling yes)");
    }
    return files;
}

// B487, exactly: one via of One-Air-Max given filling "on" is a real loss for KiCad 9.0, counted once; the
// 409 vias still "off" are not.
TEST_F(BoardDowngradeTest, AViaWithProtectionOnIsStillALossForKicad9)
{
    const std::vector<ExportedFile> files = OneAirMaxFillingOn("\n\t(via");
    const Downgrade refused = perfboard::kicad::DowngradeBoardFiles(files, "One-Air-Max", {"9.0", false});
    EXPECT_EQ(refused.outcome, DowngradeOutcome::k_RefusedLoss);
    ASSERT_EQ(refused.changes.size(), 1U);
    EXPECT_EQ(refused.changes.front().kind, DowngradeChangeKind::k_LeaveOut);
    EXPECT_EQ(refused.changes.front().feature, "Via protection");
    EXPECT_EQ(refused.changes.front().count, 1);
    ASSERT_EQ(refused.notes.size(), 1U);
    EXPECT_NE(refused.notes.front().find(" 409 vias had it switched off"), std::string::npos);
}

// The board's own default (its setup's filling "on") is a real loss for KiCad 9.0 too, though every via is
// "off".
TEST_F(BoardDowngradeTest, ProtectionOnInTheBoardsSetupIsStillALossForKicad9)
{
    const std::vector<ExportedFile> files = OneAirMaxFillingOn("\n\t(setup");
    const Downgrade refused = perfboard::kicad::DowngradeBoardFiles(files, "One-Air-Max", {"9.0", false});
    EXPECT_EQ(refused.outcome, DowngradeOutcome::k_RefusedLoss);
    EXPECT_TRUE(HasChange(refused, DowngradeChangeKind::k_LeaveOut, "Via protection"));
    ASSERT_EQ(refused.notes.size(), 1U);
    EXPECT_NE(refused.notes.front().find(" 410 vias had it switched off"), std::string::npos);
}

TEST_F(BoardDowngradeTest, OnlyTheTargetsKicadKnowsByNameOrId)
{
    const std::vector<perfboard::kicad::KicadTarget> targets = perfboard::kicad::ListKicadTargets();
    ASSERT_EQ(targets.size(), 2U);
    EXPECT_EQ(targets.front(), (perfboard::kicad::KicadTarget{"KiCad 10.0", "10.0", 20260206}));
    EXPECT_EQ(perfboard::kicad::FindKicadTarget("kicad 9.0"), targets.back());
    EXPECT_EQ(perfboard::kicad::FindKicadTarget("9.0"), targets.back());
    EXPECT_FALSE(perfboard::kicad::FindKicadTarget("8.0").has_value());
    EXPECT_EQ(perfboard::kicad::KicadTargetNames(), "'KiCad 10.0' ('10.0'), 'KiCad 9.0' ('9.0')");
    const std::vector<ExportedFile> files{{"x.kicad_pcb", "(kicad_pcb)"}};
    try {
        static_cast<void>(perfboard::kicad::DowngradeBoardFiles(files, "x", {"8.0", false}));
        FAIL() << "an unknown target was taken";
    } catch (const EngineException& error) {
        EXPECT_EQ(error.GetCode(), ErrorCode::k_InvalidArgument);
        EXPECT_NE(std::string(error.what()).find("'KiCad 9.0' ('9.0')"), std::string::npos);
    }
}

} // namespace
