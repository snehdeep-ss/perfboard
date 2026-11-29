// DetailRouter::LoadCopper (M7b-T8, the M7b plan's rule for T6 to T10, point 7: the fallback's loading) on
// multichannel: loaded pieces are drawn copper in KiCad's router's copy (CollectTracks gives them back, a
// piece loaded twice is there twice, Save and Restore keep them), and a piece on a net the board hasn't, or a
// track whose ends meet, is refused with the pieces before it left in.
//
// License: GPL-3.0-or-later (links KiCad).

#include "TestBoards.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/DetailRouter.hpp"
#include "perfboard/kicad/ExistingTracks.hpp"
#include "perfboard/kicad/ModelBuilder.hpp"
#include "perfboard/kicad/TrackData.hpp"

#include <array>
#include <cstdint>
#include <gtest/gtest.h>
#include <string>
#include <vector>

namespace {

using namespace perfboard::kicad;
using perfboard::core::Nm;

// A made-up track on F.Cu and a made-up through via of the board's first net with a name.
struct Pieces
{
    BoardLoader loaded{perfboard::test_boards::FindTestBoard("multichannel_mixer-unrouted").path};
    std::string net = BuildModel(loaded.GetBoard()).model.GetDesignConst().netNames.at(1);

    [[nodiscard]] TrackData Track(const std::int64_t xNm) const
    {
        TrackData track;
        track.net = net;
        track.start = {Nm(xNm), Nm(50'000'000)};
        track.end = {Nm(xNm + 2'000'000), Nm(50'000'000)};
        track.width = Nm(200'000);
        return track; // layer 0: F.Cu
    }

    [[nodiscard]] TrackData Via(const std::int64_t xNm) const
    {
        TrackData via;
        via.kind = TrackKind::k_Via;
        via.net = net;
        via.start = {Nm(xNm), Nm(50'000'000)};
        via.end = via.start;
        via.width = Nm(600'000);
        via.drill = Nm(300'000);
        via.endLayer = 2; // B.Cu
        return via;
    }
};

TEST(DetailRouterLoadTest, LoadedPiecesAreDrawnCopper)
{
    Pieces made;
    DetailRouter router(made.loaded.GetBoard(), ExistingTracks::k_Clear);
    ASSERT_TRUE(router.CollectTracks().empty());
    const std::array<TrackData, 2> pieces = {made.Track(40'000'000), made.Via(42'000'000)};
    router.LoadCopper(pieces);
    const std::vector<TrackData> once = router.CollectTracks();
    ASSERT_EQ(once.size(), 2U);
    EXPECT_NE(std::ranges::find(once, pieces[0]), once.end());
    EXPECT_NE(std::ranges::find(once, pieces[1]), once.end());

    // Save and Restore treat them as any drawn copper.
    DrawSnapshot saved = router.Save();
    const std::array<TrackData, 1> more = {made.Track(60'000'000)};
    router.LoadCopper(more);
    EXPECT_EQ(router.CollectTracks().size(), 3U);
    router.Restore(std::move(saved));
    EXPECT_EQ(router.CollectTracks(), once);
}

TEST(DetailRouterLoadTest, ABadPieceIsRefusedAndThePiecesBeforeItStay)
{
    Pieces made;
    DetailRouter router(made.loaded.GetBoard(), ExistingTracks::k_Clear);
    TrackData noSuchNet = made.Track(60'000'000);
    noSuchNet.net = "no such net on this board";
    TrackData noLength = made.Track(60'000'000);
    noLength.end = noLength.start;
    for (const TrackData& bad : {noSuchNet, noLength}) {
        const std::array<TrackData, 2> pieces = {made.Track(40'000'000), bad};
        try {
            router.LoadCopper(pieces);
            ADD_FAILURE() << "a bad piece was loaded";
        } catch (const perfboard::core::EngineException& error) {
            EXPECT_EQ(error.GetCode(), perfboard::core::ErrorCode::k_InvalidArgument);
            EXPECT_NE(std::string(error.what()).find("load copper"), std::string::npos);
        }
    }
    EXPECT_EQ(router.CollectTracks().size(), 2U); // the good piece of each of the two loads
}

} // namespace
