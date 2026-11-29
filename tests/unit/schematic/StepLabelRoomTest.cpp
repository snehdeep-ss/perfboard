// M8b2-T8b (T2.11 rule 5b, the lead's rule of 2026-11-28): the step makes room for a changed net's label
// itself. A net made to cross sheets needs a global label (taller than a local one, centred on its lane) at a
// chip pin between two pins whose local labels stay (rule 1): at the end of its stub it would meet them, so
// the wiring search takes it further out or some rows aside, joined by a wire of its own net. Nothing old
// moves, the drawing is legal, and a later step keeps the moved label like any old item.

#include "DrawingTestSupport.hpp"
#include "PlannerTestSupport.hpp"
#include "SchematicTestSupport.hpp"
#include "StepSessionSupport.hpp"
#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"
#include "perfboard/schematic/TidyStep.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

using namespace perfboard::schematic; // NOLINT(google-build-using-namespace): the test names many of its
                                      // types
using test_support::AddFromLibrary;
using test_support::DrawLibrary;
using test_support::DrawSession;
using test_support::Op;
using test_support::P;

// The checks of every step: nothing old moved, the drawing legal.
void ExpectStepHolds(const SchematicLayout& before, const SchematicPlan& plan, const DrawResult& drawn,
                     const Design& after)
{
    for (const std::string& moved : test_support::MovedOldItems(before, drawn.layoutAfter, plan, "step")) {
        ADD_FAILURE() << moved;
    }
    for (const std::string& problem :
         test_support::LegalityProblems(drawn.layoutAfter, after, DrawLibrary(), "step")) {
        ADD_FAILURE() << problem;
    }
}

// One transaction planned and drawn on `session`, its checks run.
DrawResult Step(DrawSession& session, std::vector<SchOp> ops)
{
    const SchematicLayout before = session.GetLayoutConst();
    const SchematicPlan plan = PlanSchematicTransaction(
        test_support::Transaction(ops), session.GetDesignConst(), 0, test_support::DrawLibraryLookup);
    DrawResult drawn = session.Apply(std::move(ops));
    if (!drawn.refusal) {
        ExpectStepHolds(before, plan, drawn, session.GetDesignConst());
    }
    return drawn;
}

// The label of `net` in `layout` (the first; nullptr: none).
const DrawnItem* LabelOf(const SchematicLayout& layout, const std::string& net)
{
    const auto found = std::ranges::find_if(layout.items, [&net](const DrawnItem& item) {
        return (item.kind == DrawnKind::k_LocalLabel || item.kind == DrawnKind::k_GlobalLabel) &&
               item.text == net;
    });
    return found == layout.items.end() ? nullptr : &*found;
}

// U1 (MCU:Chip8) with local labels on its right pins 5 and 7, pin 6 open between them; a sheet "io" with R1.
DrawSession ChipWithNeighbours()
{
    DrawSession session;
    const DrawResult drawn =
        session.Apply({AddFromLibrary("u", "U", "MCU:Chip8"), Op("p", Connect{{P("@u", "1")}, "VDD"}),
                       Op("g", Connect{{P("@u", "8")}, "GND"}), Op("a", Connect{{P("@u", "5")}, "AA"}),
                       Op("c", Connect{{P("@u", "7")}, "CC"}), Op("s", AddSheet{"io", ""}),
                       AddFromLibrary("r", "R", "Device:R", {}, "io")});
    EXPECT_FALSE(drawn.refusal) << test_support::RefusalText(drawn);
    return session;
}

TEST(StepLabelRoomTest, ANewGlobalLabelBetweenTwoOldLocalOnesIsMovedByTheWiringSearch)
{
    DrawSession session = ChipWithNeighbours();
    const DrawResult drawn =
        Step(session, {Op("x", Connect{{P("U1", "6"), P("R1", "1")}, "CROSS_SHEET_NET"})});
    ASSERT_FALSE(drawn.refusal) << test_support::RefusalText(drawn);
    EXPECT_TRUE(drawn.labelsRedrawn.empty()) << "rule 5b wins when it can: rule 5c draws no side again";
    const SchematicLayout& after = session.GetLayoutConst();
    const auto global = std::ranges::find_if(after.items, [](const DrawnItem& item) {
        return item.kind == DrawnKind::k_GlobalLabel && item.text == "CROSS_SHEET_NET" && item.owner == "U1";
    });
    ASSERT_NE(global, after.items.end()) << "U1.6 carries the net's global label on the root page";
    // Rule 5b's step 2: not at the end of its stub (2 steps out, beside AA's and CC's labels, at U1.5 and
    // U1.7), but further out along U1.6's lane or at most k_labelStaggerRows rows aside, its text running
    // outward as AA's does.
    const DrawnItem* aa = LabelOf(after, "AA"); // old items: Step checked they did not move
    const DrawnItem* cc = LabelOf(after, "CC");
    ASSERT_NE(aa, nullptr);
    ASSERT_NE(cc, nullptr);
    const std::int64_t laneYNm = (aa->aNm.yNm + cc->aNm.yNm) / 2;
    EXPECT_GT(global->aNm.xNm, aa->aNm.xNm) << "further out than the end of the stub";
    EXPECT_LE(std::abs(global->aNm.yNm - laneYNm), std::int64_t{k_labelStaggerRows} * k_gridNm);
    EXPECT_EQ(global->direction, aa->direction);
    const auto wires = std::ranges::count_if(after.items, [](const DrawnItem& item) {
        return item.kind == DrawnKind::k_Wire && item.text == "CROSS_SHEET_NET" && item.sheet.empty();
    });
    EXPECT_GE(wires, 1) << "a wire of its own net joins U1.6 to its label";
}

// A label the step put this way is an old item for the next step: a change of another net keeps it byte for
// byte (Step's MovedOldItems), and one far too long for any place is still SHEET_FULL with nothing changed,
// its message saying why rule 5b did not move it.
TEST(StepLabelRoomTest, AMovedLabelIsKeptByTheNextStepAndANameTooLongIsStillRefused)
{
    DrawSession session = ChipWithNeighbours();
    ASSERT_FALSE(Step(session, {Op("x", Connect{{P("U1", "6"), P("R1", "1")}, "CROSS_SHEET_NET"})})
                     .refusal.has_value());
    const DrawResult next = Step(session, {Op("b", Connect{{P("U1", "2")}, "BB"})});
    ASSERT_FALSE(next.refusal) << test_support::RefusalText(next);
    for (const DrawEdit& edit : next.edits) {
        EXPECT_NE(edit.item.text, "CROSS_SHEET_NET") << ToString(edit.item.kind);
    }
    const SchematicLayout before = session.GetLayoutConst();
    const DrawResult refused = session.Apply({Op("n", NameNet{"CC", std::string(250, 'C')})});
    ASSERT_TRUE(refused.refusal.has_value());
    EXPECT_EQ(refused.refusal.value_or(SchErrorInfo{}).code, "SHEET_FULL");
    // The message says why rule 5b left the label: no place on the page holds a name that long.
    EXPECT_NE(refused.refusal.value_or(SchErrorInfo{})
                  .message.find("; not moved: " +
                                std::string(tidy_detail::ToText(tidy_detail::LabelNotMoved::k_NoPlace))),
              std::string::npos)
        << refused.refusal.value_or(SchErrorInfo{}).message;
    EXPECT_EQ(refused.layoutAfter, before);
    EXPECT_TRUE(refused.edits.empty());
}

} // namespace
