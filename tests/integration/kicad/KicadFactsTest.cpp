// L1-T10 (B667): what our KiCad says of itself (kicad::ReadKicadFacts): its version by name, from the numbers
// and KiCad's nightly flag only (no `git describe` tail, no build date); the newest board file version it
// reads, newer than every release it writes for; and those releases, BoardDowngrade's own list. The same on
// every call. That the engine's Export writes these versions is the MCP adapter's engine test
// (test_engine_facts_engine.py).

#include "perfboard/kicad/KicadFacts.hpp"

#include "perfboard/kicad/BoardDowngrade.hpp"

#include <gtest/gtest.h>
#include <regex>

namespace {

TEST(KicadFactsTest, KicadSaysItsVersionAndTheFilesItReadsAndWrites)
{
    const perfboard::kicad::KicadFacts facts = perfboard::kicad::ReadKicadFacts();
    EXPECT_TRUE(std::regex_match(facts.versionName, std::regex(R"(KiCad (nightly )?\d+\.\d+\.\d+)")))
        << facts.versionName;
    EXPECT_EQ(facts.exportTargets, perfboard::kicad::ListKicadTargets());
    EXPECT_FALSE(facts.exportTargets.empty());
    for (const perfboard::kicad::KicadTarget& target : facts.exportTargets) {
        EXPECT_LT(target.boardFileVersion, facts.newestBoardFileVersion) << target.name;
    }
    // The pin's (KiCad's SEXPR_BOARD_FILE_VERSION), or a newer pin's.
    EXPECT_GE(facts.newestBoardFileVersion, 20261031);
    EXPECT_EQ(perfboard::kicad::ReadKicadFacts(), facts);
}

} // namespace
