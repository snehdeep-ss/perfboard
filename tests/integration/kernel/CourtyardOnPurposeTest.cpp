// B602: a board whose designer put a part under another on purpose breaks our placement rule as shipped. On
// tests/boards/courtyard-on-purpose (README there) C1 sits under the header J1, inside J1's courtyard, on a
// board with no room anywhere else: KiCad's own courtyard check finds the same overlap, and no placement can
// be legal by our rule (courtyards never meet), whatever the search does: `place_parts` answers
// PLACEMENT_NOT_LEGAL, as on moteus-r5. The first test pins the board's facts.
//
// L1-P2 (B618): the second runs place_parts' default job in a session (moved here from the kicad tests for
// it). The refusal names C1 with its rule, overlap, and J1 as the part it overlaps, says that C1 breaks that
// rule before this job too (1 of the 1 parts the job moves), and offers no more moves or seeds. Both
// run under a deadline.
//
// License: GPL-3.0-or-later (links KiCad).

#include "Deadline.hpp"
#include "perfboard/kernel/PlacementRequest.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/ModelBuilder.hpp"
#include "perfboard/model/Score.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <gtest/gtest.h>
#include <set>
#include <string>
#include <vector>

namespace {

using perfboard::kicad::BoardInspector;
using perfboard::kicad::BoardLoader;
using perfboard::test_time::Deadline;
using namespace perfboard;
using namespace perfboard::kernel;

// Loading, the model and one full DRC of two parts take well under a second; the job's search ends in its
// moves.
constexpr std::chrono::seconds k_limit{120};

std::filesystem::path OnPurposeBoard()
{
    return std::filesystem::path(PERFBOARD_REPO_ROOT) /
           "tests/boards/courtyard-on-purpose/courtyard-on-purpose.kicad_pcb";
}

TEST(CourtyardOnPurposeTest, TheShippedBoardBreaksOurRuleAndKicadsCheckAgrees)
{
    const Deadline deadline(k_limit, "CourtyardOnPurposeTest (B602)");
    BoardLoader loaded(OnPurposeBoard());

    const kicad::ModelBuildResult built = kicad::BuildModel(loaded.GetBoard());
    const model::Scorer scorer(built.model);
    EXPECT_EQ(scorer.GetTermsConst().overlapPairs, 1);
    EXPECT_EQ(scorer.GetTermsConst().partsOutside, 0);

    std::set<std::multiset<std::string>> overlaps;
    for (const BoardInspector::DrcViolation& violation :
         BoardInspector(loaded.GetBoard()).RunFullDrc().violations) {
        if (violation.type == "courtyards_overlap") {
            std::multiset<std::string> parts;
            for (const BoardInspector::ViolationItem& item : violation.items) {
                parts.insert(item.refdes);
            }
            overlaps.insert(parts);
        }
    }
    EXPECT_EQ(overlaps, (std::set<std::multiset<std::string>>{{"C1", "J1"}}));
}

TEST(CourtyardOnPurposeTest, TheRefusalNamesC1sRuleTheHeaderItOverlapsAndThatItBreaksItAsGiven)
{
    const Deadline deadline(k_limit, "CourtyardOnPurposeTest (L1-P2)");
    Session session(OnPurposeBoard(), {"test", "test", false});
    PlacementRequest request; // place_parts' default job: seed 1, 8 seeds, 60 s, no gap
    request.intent = "place parts";
    request.timeBudgetMs = 60'000;
    request.checks.scopedDrc = true;
    const OptimizeResult result = session.OptimizePlacement(request);

    EXPECT_FALSE(result.apply.isCommitted);
    EXPECT_EQ(session.GetHeadRevision(), 0U);
    ASSERT_TRUE(result.report.has_value());
    const PlacementReport report = result.report.value_or(PlacementReport{});
    EXPECT_EQ(report.notLegalReason, NotLegalReason::k_Rules);
    EXPECT_EQ(report.movable, 1); // C1: J1 is a connector, kept in place
    EXPECT_EQ(report.illegalParts, std::vector<std::string>{"C1"});
    const auto c1 = std::ranges::find(report.ruleBreaks, std::string("C1"), &PartRuleBreak::part);
    ASSERT_NE(c1, report.ruleBreaks.end());
    EXPECT_EQ(*c1, (PartRuleBreak{"C1", solvers::PlacementRule::k_Overlap, {"J1"}, 1, true, false}));
    EXPECT_EQ(report.asGiven.movableBreaking, 1);
    EXPECT_EQ(report.asGiven.tooClose, 1);

    const ErrorInfo error = result.apply.transactionError.value_or(ErrorInfo{});
    EXPECT_EQ(error.code, error_code::k_placementNotLegal);
    EXPECT_NE(error.message.find("before this job, 1 of the 1 parts it moves already broke one"),
              std::string::npos)
        << error.message;
    EXPECT_EQ(error.hint.find("more moves or seeds"), std::string::npos) << error.hint;
}

} // namespace
