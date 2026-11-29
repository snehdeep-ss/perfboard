// Loading real boards (BoardLoader) and fingerprinting them (BoardFingerprint), on the core and edge
// boards of tests/boards/corpus.txt; the SHA-256 beside the fingerprint and the layer list with which layers
// are used (D1-T17d), on ecc83 and One-Air-Max.
//
// License: GPL-3.0-or-later (links KiCad).

#include "TestBoards.hpp"
#include "perfboard/kicad/BoardFingerprint.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/BoardLoader.hpp"

#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

using perfboard::kicad::BoardFingerprint;
using perfboard::kicad::BoardLoader;
using perfboard::kicad::ComputeBoardFingerprint;
using perfboard::test_boards::TestBoard;

class BoardLoadTest : public ::testing::TestWithParam<TestBoard>
{
};

TEST_P(BoardLoadTest, FingerprintIsTheSameTwice)
{
    // Formatting the board can change it (it embeds or removes fonts, BoardFingerprint.hpp): after the
    // first fingerprint, fingerprinting must not change the board any more.
    BoardLoader loaded(GetParam().path);
    const BoardFingerprint first = ComputeBoardFingerprint(loaded.GetBoard());
    const BoardFingerprint second = ComputeBoardFingerprint(loaded.GetBoard());
    EXPECT_GT(first.textBytes, 0);
    EXPECT_EQ(first, second);
    if (GetParam().name == "embeddedfonts") {
        // The font really was embedded (about 550 KB of text instead of a few KB). If this fails, the
        // machine lacks "DejaVu Sans" (package fonts-dejavu-core) and the case tests nothing.
        EXPECT_GT(first.textBytes, 100'000);
    }
}

TEST_P(BoardLoadTest, LoadingAgainGivesTheSameFingerprint)
{
    // Items saved without an ID get a new one at every load; BoardLoader seeds KiCad's ID generator
    // first, so they get the same one (ADR-0012). The embedded-fonts board has 4 such fields.
    const BoardFingerprint first = [] {
        BoardLoader loaded(GetParam().path);
        return ComputeBoardFingerprint(loaded.GetBoard());
    }(); // one board at a time: the first one is unloaded here
    BoardLoader again(GetParam().path);
    EXPECT_EQ(first, ComputeBoardFingerprint(again.GetBoard()));
}

// D1-T17d: the hashes are of one text; "used" means something is drawn on the layer (hidden text left out).
// The used layers below were read from the engine and checked against the board files: ecc83 has 42 shapes on
// F.CrtYd and none on B.CrtYd or B.Fab; One-Air-Max has none on F.CrtYd, 13 on B.CrtYd and 1,158 on B.Fab;
// neither has anything on the adhesive or Eco layers.
TEST(BoardFactsTest, TheHashesShareOneTextAndTheLayerListSaysWhatIsUsed)
{
    const std::vector<std::pair<std::string, std::vector<std::string>>> boards{
        {"ecc83-pp",
         {"top_cu", "bottom_cu", "F.Silkscreen", "F.Mask", "B.Mask", "User.Comments", "Edge.Cuts",
          "F.Courtyard", "F.Fab"}},
        {"One-Air-Max",
         {"F.Cu", "PWR", "GND", "B.Cu", "F.Paste", "B.Paste", "F.Silkscreen", "B.Silkscreen", "F.Mask",
          "B.Mask", "User.Drawings", "User.Comments", "Edge.Cuts", "B.Courtyard", "F.Fab", "B.Fab"}},
    };
    for (const auto& [name, expectedUsed] : boards) {
        SCOPED_TRACE(name);
        BoardLoader loaded(perfboard::test_boards::FindTestBoard(name).path);
        const perfboard::kicad::BoardHashes hashes = perfboard::kicad::ComputeBoardHashes(loaded.GetBoard());
        EXPECT_EQ(hashes.fingerprint, ComputeBoardFingerprint(loaded.GetBoard()));
        EXPECT_EQ(hashes.sha256.size(), 64U);
        EXPECT_EQ(hashes.sha256.find_first_not_of("0123456789abcdef"), std::string::npos);
        std::vector<std::string> used;
        for (const auto& layer : perfboard::kicad::BoardInspector(loaded.GetBoard()).ListLayers()) {
            if (layer.isUsed) {
                used.push_back(layer.name);
            }
        }
        EXPECT_EQ(used, expectedUsed);
    }
}

INSTANTIATE_TEST_SUITE_P(Corpus, BoardLoadTest,
                         ::testing::ValuesIn(perfboard::test_boards::LoadTestBoards({"core", "edge"})),
                         [](const ::testing::TestParamInfo<TestBoard>& board) { return board.param.name; });

} // namespace
