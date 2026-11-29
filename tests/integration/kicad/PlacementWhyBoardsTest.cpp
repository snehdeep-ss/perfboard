// L1-P2 (B618) on real boards: solvers::ExplainPlacement on the board as shipped, with place_parts' default
// job (every part the engine's rules allow moves). The count of movable parts breaking a rule as given
// matches the count docs/research/no-legal-placement.md measured with every part fixed (One-Air-Max 16,
// tinytapeout-demo 95, a corpus board of 309 parts), and every part
// breaking a rule as shipped gets an entry. The report's time (two scorer set-ups and every part explained,
// more than a refusal ever asks) is printed: the P2 note's "a few milliseconds" on One-Air-Max.
//
// License: GPL-3.0-or-later (links KiCad).

#include "TestBoards.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/ModelBuilder.hpp"
#include "perfboard/solvers/FixedParts.hpp"
#include "perfboard/solvers/PlacementJob.hpp"
#include "perfboard/solvers/PlacementWhy.hpp"

#include <cctype>
#include <chrono>
#include <cstdint>
#include <gtest/gtest.h>
#include <iostream>
#include <set>
#include <string>
#include <vector>

namespace {

using namespace perfboard;

struct Case
{
    std::string stem;
    std::int64_t movableBreaking = 0; // the research note's "movable" column
};

class PlacementWhyBoards : public testing::TestWithParam<Case>
{
};

TEST_P(PlacementWhyBoards, TheBoardAsShippedCountsAsTheResearchMeasuredIt)
{
    kicad::BoardLoader loaded(test_boards::FindTestBoard(GetParam().stem).path);
    const kicad::ModelBuildResult built = kicad::BuildModel(loaded.GetBoard());
    const model::Board& board = built.model;
    const solvers::PlacementJob job; // place_parts' defaults: no gap, no edge rules
    const solvers::FixedParts fixed(board, job);
    std::vector<model::PartIndex> all;
    for (std::uint32_t p = 0; p < board.PartCount(); ++p) {
        all.push_back({p});
    }
    const solvers::Placement asPlaced = solvers::AsPlaced(board);
    const auto start = std::chrono::steady_clock::now();
    const solvers::PlacementWhy why = solvers::ExplainPlacement(board, job, fixed, asPlaced, all);
    const double ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();

    EXPECT_EQ(why.asGiven.movableBreaking, GetParam().movableBreaking);
    std::set<std::uint32_t> named;
    for (const solvers::RuleBreak& entry : why.breaks) {
        named.insert(entry.part.value);
        EXPECT_TRUE(entry.isAsGiven) << "the placement is the board as given";
    }
    std::int64_t movableNamed = 0;
    for (const std::uint32_t part : named) {
        movableNamed += fixed.IsFixed({part}) ? 0 : 1;
    }
    EXPECT_EQ(movableNamed, GetParam().movableBreaking);
    std::cout << GetParam().stem << ": " << board.PartCount() << " parts, " << fixed.GetMovable().size()
              << " movable, " << why.asGiven.movableBreaking << " breaking a rule as given ("
              << why.asGiven.tooClose << " too close); every part explained in " << ms << " ms\n";
}

INSTANTIATE_TEST_SUITE_P(Boards, PlacementWhyBoards,
                         testing::Values(Case{"One-Air-Max", 16}, Case{"tinytapeout-demo", 95}),
                         [](const testing::TestParamInfo<Case>& board) {
                             std::string name;
                             for (const char c : board.param.stem) {
                                 if (std::isalnum(static_cast<unsigned char>(c)) != 0) {
                                     name += c;
                                 }
                             }
                             return name;
                         });

} // namespace
