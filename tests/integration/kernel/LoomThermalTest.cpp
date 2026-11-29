// The thermal repair's loop (M7b-T10b, kernel::RepairStarvedPads on kernel::OwnRoute; the M7b plan's "T10b
// rule", points 3 to 5) on ecc83 with a made-up check in place of KiCad's: a ring put up round a pad takes
// out the copper of other nets inside it, and a second repair then finds nothing too near; with nothing
// starved the drawing is untouched; a pad that stays starved though none of our copper is inside its ring
// ends the repair at once; a cancel is returned. (KiCad's own check, and the whole of it on a real starved
// pad, are LoomThermalJoinsTest.cpp and SessionRouteTest.cpp's long test of multichannel.)
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kernel/LoomThermal.hpp"

#include "perfboard/kernel/LoomPasses.hpp"
#include "perfboard/kernel/LoomPlan.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/ModelBuilder.hpp"
#include "perfboard/kicad/TrackData.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <vector>

namespace {

using namespace perfboard::kernel;
using perfboard::core::Nm;
using perfboard::kicad::TrackData;

const StopCheck k_never = [] { return std::optional<ErrorInfo>{}; };

// ecc83, its plan, and its drawing by Loom's passes (no fallback). One at a time: the walls' reader uses
// KiCad's router's copy.
struct Drawn
{
    perfboard::kicad::BoardLoader loaded{std::filesystem::path(PERFBOARD_REPO_ROOT) /
                                         "third_party/kicad/demos/ecc83/ecc83-pp.kicad_pcb"};
    perfboard::kicad::ModelBuildResult built = perfboard::kicad::BuildModel(loaded.GetBoard());
    LoomPlan plan{loaded.GetBoard(), built.model, {}};
    OwnRoute route{loaded.GetBoard(), plan};

    Drawn() { EXPECT_FALSE(route.Draw(k_never, {.isFallbackOn = false, .isCountingTimeLimits = false})); }

    // A ring 4 mm wide round the first pad that another net's track passes within 2.5 mm of, on that track's
    // layer: so there is copper of ours inside the ring.
    [[nodiscard]] KeepClearRing WideRing() const
    {
        const std::vector<std::string>& names = built.model.GetDesignConst().netNames;
        const std::vector<TrackData> tracks = route.Tracks();
        for (std::uint32_t pad = 0; pad < built.model.PadCount(); ++pad) {
            const std::optional<perfboard::model::NetIndex> net = built.model.GetNet({pad});
            if (!net.has_value()) {
                continue;
            }
            const std::string& padsNet = names[net.value_or(perfboard::model::NetIndex{}).value];
            const std::uint64_t padLayers = plan.GetFactsConst().padCopperLayers[pad];
            for (const TrackData& track : tracks) {
                const bool isOthers =
                    track.kind == perfboard::kicad::TrackKind::k_Segment && track.net != padsNet;
                const bool isOnPadsLayer = ((padLayers >> static_cast<unsigned>(track.layer)) & 1U) != 0;
                if (isOthers && isOnPadsLayer &&
                    ApartNm(built.model.GetBoardPosition({pad}), track) < 2'500'000.0) {
                    return {{pad}, track.layer, Nm(4'000'000)};
                }
            }
        }
        ADD_FAILURE() << "no pad of ecc83 has another net's track within 2.5 mm";
        return {};
    }

    // From a point to a track's centre line.
    [[nodiscard]] static double ApartNm(const perfboard::model::Point& at, const TrackData& track)
    {
        const double ax = static_cast<double>((track.start.x - at.x).GetValue());
        const double ay = static_cast<double>((track.start.y - at.y).GetValue());
        const double dx = static_cast<double>((track.end.x - track.start.x).GetValue());
        const double dy = static_cast<double>((track.end.y - track.start.y).GetValue());
        const double length2 = (dx * dx) + (dy * dy);
        const double along = length2 > 0 ? std::clamp(-((ax * dx) + (ay * dy)) / length2, 0.0, 1.0) : 0.0;
        return std::hypot(ax + (along * dx), ay + (along * dy));
    }
};

TEST(LoomThermalTest, ARingTakesOutWhatIsInsideItAndASecondRepairFindsNothing)
{
    Drawn drawn;
    const std::vector<TrackData> before = drawn.route.Tracks();
    const KeepClearRing ring = drawn.WideRing();
    int asked = 0;
    const StarvedCheck starvedOnce = [&](const std::vector<TrackData>&) {
        return ++asked == 1 ? std::vector<KeepClearRing>{ring} : std::vector<KeepClearRing>{};
    };

    ThermalCounts counts;
    EXPECT_FALSE(RepairStarvedPads(drawn.route, starvedOnce, k_never, counts));

    EXPECT_EQ(asked, 2); // before the repair, and after it
    EXPECT_EQ(counts.starvedFirst, 1);
    EXPECT_EQ(counts.starvedLeft, 0);
    EXPECT_EQ(counts.rounds, 1);
    EXPECT_GE(counts.piecesTakenOut, 1) << "another net's track passes within 2.5 mm of this pad";
    EXPECT_NE(drawn.route.Tracks(), before);
    // The ring holds: asked again with the same ring, nothing is too near it any more.
    perfboard::solvers::RoutePasses::RepairCounts again;
    const std::vector<KeepClearRing> same = {ring};
    EXPECT_FALSE(drawn.route.Repair(same, k_never, again));
    EXPECT_EQ(again.piecesTakenOut, 0);
}

TEST(LoomThermalTest, WithNothingStarvedTheDrawingIsUntouched)
{
    Drawn drawn;
    const std::vector<TrackData> before = drawn.route.Tracks();
    const StarvedCheck none = [](const std::vector<TrackData>&) { return std::vector<KeepClearRing>{}; };

    ThermalCounts counts;
    EXPECT_FALSE(RepairStarvedPads(drawn.route, none, k_never, counts));

    EXPECT_EQ(counts.rounds, 0);
    EXPECT_EQ(counts.starvedFirst, 0);
    EXPECT_EQ(drawn.route.Tracks(), before);
}

TEST(LoomThermalTest, APadStillStarvedWithNothingOfOursInItsRingEndsTheRepair)
{
    Drawn drawn;
    const KeepClearRing ring = drawn.WideRing();
    int asked = 0;
    const StarvedCheck always = [&](const std::vector<TrackData>&) {
        ++asked;
        return std::vector<KeepClearRing>{ring};
    };

    ThermalCounts counts;
    EXPECT_FALSE(RepairStarvedPads(drawn.route, always, k_never, counts));

    // The one repair clears the ring; the next check finds the pad starved still, its ring is up already and
    // nothing of ours is to take out: it is not ours to repair. That is no repair, and no third check.
    EXPECT_EQ(counts.rounds, 1);
    EXPECT_EQ(asked, 2);
    EXPECT_EQ(counts.starvedLeft, 1);
    EXPECT_LE(counts.rounds, k_thermalRounds);
}

TEST(LoomThermalTest, ACancelDuringARepairIsReturned)
{
    Drawn drawn;
    const KeepClearRing ring = drawn.WideRing();
    const StarvedCheck always = [&](const std::vector<TrackData>&) {
        return std::vector<KeepClearRing>{ring};
    };
    const StopCheck cancelled = [] {
        return std::optional<ErrorInfo>(
            ErrorInfo{std::string(error_code::k_jobCancelled), "the test's", {}, ""});
    };

    ThermalCounts counts;
    const std::optional<ErrorInfo> reason = RepairStarvedPads(drawn.route, always, cancelled, counts);

    ASSERT_TRUE(reason.has_value());
    EXPECT_EQ(reason.value_or(ErrorInfo{}).code, error_code::k_jobCancelled);
}

// The time budget has run out when the repair is asked for: nothing is taken out, the route counts as cut
// short, and no more checks are made.
TEST(LoomThermalTest, ARepairAfterTheTimeRanOutTakesNothingOutAndEndsTheChecks)
{
    Drawn drawn;
    const std::vector<TrackData> before = drawn.route.Tracks();
    const KeepClearRing ring = drawn.WideRing();
    int asked = 0;
    const StarvedCheck always = [&](const std::vector<TrackData>&) {
        ++asked;
        return std::vector<KeepClearRing>{ring};
    };
    const StopCheck outOfTime = [] {
        return std::optional<ErrorInfo>(
            ErrorInfo{std::string(error_code::k_routerTimeout), "the test's", {}, ""});
    };

    ThermalCounts counts;
    EXPECT_FALSE(RepairStarvedPads(drawn.route, always, outOfTime, counts));

    EXPECT_EQ(asked, 1);
    EXPECT_EQ(counts.rounds, 0);
    EXPECT_EQ(counts.starvedLeft, 1);
    EXPECT_TRUE(drawn.route.IsCutShort());
    EXPECT_EQ(drawn.route.Tracks(), before);
}

} // namespace
