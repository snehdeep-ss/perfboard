// B603: the placement's legality sees courtyards and holes only, not copper. On
// tests/boards/placement-blind-copper (five small groups, README there) every part is legal to our placement
// score (no courtyard meets another, none over a hole, none off the board), yet KiCad's DRC finds one copper
// error in each group: pads out of their courtyard on another part's pad (a short), a clearance wider than
// the parts' courtyard margins, a part on a logo's copper, a part on the board's own copper text, a part
// inside a mounting hole's own clearance.
//
// This pins the search's own rule, as found on the launch boards (BACKLOG B603, B608): it still can't see
// copper (L1-P1 changes no search rule; B615's options b to d are M6's). A placement that learns these rules
// makes the first check fail: then this test changes with it. What stops such a placement now is the copper
// check after the search (L1-P1): PlacedCopperCheckTest finds the five shapes as new findings of a try, and
// PlacementCopperSessionTest.TheFiveShapesAreNeverCommitted shows a job on this board commits none of them.
// The whole check runs under a deadline.
//
// License: GPL-3.0-or-later (links KiCad).

#include "Deadline.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/ModelBuilder.hpp"
#include "perfboard/model/Score.hpp"

#include <chrono>
#include <filesystem>
#include <gtest/gtest.h>
#include <set>
#include <string>
#include <utility>

namespace {

using perfboard::kicad::BoardInspector;
using perfboard::kicad::BoardLoader;
using perfboard::test_time::Deadline;

// Loading, the model and one full DRC of nine parts take well under a second.
constexpr std::chrono::seconds k_limit{120};

std::filesystem::path BlindCopperBoard()
{
    return std::filesystem::path(PERFBOARD_REPO_ROOT) /
           "tests/boards/placement-blind-copper/placement-blind-copper.kicad_pcb";
}

// A DRC error as this test names it: its type and the refdes of its items, sorted ("" for a board item).
using Finding = std::pair<std::string, std::multiset<std::string>>;

TEST(PlacementBlindCopperTest, OurLegalityPassesWhatKicadsDrcRefuses)
{
    const Deadline deadline(k_limit, "PlacementBlindCopperTest (B603)");
    BoardLoader loaded(BlindCopperBoard());

    const perfboard::kicad::ModelBuildResult built = perfboard::kicad::BuildModel(loaded.GetBoard());
    const perfboard::model::Scorer scorer(built.model);
    const perfboard::model::ScoreTerms& terms = scorer.GetTermsConst();
    EXPECT_EQ(terms.overlapPairs, 0);
    EXPECT_EQ(terms.overlapNm2, 0);
    EXPECT_EQ(terms.partsOutside, 0);
    EXPECT_EQ(terms.keepoutViolations, 0);

    std::set<Finding> errors;
    for (const BoardInspector::DrcViolation& violation :
         BoardInspector(loaded.GetBoard()).RunFullDrc().violations) {
        if (!violation.isError) {
            continue;
        }
        std::multiset<std::string> parts;
        for (const BoardInspector::ViolationItem& item : violation.items) {
            parts.insert(item.refdes);
        }
        errors.insert({violation.type, parts});
    }
    const std::set<Finding> expected{
        {"shorting_items", {"R1", "U1"}}, // pads out of U1's courtyard on R1's pad
        {"clearance", {"R2", "RV1"}},     // a net class clearance wider than the courtyards' margins
        {"clearance", {"G1", "R3"}},      // R3 on the logo's copper
        {"clearance", {"", "R4"}},        // R4 on the board's own copper text
        {"hole_clearance", {"MH1", "R5"}} // R5 inside the mounting hole's own clearance
    };
    for (const Finding& finding : expected) {
        EXPECT_TRUE(errors.contains(finding))
            << finding.first << " between " << *finding.second.begin() << " and " << *finding.second.rbegin();
    }
}

} // namespace
