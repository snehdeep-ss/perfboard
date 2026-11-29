// L1-F1 (BACKLOG B491): a routing undo (BoardEditor::RestoreRouting) gives every item it puts back the net it
// had before the edit, and counts a net it can't put back.
//
// - multichannel-unrouted has four vias of the net `vbias` with no track on them. An import that clears the
//   board's copper takes them off and refills the pours, so GND floods their places. The undo puts them back
//   while those fills are still on the board, and KiCad gives each the GND of the copper it touches; before
//   L1-F1 nothing put `vbias` back. A trial (an import undone, as the router's checks make one) on top of the
//   cleared board comes first, as in a route.
// The count of a net the undo can't put back has no test of its own: a board that makes KiCad leave another
// net is not found yet (BACKLOG B771; ecc83 with one segment's net changed in its file is not one: KiCad
// keeps the file's net, and the undo is exact).
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardFingerprint.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/TrackData.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <gtest/gtest.h>
#include <string>

namespace {

using perfboard::kicad::BoardEditor;
using perfboard::kicad::BoardFingerprint;
using perfboard::kicad::BoardLoader;
using perfboard::kicad::ComputeBoardFingerprint;
using perfboard::kicad::ExistingTracks;
using perfboard::kicad::RoutingResult;
using perfboard::kicad::TrackData;
using perfboard::kicad::TrackKind;

std::filesystem::path Demo(const std::string& path)
{
    return std::filesystem::path(PERFBOARD_REPO_ROOT) / "third_party/kicad/demos" / path;
}

std::int64_t ViasOfNet(const BoardEditor& editor, const std::string& net)
{
    const std::vector<TrackData> tracks = editor.ListTracks();
    return std::ranges::count_if(tracks, [&net](const TrackData& track) {
        return track.kind == TrackKind::k_Via && track.net == net;
    });
}

void ExpectExact(const RoutingResult& restored, const char* what)
{
    EXPECT_EQ(restored.netsNotRestored, 0) << what;
    EXPECT_EQ(restored.overrideMismatches, 0) << what;
    EXPECT_EQ(restored.fillDigestMismatches, 0) << what;
}

TEST(RestoreNetsTest, TheStrayViasComeBackWithTheirOwnNetThroughUndoRedoUndo)
{
    BoardLoader loaded(Demo("multichannel/multichannel_mixer-unrouted.kicad_pcb"));
    BoardEditor editor(loaded.GetBoard());
    const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());
    const std::int64_t vbiasVias = ViasOfNet(editor, "vbias");
    ASSERT_GE(vbiasVias, 4) << "the board's stray vbias vias";

    // The board's copper cleared (nothing drawn: the import is only the clearing and the refill).
    const RoutingResult cleared = editor.ImportTracks({}, atLoad.hash, 1, ExistingTracks::k_Clear);
    ASSERT_GT(cleared.removedItems, 0);
    EXPECT_EQ(ViasOfNet(editor, "vbias"), 0);
    const BoardFingerprint routed = ComputeBoardFingerprint(loaded.GetBoard());
    // A trial on top, undone.
    const RoutingResult trial = editor.ImportTracks({}, atLoad.hash, 2, ExistingTracks::k_Clear);
    ExpectExact(editor.RestoreRouting(trial.record), "the trial's undo");
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), routed);

    const RoutingResult undone = editor.RestoreRouting(cleared.record);
    ExpectExact(undone, "the undo");
    EXPECT_EQ(ViasOfNet(editor, "vbias"), vbiasVias);
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad);

    const RoutingResult redone = editor.RestoreRouting(undone.record);
    ExpectExact(redone, "the redo");
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), routed);

    ExpectExact(editor.RestoreRouting(redone.record), "the second undo");
    EXPECT_EQ(ViasOfNet(editor, "vbias"), vbiasVias);
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad);
}

} // namespace
