// M7b-T2: the text of the trace's draw line (kernel/LoomDraw.hpp's TraceDraw; Loom 2.0: the fallback's
// tries), from a hand-made try. No board: here only because the name of a drawing's outcome comes from
// perfboard_kicad.

#include "perfboard/kernel/LoomDraw.hpp"
#include "perfboard/kernel/LoomTrace.hpp"
#include "perfboard/kicad/DetailRouter.hpp"

#include <gtest/gtest.h>

namespace {

using namespace perfboard;

} // namespace

TEST(LoomTraceLinesTest, ADrawingTrySaysItsOutcome)
{
    kicad::DrawTry attempt;
    attempt.outcome = kicad::DrawOutcome::k_Drawn;
    attempt.isPlanned = true;
    attempt.layer = 2;
    attempt.vias = 1;
    attempt.durationMs = 1.5;
    EXPECT_EQ(kernel::TraceDraw(kernel::TraceLine("draw"), "first", attempt).GetText(),
              R"({"ev":"draw","stage":"first","outcome":"drawn","planned":true,"layer":2,"vias":1,)"
              R"("passed_waypoints":0,"dropped":0,"stuck_near_end":false,"ms":1.500})");
}
