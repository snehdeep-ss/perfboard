// Tests for PlacementCopper (perfboard/kernel/PlacementCopper.hpp, L1-P1): which seeds the copper check tries
// and in which order (legal seeds that ran, by cost, ties to the lower index, at most the cap), what its
// answer means (the first clean try's seed committed; the winner's findings kept as the reason it was passed
// over; old-track findings of the committed seed counted apart), and the refusal's words when no try is clean
// (each finding's parts and type, the cap named, the parts listed by refdes or, when shared, by ID). Plain
// data: the check's results are made by hand here.

#include "perfboard/kernel/PlacementCopper.hpp"

#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/model/BoardBuilder.hpp"

#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <string>
#include <utility>
#include <vector>

namespace {

using perfboard::core::Nm;
using namespace perfboard;
using namespace perfboard::kernel;
using Finding = kicad::BoardInspector::DrcViolation;

solvers::SeedOutcome Seed(const double cost, const bool isLegal, const bool isSkipped = false)
{
    solvers::SeedOutcome seed;
    seed.cost = cost;
    seed.legal.isLegal = isLegal;
    seed.isSkipped = isSkipped;
    return seed;
}

solvers::SearchResult Found(const std::vector<solvers::SeedOutcome>& seeds)
{
    solvers::SearchResult found;
    found.seeds = seeds;
    found.winner = solvers::PickWinner(found.seeds);
    found.isLegal = found.seeds[found.winner].legal.isLegal;
    return found;
}

// A finding of `type` between the parts named (refdes, part ID).
Finding Between(const std::string& type, const std::vector<std::pair<std::string, std::string>>& parts)
{
    Finding finding;
    finding.type = type;
    finding.isError = true;
    for (const auto& [refdes, partId] : parts) {
        finding.items.push_back({.id = partId + "-pad", .refdes = refdes, .net = {}, .partId = partId});
    }
    return finding;
}

kicad::CopperTryResult Unclean(const Finding& finding)
{
    kicad::CopperTryResult one;
    one.findings.push_back(finding);
    return one;
}

TEST(PlacementCopperTest, TriesLegalSeedsThatRanByCostWinnerFirst)
{
    // Seed 0 not legal, seed 3 skipped; 1 and 4 tie on cost: the lower index first.
    const solvers::SearchResult found =
        Found({Seed(1.0, false), Seed(5.0, true), Seed(3.0, true), Seed(0.5, true, true), Seed(5.0, true)});
    const CopperTries tries = OrderCopperTries(found);
    EXPECT_EQ(tries.seeds, (std::vector<std::size_t>{2, 1, 4}));
    EXPECT_EQ(tries.seeds.front(), found.winner);
    EXPECT_EQ(tries.legalSeeds, 3U);
    EXPECT_FALSE(tries.isCapped);
}

TEST(PlacementCopperTest, TriesAtMostTheCap)
{
    std::vector<solvers::SeedOutcome> seeds;
    seeds.reserve(10);
    for (std::int32_t i = 0; i < 10; ++i) {
        seeds.push_back(Seed(static_cast<double>(10 - i), true));
    }
    const CopperTries tries = OrderCopperTries(Found(seeds));
    EXPECT_EQ(tries.seeds.size(), k_maxCopperTries);
    EXPECT_EQ(tries.seeds.front(), 9U);
    EXPECT_EQ(tries.legalSeeds, 10U);
    EXPECT_TRUE(tries.isCapped);
    EXPECT_EQ(OrderCopperTries(Found(seeds), 3).seeds, (std::vector<std::size_t>{9, 8, 7}));
}

TEST(PlacementCopperTest, NoLegalSeedNoTry)
{
    EXPECT_TRUE(OrderCopperTries(Found({Seed(1.0, false), Seed(2.0, false)})).seeds.empty());
}

TEST(PlacementCopperTest, TheWinnerCleanIsCommittedAsBefore)
{
    const CopperTries tries{{2, 1}, 2, false};
    kicad::CopperCheckResult checked;
    checked.tries.emplace_back();
    checked.tries.back().oldTrackFindings.push_back(Between("clearance", {{"R1", "p1"}}));
    checked.hasPours = true;
    const CopperCheckReport report = DecideCopper(tries, checked);
    EXPECT_EQ(report.outcome, CopperCheckReport::Outcome::k_CleanFirst);
    EXPECT_EQ(report.committed, 2);
    EXPECT_EQ(report.seedsChecked, 1);
    EXPECT_TRUE(report.findings.empty());
    EXPECT_EQ(report.oldTrackTotal, 1);
    EXPECT_TRUE(report.hasPours);
}

TEST(PlacementCopperTest, ALaterCleanSeedIsCommittedAndTheWinnersFindingsKept)
{
    const CopperTries tries{{2, 1, 4}, 3, false};
    kicad::CopperCheckResult checked;
    checked.tries.push_back(Unclean(Between("shorting_items", {{"R1", "p1"}, {"U1", "p2"}})));
    checked.tries.emplace_back();
    const CopperCheckReport report = DecideCopper(tries, checked);
    EXPECT_EQ(report.outcome, CopperCheckReport::Outcome::k_CleanLater);
    EXPECT_EQ(report.committed, 1);
    EXPECT_EQ(report.seedsChecked, 2);
    ASSERT_EQ(report.findings.size(), 1U);
    EXPECT_EQ(report.findings[0].type, "shorting_items");
    EXPECT_EQ(report.findingsTotal, 1);
}

TEST(PlacementCopperTest, NoneCleanIsRefusedForCopperWithThePartsNamed)
{
    const CopperTries tries{{0, 1}, 9, true};
    kicad::CopperCheckResult checked;
    checked.tries.push_back(Unclean(Between("shorting_items", {{"R1", "id-1"}, {"R2", "id-2"}})));
    checked.tries.back().findings.push_back(Between("clearance", {{"R1", "id-1"}, {"", ""}}));
    checked.tries.push_back(Unclean(Between("hole_clearance", {{"U1", "id-4"}})));
    const CopperCheckReport report = DecideCopper(tries, checked);
    EXPECT_EQ(report.outcome, CopperCheckReport::Outcome::k_NoneClean);
    EXPECT_EQ(report.committed, -1);
    EXPECT_EQ(report.findingsTotal, 2);

    // R1 once, U1 and two parts named R2 (id-2, id-3), as in PlacementRequestTest's model.
    model::BoardBuilder builder({"N"});
    builder.SetOutlineBox(model::Box{{Nm(0), Nm(0)}, {Nm(30'000'000), Nm(20'000'000)}});
    for (const auto& [id, refdes] : std::vector<std::pair<std::string, std::string>>{
             {"id-1", "R1"}, {"id-2", "R2"}, {"id-3", "R2"}, {"id-4", "U1"}}) {
        static_cast<void>(
            builder.AddPart({id,
                             refdes,
                             {{Nm(5'000'000), Nm(10'000'000)}, 0.0, 1.0, 1.0},
                             false,
                             false,
                             model::Box{{Nm(-1'000'000), Nm(-1'000'000)}, {Nm(1'000'000), Nm(1'000'000)}},
                             false,
                             Nm(0)}));
    }
    const model::Board board = builder.Build();
    const ErrorInfo error = CopperNotLegalError(board, report, Nm(0));
    EXPECT_EQ(error.code, error_code::k_placementNotLegal);
    EXPECT_NE(error.message.find("not legal: copper"), std::string::npos) << error.message;
    EXPECT_NE(error.message.find("the 2 checked of 9 legal tries (the best by cost: at most 8)"),
              std::string::npos)
        << error.message;
    EXPECT_NE(error.message.find("R1 with R2 (shorting_items)"), std::string::npos) << error.message;
    EXPECT_NE(error.message.find("R1 with the board's copper (clearance)"), std::string::npos)
        << error.message;
    EXPECT_EQ(error.involved,
              (std::vector<ItemRef>{{ItemRef::Kind::k_Refdes, "R1"}, {ItemRef::Kind::k_Uuid, "id-2"}}));
    EXPECT_NE(error.hint.find("nothing was changed"), std::string::npos);
    EXPECT_NE(error.hint.find("a gap of 1 mm"), std::string::npos) << error.hint;
    // A job that already kept 1 mm is not told to keep 1 mm (the review's item 9).
    EXPECT_EQ(CopperNotLegalError(board, report, Nm(1'000'000)).hint.find("gap"), std::string::npos);
    // A list cut short by a seed the planner refuses (not the cap) says how many of how many (item 10).
    CopperCheckReport cut = report;
    cut.isCapped = false;
    cut.legalSeeds = 5;
    EXPECT_NE(CopperNotLegalError(board, cut, Nm(0)).message.find("the 2 checked of 5 legal tries put"),
              std::string::npos);
    cut.legalSeeds = 2;
    EXPECT_NE(CopperNotLegalError(board, cut, Nm(0)).message.find("all 2 legal tries put"),
              std::string::npos);
}

TEST(PlacementCopperTest, ACancelBeforeAnyTryIsNoneClean)
{
    kicad::CopperCheckResult checked;
    checked.isCancelled = true;
    EXPECT_EQ(DecideCopper({{0}, 1, false}, checked).outcome, CopperCheckReport::Outcome::k_NoneClean);
}

} // namespace
