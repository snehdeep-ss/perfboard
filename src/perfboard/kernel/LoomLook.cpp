// License: GPL-3.0-or-later (links KiCad through perfboard_kicad).
//
// LoomLook (M7b-T2): the trace's lines about a route's stages and what it left, and its end-of-run look.
// LoomLook.hpp says what and why.

#include "perfboard/kernel/LoomLook.hpp"

#include "perfboard/core/Units.hpp"
#include "perfboard/kernel/LoomDraw.hpp"
#include "perfboard/kicad/DetailRouter.hpp"
#include "perfboard/kicad/ExistingTracks.hpp"
#include "perfboard/kicad/RoutingWallsReader.hpp"
#include "perfboard/model/RoutingWalls.hpp"
#include "perfboard/solvers/PathSearch.hpp"
#include "perfboard/solvers/RoutePasses.hpp"

#include <cstddef>
#include <cstdint>
#include <exception>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace perfboard::kernel {

namespace {

// M7b-T2: one line per connection Loom left, with its pads and what stands round each (other nets' pads
// within 0.5 mm).
void TraceLeft(LoomTrace& trace, const LoomPlan& plan, const std::span<const std::uint32_t> left)
{
    constexpr std::int64_t k_nearNm = 500'000;
    const model::Board& model = plan.GetModelConst();
    const model::RoutingFacts& facts = plan.GetFactsConst();
    const auto padLine = [&](const model::PadIndex pad) {
        const model::Box box = facts.padLibCopper[pad.value];
        TraceLine line;
        line.AddText("pad", TracePadName(model, pad))
            .AddInt("x_nm", model.GetBoardPosition(pad).x.GetValue())
            .AddInt("y_nm", model.GetBoardPosition(pad).y.GetValue())
            .AddInt("w_nm", (box.max.x - box.min.x).GetValue())
            .AddInt("h_nm", (box.max.y - box.min.y).GetValue())
            .AddInt("layers", static_cast<std::int64_t>(facts.padCopperLayers[pad.value]));
        std::vector<TraceLine> near;
        for (const NearPad& other : PadsNear(model, facts, pad, k_nearNm)) {
            const std::optional<model::NetIndex> net = model.GetNet(other.pad);
            TraceLine& one = near.emplace_back();
            one.AddText("pad", TracePadName(model, other.pad))
                .AddText("net", net ? model.GetDesignConst().netNames[net->value] : std::string())
                .AddInt("gap_nm", other.gapNm);
        }
        line.AddObjects("near", near);
        return line;
    };
    for (const std::uint32_t i : left) {
        const solvers::Connection& pads = plan.GetConnectionConst(i);
        TraceLine line = TraceConnection("left", plan, i);
        line.AddObject("from_pad", padLine(pads.from)).AddObject("to_pad", padLine(pads.to));
        trace.Write(line);
    }
}

// What our own search finds for one connection on the board with nothing drawn (the "ours" keys of the
// look's line).
struct OurLook
{
    bool isFound = false;
    std::int64_t costNm = 0;
    std::int32_t vias = 0;
    bool isFoundFineOnly = false;
    std::size_t windowCells = 0; // on each layer
    std::size_t closedFromFirst = 0;
    std::size_t closedFromLast = 0;
};

// Connection i on the board with nothing drawn, by our own search as the passes search (the passes' window
// round its plan, the job's layers, the board's walls; solvers::RoutePasses), and by the fine search alone
// from each end in the same window: how many states it closed from each end tells whether that end is walled
// in (it closes every state it can reach when it finds no path). No copper, so no prices and no joined marks.
// It is the search only: a path found here hasn't been through our exact check or the pad check (no access),
// so `ours_found` says there is a way on the grid, not that the passes could have written it.
OurLook LookWithOurSearch(solvers::PathSearch& search, const LoomPlan& plan, const model::RoutingWalls& walls,
                          const std::uint32_t i)
{
    const solvers::Connection& pads = plan.GetConnectionConst(i);
    const std::vector<model::Point> way = plan.Way(i);
    solvers::PathQuery query{pads.from, pads.to,
                             pads.net,  plan.GetJobLayerIndices(),
                             way,       core::Nm(solvers::k_passReachNm),
                             {},        plan.GetSearchViaNm()};
    query.walls = &walls;
    OurLook look;
    if (const std::optional<solvers::FoundPath> path = search.Find(query, {})) {
        look.isFound = true;
        look.costNm = path->costNm;
        look.vias = path->vias;
    }
    look.isFoundFineOnly = search.FindFineOnly(query, {}).has_value();
    look.windowCells = search.GetLastWindowCells();
    look.closedFromFirst = search.GetLastClosedStates();
    const std::vector<model::Point> back(way.rbegin(), way.rend());
    query.from = pads.to;
    query.to = pads.from;
    query.way = back;
    static_cast<void>(search.FindFineOnly(query, {}));
    look.closedFromLast = search.GetLastClosedStates();
    return look;
}

// M7b-T2: each connection Loom left, looked at on a copy of `board` with nothing drawn: our search
// (LookWithOurSearch), and KiCad's router alone, walk-around, along its plan and with no plan on its layers.
// Its own DetailRouter: call it only when the fallback's is gone. The board isn't changed.
void LookOnEmptyBoard(BOARD& board, const LoomPlan& plan, const std::span<const std::uint32_t> left,
                      LoomTrace& trace)
{
    // The walls are read before KiCad's router is made: the reading makes its own copy of the board.
    const model::RoutingWalls walls =
        kicad::ReadRoutingWalls(board, plan.GetModelConst(), plan.GetFactsConst());
    solvers::PathSearch search(plan.GetModelConst(), plan.GetFactsConst());
    kicad::DetailRouter router(board, plan.GetExisting()); // M7b-T11: with keep, the board's copper too
    for (const std::uint32_t i : left) {
        const OurLook ours = LookWithOurSearch(search, plan, walls, i);
        kicad::DrawSnapshot empty = router.Save();
        const kicad::DrawTry planned = DrawOne(router, plan, i, kicad::DrawMode::k_Walkaround);
        router.Restore(std::move(empty));
        const std::vector<std::int32_t> layers = plan.FreeLayers(i);
        kicad::DrawOutcome free = kicad::DrawOutcome::k_NotStarted;
        if (!layers.empty()) {
            empty = router.Save();
            const solvers::Connection& pads = plan.GetConnectionConst(i);
            const kicad::DrawConnection unplanned{pads.from, pads.to};
            free =
                router.Draw(std::span(&unplanned, 1), kicad::DrawMode::k_Walkaround, layers).front().outcome;
            router.Restore(std::move(empty));
        }
        TraceLine line = TraceConnection("left_on_empty_board", plan, i);
        line.AddFlag("ours_found", ours.isFound)
            .AddInt("ours_cost_nm", ours.costNm)
            .AddInt("ours_vias", ours.vias)
            .AddFlag("ours_found_fine_only", ours.isFoundFineOnly)
            .AddInt("window_cells", static_cast<std::int64_t>(ours.windowCells))
            .AddInt("closed_from_first", static_cast<std::int64_t>(ours.closedFromFirst))
            .AddInt("closed_from_last", static_cast<std::int64_t>(ours.closedFromLast))
            .AddText("kicad_on_plan", kicad::DrawOutcomeName(planned.outcome))
            .AddInt("kicad_on_plan_passed_waypoints", planned.passedWaypoints)
            .AddText("kicad_no_plan", kicad::DrawOutcomeName(free));
        trace.Write(line);
    }
}

// M7b-T2: KiCad's own list of what is left after the import, beside Loom's count and its tracks' hash.
void TraceKicadLeft(LoomTrace& trace, const std::vector<kicad::UnroutedConnection>& unrouted,
                    const std::int64_t loomFailed, const std::string& tracksSha256)
{
    const auto end = [](const kicad::ConnectionEnd& at) {
        return at.pad.refdes.empty() ? at.kind : at.pad.refdes + "." + at.pad.number;
    };
    std::vector<TraceLine> lines;
    lines.reserve(unrouted.size());
    for (const kicad::UnroutedConnection& open : unrouted) {
        TraceLine& line = lines.emplace_back();
        line.AddText("net", open.net)
            .AddText("a", end(open.a))
            .AddInt("ax_nm", open.a.at.x.GetValue())
            .AddInt("ay_nm", open.a.at.y.GetValue())
            .AddText("b", end(open.b))
            .AddInt("bx_nm", open.b.at.x.GetValue())
            .AddInt("by_nm", open.b.at.y.GetValue());
    }
    trace.Write(TraceLine("kicad_left")
                    .AddInt("loom_failed", loomFailed)
                    .AddText("tracks_sha256", tracksSha256)
                    .AddObjects("unrouted", lines));
}

} // namespace

// M7b-T2: a "stage" line for the trace: its name, its wall time, the connections left. Nothing if `trace` is
// null (off).
void TraceStage(LoomTrace* trace, const std::string_view name, const double ms,
                const std::span<const std::uint32_t> left)
{
    if (trace == nullptr) {
        return;
    }
    trace->Write(TraceLine("stage").AddText("name", name).AddMs("ms", ms).AddInts("left", left));
    trace->Flush();
}

// M7b-T2: the trace, if SessionOptions names a file (else nothing), with its first line.
std::optional<LoomTrace> OpenTrace(const SessionOptions& options, const LoomPlan& plan, const double planMs,
                                   const bool isFallbackOn)
{
    if (options.loomTracePath.empty()) {
        return std::nullopt;
    }
    std::optional<LoomTrace> trace(std::in_place, options.loomTracePath);
    trace->Write(TraceLine("route")
                     .AddInt("connections", static_cast<std::int64_t>(plan.GetConnectionCount()))
                     .AddInt("plan_via", options.loomPrices.planVia)
                     .AddInt("search_via_nm", options.loomPrices.searchViaNm)
                     .AddInt("pass_nm", options.loomPrices.passNm)
                     .AddInt("take_out_nm", options.loomPrices.takeOutNm)
                     .AddInt("memory_nm", options.loomPrices.memoryNm)
                     .AddMs("plan_ms", planMs)
                     .AddFlag("fallback", isFallbackOn)
                     .AddInt("planned_vias", plan.TotalPlannedVias())); // M7c, BACKLOG B433
    return trace;
}

void LookOnEmptyBoardSafely(BOARD& board, const LoomPlan& plan, const std::span<const std::uint32_t> left,
                            LoomTrace& trace)
{
    try {
        TraceLeft(trace, plan, left);
        LookOnEmptyBoard(board, plan, left, trace);
    } catch (const std::exception& error) { // the trace never costs a route: said, and the route goes on
        trace.Fail(std::string("the look at what was left failed: ") + error.what());
    }
}

void TraceKicadLeftSafely(LoomTrace& trace,
                          const std::function<std::vector<kicad::UnroutedConnection>()>& unrouted,
                          const std::int64_t loomFailed, const std::string& tracksSha256)
{
    try {
        TraceKicadLeft(trace, unrouted(), loomFailed, tracksSha256);
        trace.Flush();
    } catch (const std::exception& error) { // the board is changed already: the route must finish
        trace.Fail(std::string("KiCad's list of what is left failed: ") + error.what());
    }
}

} // namespace perfboard::kernel
