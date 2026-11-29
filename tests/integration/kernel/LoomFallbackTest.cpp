// Loom's fallback (M7b-T8, kernel::DrawLeftWithKicad; the M7b plan's rule for T6 to T10, point 7) on
// multichannel with an empty store, so that every connection is "left": KiCad's router draws them one by one
// and our own copper takes each kept try in; what is counted drawn is joined on the store and nothing in the
// store is loose or too near other copper by our own check (no stacked vias); two runs give the same copper;
// a stop for time ends the tries with what is kept and a cancel is returned. (That KiCad's router isn't
// started with nothing left, and the fallback after real passes, are the session's tests:
// SessionRouteTest.cpp.)
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kernel/LoomFallback.hpp"

#include "perfboard/kernel/LoomPlan.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/ModelBuilder.hpp"
#include "perfboard/kicad/RoutingWallsReader.hpp"
#include "perfboard/model/RoutingWalls.hpp"
#include "perfboard/solvers/RouteCopper.hpp"
#include "perfboard/solvers/RoutePieces.hpp"
#include "perfboard/solvers/WallShapes.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <gtest/gtest.h>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <tuple>
#include <vector>

namespace {

using namespace perfboard::kernel;
using perfboard::solvers::PieceId;
using perfboard::solvers::SearchCopper;

// Multichannel, its plan, its walls and an empty store. One at a time: KiCad's router is one per process.
struct EmptyDrawing
{
    perfboard::kicad::BoardLoader loaded{std::filesystem::path(PERFBOARD_REPO_ROOT) /
                                         "third_party/kicad/demos/multichannel/multichannel_mixer.kicad_pcb"};
    perfboard::kicad::ModelBuildResult built = perfboard::kicad::BuildModel(loaded.GetBoard());
    LoomPlan plan{loaded.GetBoard(), built.model, {}};
    perfboard::model::RoutingWalls walls =
        perfboard::kicad::ReadRoutingWalls(loaded.GetBoard(), built.model, plan.GetFactsConst());
    perfboard::solvers::RouteCopper store{built.model, plan.GetFactsConst(), &walls};

    [[nodiscard]] std::int64_t JoinedCount() const
    {
        std::int64_t joined = 0;
        for (std::uint32_t c = 0; c < plan.GetConnectionCount(); ++c) {
            const perfboard::solvers::Connection& pads = plan.GetConnectionConst(c);
            joined += plan.IsTried(c) && store.AreJoined(pads.from, pads.to) ? 1 : 0;
        }
        return joined;
    }
};

// A stop check that lets `tries` tries through, then stops with `code`.
StopCheck StopAfter(const std::int32_t tries, const std::string_view code)
{
    return [asked = 0, tries, code]() mutable -> std::optional<ErrorInfo> {
        if (asked++ < tries) {
            return std::nullopt;
        }
        return ErrorInfo{std::string(code), "the test's stop", {}, ""};
    };
}

// The store's copper as plain values, in its order of making.
auto CopperOf(const perfboard::solvers::RouteCopper& store)
{
    std::vector<std::tuple<int, std::uint32_t, std::size_t, std::int64_t, std::int64_t, std::int64_t,
                           std::int64_t, std::int64_t, std::int64_t>>
        copper;
    for (const SearchCopper& piece : store.GetLive()) {
        copper.emplace_back(static_cast<int>(piece.kind),
                            piece.net.value_or(perfboard::model::NetIndex{}).value, piece.layer,
                            piece.a.x.GetValue(), piece.a.y.GetValue(), piece.b.x.GetValue(),
                            piece.b.y.GetValue(), piece.widthNm.GetValue(), piece.drillNm.GetValue());
    }
    return copper;
}

// No two vias in the store have holes on one spot or nearer than the board's hole-to-hole distance (BACKLOG
// B361, B379: KiCad's router, driven along a plan, can stack two vias of a net).
void ExpectNoViaHolesTooNear(const perfboard::solvers::RouteCopper& store,
                             const perfboard::model::RoutingFacts& facts)
{
    const std::span<const SearchCopper> live = store.GetLive();
    for (std::size_t i = 0; i < live.size(); ++i) {
        for (std::size_t k = i + 1; k < live.size(); ++k) {
            if (live[i].kind == perfboard::solvers::CopperKind::k_Via &&
                live[k].kind == perfboard::solvers::CopperKind::k_Via) {
                EXPECT_FALSE(perfboard::solvers::ViaHoleShort(live[i].a, live[i].drillNm, live[k].a,
                                                              live[k].drillNm, facts.minimums.holeToHole)
                                 .has_value())
                    << "vias " << i << " and " << k;
            }
        }
    }
}

constexpr std::int32_t k_tries = 30;

TEST(LoomFallbackTest, WhatKicadsRouterDrawsIsJoinedOnOurCopperTheSameEveryRun)
{
    FallbackCounts counts;
    decltype(CopperOf(std::declval<perfboard::solvers::RouteCopper>())) first;
    {
        EmptyDrawing drawing;
        const auto reason = DrawLeftWithKicad(drawing.loaded.GetBoard(), drawing.plan, drawing.store,
                                              StopAfter(k_tries, error_code::k_routerTimeout), false, counts);
        EXPECT_FALSE(reason.has_value()); // a stop for time is no error here: the tries end
        EXPECT_TRUE(counts.isCutShort);
        EXPECT_LE(counts.tries, k_tries);
        EXPECT_GT(counts.drawn, k_tries / 2)
            << "KiCad's router draws most of the first few on an empty board";
        EXPECT_GE(drawing.JoinedCount(), counts.drawn); // one path can join another connection by chance
        EXPECT_EQ(counts.walkaroundLimitsFired, -1);    // not counted unless asked
        for (const PieceId piece : drawing.store.GetLiveIds()) {
            EXPECT_FALSE(drawing.store.IsLoose(piece)) << "piece " << piece.value;
            // Our own copper check on what KiCad's router drew: nothing too near another net's copper.
            const SearchCopper& copper = drawing.store.GetPiece(piece);
            EXPECT_TRUE(perfboard::solvers::FindCopperInWay(std::span(&copper, 1), drawing.store,
                                                            drawing.plan.GetFactsConst())
                            .others.empty())
                << "piece " << piece.value;
        }
        ExpectNoViaHolesTooNear(drawing.store, drawing.plan.GetFactsConst());
        first = CopperOf(drawing.store);
        EXPECT_FALSE(first.empty());
    }
    EmptyDrawing again;
    FallbackCounts counted;
    const auto reason = DrawLeftWithKicad(again.loaded.GetBoard(), again.plan, again.store,
                                          StopAfter(k_tries, error_code::k_routerTimeout), true, counted);
    EXPECT_FALSE(reason.has_value());
    EXPECT_EQ(CopperOf(again.store), first);
    EXPECT_EQ(counted.drawn, counts.drawn);
    EXPECT_GE(counted.walkaroundLimitsFired, 0); // counted when asked, and the route is the same
}

TEST(LoomFallbackTest, ACancelIsReturnedAndIsNoCutForTime)
{
    EmptyDrawing drawing;
    FallbackCounts counts;
    const auto reason = DrawLeftWithKicad(drawing.loaded.GetBoard(), drawing.plan, drawing.store,
                                          StopAfter(3, error_code::k_jobCancelled), false, counts);
    ASSERT_TRUE(reason.has_value());
    EXPECT_EQ(reason.value_or(ErrorInfo{}).code, error_code::k_jobCancelled);
    EXPECT_LE(counts.tries, 3);
    EXPECT_FALSE(counts.isCutShort); // a cancel isn't a cut for time
}

} // namespace
