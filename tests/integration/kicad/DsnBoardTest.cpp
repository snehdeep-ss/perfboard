// DsnBoard (D1-T14, BACKLOG B105/B106) on One-Air-Max and multichannel, with a tiny DSN text: the board's
// minimums read from Board Setup, its power layers closed to tracks, its drawn copper kept out (inside
// footprints and on the board), and the boundary written again from its outline shrunk for the edge
// clearance.
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/DsnBoard.hpp"

#include "TestBoards.hpp"
#include "perfboard/kicad/BoardLoader.hpp"

#include <cstddef>
#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

using perfboard::kicad::BoardLoader;
namespace dsn = perfboard::kicad::dsn;

// A DSN with only a boundary in its structure, enough for the edits to find their place.
std::string TinyDsn()
{
    return R"((pcb "/somewhere/board.dsn"
  (structure
    (boundary (path pcb 0 0 0 10 0 10 10 0 10 0 0))
  )
)
)";
}

std::size_t Count(const std::string& text, const std::string& part)
{
    std::size_t count = 0;
    for (std::size_t at = text.find(part); at != std::string::npos; at = text.find(part, at + 1)) {
        ++count;
    }
    return count;
}

TEST(DsnBoardTest, OneAirMaxGetsItsRulesIntoTheDsn)
{
    BoardLoader loaded(perfboard::test_boards::FindTestBoard("One-Air-Max").path);
    const dsn::Minimums minimums = dsn::ReadMinimums(loaded.GetBoard());
    EXPECT_DOUBLE_EQ(minimums.holeClearanceUm, 127.0);
    EXPECT_DOUBLE_EQ(minimums.defaultClearanceUm, 100.0);
    EXPECT_DOUBLE_EQ(minimums.drillUm, 508.0);

    std::vector<std::string> edits;
    const std::string closed = dsn::WithPowerLayersClosed(TinyDsn(), loaded.GetBoard(), edits);
    EXPECT_NE(
        closed.find(
            "(autoroute_settings\n      (layer_rule PWR (active off))\n      (layer_rule GND (active off))"),
        std::string::npos)
        << closed;
    EXPECT_EQ(edits.back(), "power layers closed to tracks: PWR, GND");

    const std::string drawn = dsn::WithDrawnCopper(TinyDsn(), loaded.GetBoard(), edits);
    EXPECT_GE(Count(drawn, R"((keepout "" (polygon B.Cu 0)"), 1U) << drawn; // F2's copper line
    EXPECT_GE(Count(drawn, R"((keepout "" (polygon F.Cu 0)"), 2U);          // the copper rectangles by USB1
    EXPECT_NE(edits.back().find("drawn copper shapes kept out, 100 um around"), std::string::npos)
        << edits.back(); // the largest net class clearance

    const std::string edged = dsn::WithEdgeClearance(TinyDsn(), loaded.GetBoard(), edits);
    EXPECT_EQ(edged.find("(path pcb 0 0 0 10 0"), std::string::npos) << edged; // drawn again from the board
    EXPECT_NE(edged.find("(boundary\n      (path pcb 0 "), std::string::npos);
    EXPECT_EQ(edits.back(), "board edge clearance 300 um: boundary shrunk by 200 um, 0 cut-outs grown");
}

TEST(DsnBoardTest, ATwoLayerBoardHasNoPowerLayersToClose)
{
    BoardLoader loaded(perfboard::test_boards::FindTestBoard("ecc83-pp").path);
    std::vector<std::string> edits;
    EXPECT_EQ(dsn::WithPowerLayersClosed(TinyDsn(), loaded.GetBoard(), edits), TinyDsn());
    EXPECT_EQ(edits.back(), "no power layers to close");
}

} // namespace
