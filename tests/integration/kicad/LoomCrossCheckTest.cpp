// The cross-check (M7b-T7, kicad::LoomCrossCheck, the M7b plan's rule for T6 to T10, point 8) on
// multichannel: a made-up track of another net through a pad is reported with that pad; the same track on the
// pad's own net is not, nor (KiCad's router allows it) a via of the pad's own net in it, but one of another
// net is; two crossing tracks of two nets are each reported with the other; nothing gives nothing; checking a
// piece alone gives what checking it in a route does when nothing else touches it; and a DetailRouter alive
// refuses it (KiCad's router is one per process), and so is a track whose ends meet.
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/LoomCrossCheck.hpp"

#include "TestBoards.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/DetailRouter.hpp"
#include "perfboard/kicad/ModelBuilder.hpp"
#include "perfboard/kicad/RoutingReader.hpp"

#include <bit>
#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <vector>

namespace {

using namespace perfboard::kicad;
using perfboard::core::Nm;

class LoomCrossCheckTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        m_loaded.emplace(perfboard::test_boards::FindTestBoard("multichannel_mixer-unrouted").path);
        m_model = BuildModel(m_loaded->GetBoard()).model;
        const perfboard::model::RoutingFacts facts = ReadRouting(m_loaded->GetBoard(), m_model);
        // The first pad on a net on one copper layer only (a surface pad), and a net that isn't its.
        for (std::uint32_t pad = 0; pad < m_model.PadCount(); ++pad) {
            const std::optional<perfboard::model::NetIndex> net = m_model.GetNet({pad});
            const std::uint64_t layers = facts.padCopperLayers[pad];
            if (net && layers != 0 && (layers & (layers - 1)) == 0) {
                m_pad = pad;
                m_layer = std::countr_zero(layers);
                m_padNet = m_model.GetDesignConst().netNames[net->value];
                m_otherNet = m_model.GetDesignConst().netNames[net->value == 0 ? 1 : 0];
                break;
            }
        }
        ASSERT_FALSE(m_padNet.empty());
    }

    [[nodiscard]] PointNm At(const std::int64_t dxNm, const std::int64_t dyNm) const
    {
        const perfboard::model::Point at = m_model.GetBoardPosition({m_pad});
        return {at.x + Nm(dxNm), at.y + Nm(dyNm)};
    }

    [[nodiscard]] TrackData Track(const std::string& net, const PointNm a, const PointNm b) const
    {
        TrackData track;
        track.net = net;
        track.start = a;
        track.end = b;
        track.width = Nm(200'000);
        track.layer = m_layer;
        track.endLayer = m_layer;
        return track;
    }

    // NOLINTNEXTLINE(bugprone-unchecked-optional-access): SetUp loads it, or the test has stopped there
    [[nodiscard]] BOARD& GetBoard() { return m_loaded->GetBoard(); }
    [[nodiscard]] const std::string& PadNet() const { return m_padNet; }
    [[nodiscard]] const std::string& OtherNet() const { return m_otherNet; }

private:
    std::optional<BoardLoader> m_loaded;
    perfboard::model::Board m_model;
    std::uint32_t m_pad = 0;
    std::int32_t m_layer = 0; // the pad's copper layer, KiCad's number
    std::string m_padNet;
    std::string m_otherNet;
};

std::size_t HitCount(const CrossCheck& check)
{
    std::size_t hits = 0;
    for (const CrossCheckDifference& difference : check.differences) {
        hits += difference.hits.size();
    }
    return hits;
}

TEST_F(LoomCrossCheckTest, AMadeUpCollidingPieceIsReportedWithWhatItHit)
{
    const TrackData through = Track(OtherNet(), At(-10'000, 0), At(10'000, 0));
    const CrossCheck check = CrossCheckRoute(GetBoard(), {through}, ExistingTracks::k_Clear);
    EXPECT_EQ(check.pieces, 1);
    ASSERT_EQ(check.differences.size(), 1U);
    EXPECT_EQ(check.differences[0].piece, through);
    bool isPadHit = false;
    for (const PieceHit& hit : check.differences[0].hits) {
        isPadHit = isPadHit || (hit.kind == HitKind::k_Pad && hit.net == PadNet());
    }
    EXPECT_TRUE(isPadHit);
    EXPECT_EQ(CrossCheckEachAlone(GetBoard(), {through}), check);
}

TEST_F(LoomCrossCheckTest, ItsOwnNetsPadIsNoDifference)
{
    const TrackData own = Track(PadNet(), At(-10'000, 0), At(10'000, 0));
    EXPECT_TRUE(CrossCheckRoute(GetBoard(), {own}, ExistingTracks::k_Clear).differences.empty());
    TrackData via;
    via.kind = TrackKind::k_Via;
    via.net = PadNet();
    via.layer = 0;
    via.endLayer = 2;
    via.start = At(0, 0);
    via.end = via.start;
    via.width = Nm(600'000);
    via.drill = Nm(300'000);
    // KiCad's router's check lets a via of the pad's own net stand in it (our own check doesn't:
    // solvers::WallShapes); one of another net is a difference.
    EXPECT_TRUE(CrossCheckRoute(GetBoard(), {via}, ExistingTracks::k_Clear).differences.empty());
    via.net = OtherNet();
    EXPECT_EQ(CrossCheckRoute(GetBoard(), {via}, ExistingTracks::k_Clear).differences.size(), 1U);
}

TEST_F(LoomCrossCheckTest, TwoCrossingPiecesAreEachReportedAndNothingGivesNothing)
{
    // 5 mm left of the pad, so clear of it: a cross of two nets' tracks.
    const TrackData across = Track(PadNet(), At(-6'000'000, 0), At(-4'000'000, 0));
    const TrackData down = Track(OtherNet(), At(-5'000'000, -1'000'000), At(-5'000'000, 1'000'000));
    const CrossCheck alone = CrossCheckEachAlone(GetBoard(), {across, down});
    const CrossCheck together = CrossCheckRoute(GetBoard(), {across, down}, ExistingTracks::k_Clear);
    EXPECT_EQ(together.pieces, 2);
    EXPECT_EQ(together.differences.size(), 2U);
    EXPECT_EQ(HitCount(together), HitCount(alone) + 2); // each track hits the other
    EXPECT_EQ(CrossCheckRoute(GetBoard(), {}, ExistingTracks::k_Clear), CrossCheck{});
}

// KiCad's router can't hold a track whose ends meet (it frees it): the cross-check refuses one, alone or in a
// route, and no other copper of the route is checked then.
TEST_F(LoomCrossCheckTest, ATrackWhoseEndsMeetIsRefused)
{
    const TrackData dot = Track(OtherNet(), At(0, 0), At(0, 0));
    for (const bool isAlone : {true, false}) {
        try {
            static_cast<void>(isAlone ? CrossCheckEachAlone(GetBoard(), {dot})
                                      : CrossCheckRoute(GetBoard(), {dot}, ExistingTracks::k_Clear));
            ADD_FAILURE() << "no refusal";
        } catch (const perfboard::core::EngineException& error) {
            EXPECT_EQ(error.GetCode(), perfboard::core::ErrorCode::k_InvalidArgument);
        }
    }
    EXPECT_EQ(
        CrossCheckRoute(GetBoard(), {Track(OtherNet(), At(0, 0), At(1'000, 0))}, ExistingTracks::k_Clear)
            .pieces,
        1); // 1 um: fine
}

TEST_F(LoomCrossCheckTest, ADetailRouterAliveRefusesIt)
{
    const DetailRouter router(GetBoard(), ExistingTracks::k_Clear);
    try {
        static_cast<void>(CrossCheckRoute(GetBoard(), {}, ExistingTracks::k_Clear));
        FAIL() << "no refusal";
    } catch (const perfboard::core::EngineException& error) {
        EXPECT_EQ(error.GetCode(), perfboard::core::ErrorCode::k_Conflict);
    }
}

} // namespace
