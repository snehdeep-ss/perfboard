// LoomDraw (M7-T12g): drawing one connection of a Loom route. LoomDraw.hpp says what each part does.
//
// License: GPL-3.0-or-later (links KiCad through perfboard_kicad).

#include "perfboard/kernel/LoomDraw.hpp"

#include <algorithm>
#include <cstdint>
#include <span>
#include <string_view>
#include <vector>

namespace perfboard::kernel {

kicad::DrawTry DrawOne(kicad::DetailRouter& router, const LoomPlan& plan, const std::uint32_t i,
                       const kicad::DrawMode mode)
{
    const kicad::DrawConnection connection = plan.ToDraw(i);
    if (connection.layer >= 0) {
        const kicad::DrawTry forward = router.Draw(std::span(&connection, 1), mode).front();
        if (forward.outcome != kicad::DrawOutcome::k_Failed || !forward.isStuckNearEnd) {
            return forward;
        }
        const kicad::DrawConnection reversed = kicad::ReversedConnection(connection);
        kicad::DrawTry back = router.Draw(std::span(&reversed, 1), mode).front();
        back.durationMs += forward.durationMs;
        back.slowestCallMs = std::max(back.slowestCallMs, forward.slowestCallMs);
        back.passedWaypoints += forward.passedWaypoints;
        back.droppedRoutes += forward.droppedRoutes;
        return back;
    }
    const std::vector<std::int32_t> layers = plan.FreeLayers(i);
    if (layers.empty()) { // none of its net's layers is the job's (Draw would take F.Cu, then B.Cu)
        return {};
    }
    return router.Draw(std::span(&connection, 1), mode, layers).front();
}

bool IsLeft(const kicad::DrawTry& attempt) noexcept
{
    return attempt.outcome == kicad::DrawOutcome::k_Failed ||
           attempt.outcome == kicad::DrawOutcome::k_NotStarted;
}

TraceLine TraceConnection(const std::string_view event, const LoomPlan& plan, const std::uint32_t i)
{
    const solvers::Connection& pads = plan.GetConnectionConst(i);
    TraceLine line(event);
    line.AddInt("c", i)
        .AddText("net", plan.GetNetName(i))
        .AddText("from", TracePadName(plan.GetModelConst(), pads.from))
        .AddText("to", TracePadName(plan.GetModelConst(), pads.to));
    return line;
}

TraceLine TraceDraw(TraceLine connection, const std::string_view stage, const kicad::DrawTry& attempt)
{
    connection.AddText("stage", stage)
        .AddText("outcome", kicad::DrawOutcomeName(attempt.outcome))
        .AddFlag("planned", attempt.isPlanned)
        .AddInt("layer", attempt.layer)
        .AddInt("vias", attempt.vias)
        .AddInt("passed_waypoints", attempt.passedWaypoints)
        .AddInt("dropped", attempt.droppedRoutes)
        .AddFlag("stuck_near_end", attempt.isStuckNearEnd)
        .AddMs("ms", attempt.durationMs);
    return connection;
}

} // namespace perfboard::kernel
