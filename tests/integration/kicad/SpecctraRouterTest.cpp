// D1-T13's router on real boards: Freerouting in its box, the board never changed by it, nothing left in the
// engine's folders after it, a missing launcher, a time limit and a cancel (D1 exit check 15). The routed
// board is ecc83 as KiCad ships it, small and already routed by hand, so Freerouting finishes in about 5 s:
// the session it gives back holds every wire, and the import takes it. scripts/smoke.sh routes multichannel
// through `run`.
//
// scripts/test.sh fetches the pinned Freerouting first (scripts/get-freerouting.sh); without it these tests
// fail.

// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/SpecctraRouter.hpp"

#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardFingerprint.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/ScratchFolder.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <gtest/gtest.h>
#include <iostream>
#include <string>
#include <thread>

namespace {

using perfboard::kicad::BoardEditor;
using perfboard::kicad::BoardFingerprint;
using perfboard::kicad::BoardLoader;
using perfboard::kicad::ComputeBoardFingerprint;
using perfboard::kicad::ExistingTracks;
using perfboard::kicad::RouterOutcome;
using perfboard::kicad::RouterResult;
using perfboard::kicad::RouterSettings;
using perfboard::kicad::RoutingResult;
using perfboard::kicad::RunFreerouting;
using perfboard::kicad::ScratchFolder;

// The jar scripts/get-freerouting.sh pins.
constexpr const char* k_jarSha256 = "fe18562b1ab85fa12d67ac04708b8b58ee490feb697182b7a5ee4483338efe04";

// The repo root (tests/integration/CMakeLists.txt defines the macro).
const std::filesystem::path& RepoRootConst()
{
    static const std::filesystem::path root(PERFBOARD_REPO_ROOT);
    return root;
}

std::filesystem::path Demo(const std::string& relative)
{
    return RepoRootConst() / "third_party/kicad/demos" / relative;
}

// ecc83 ships fully routed, so these route it from an empty board unless a test says otherwise.
RouterSettings Settings(const ExistingTracks existing = ExistingTracks::k_Clear)
{
    RouterSettings settings;
    settings.launcher = perfboard::kicad::FreeroutingIn(RepoRootConst() / "build/tools");
    settings.timeLimitMs = 120'000; // a safety stop only
    settings.existing = existing;
    return settings;
}

// Every job folder is gone once its run ends.
bool IsJobFolderGone()
{
    const std::filesystem::path folder = ScratchFolder::ProcessFolder("route-jobs");
    return !std::filesystem::exists(folder) || std::filesystem::is_empty(folder);
}

TEST(SpecctraRouter, RoutesWithoutChangingTheBoardAndTheImportTakesIt)
{
    BoardLoader loaded(Demo("ecc83/ecc83-pp.kicad_pcb"));
    const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());

    const RouterResult routed = RunFreerouting(loaded.GetBoard(), Settings());
    ASSERT_EQ(routed.outcome, RouterOutcome::k_Routed) << routed.message;
    EXPECT_TRUE(routed.message.empty());
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad); // the export leaves no trace
    EXPECT_TRUE(IsJobFolderGone());
    EXPECT_EQ(routed.run.router, "freerouting");
    EXPECT_EQ(routed.run.version, "2.5.0");
    EXPECT_EQ(routed.run.binarySha256, k_jarSha256);
    EXPECT_EQ(routed.run.dsnSha256.size(), 64U);
    EXPECT_EQ(routed.run.outputSha256.size(), 64U);
    EXPECT_NE(routed.sessionText.find("(routes"), std::string::npos);
    ASSERT_FALSE(routed.run.dsnEdits.empty());
    EXPECT_NE(routed.run.dsnEdits.front().find("widths raised"), std::string::npos);
    std::cout << "[ router ] ecc83: export " << routed.exportMs << " ms, Freerouting " << routed.routerMs
              << " ms, session " << routed.sessionText.size() << " bytes\n";

    BoardEditor editor(loaded.GetBoard());
    const RoutingResult imported =
        editor.ImportRouting(routed.sessionText, atLoad.hash, 1, routed.run.existing);
    EXPECT_GT(imported.createdItems, 0);
}

// D1-T14: kept tracks go over as fixed wiring and stay out of the session: the export unlocks them again
// (the board is unchanged after it), and the import removes none of them.
TEST(SpecctraRouter, KeptTracksComeThroughUntouched)
{
    BoardLoader loaded(Demo("ecc83/ecc83-pp.kicad_pcb"));
    const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());
    const RouterResult routed = RunFreerouting(loaded.GetBoard(), Settings(ExistingTracks::k_Keep));
    ASSERT_EQ(routed.outcome, RouterOutcome::k_Routed) << routed.message;
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad); // every lock taken off again
    EXPECT_EQ(routed.run.existing, ExistingTracks::k_Keep);
    BoardEditor editor(loaded.GetBoard());
    const RoutingResult imported =
        editor.ImportRouting(routed.sessionText, atLoad.hash, 1, routed.run.existing);
    EXPECT_EQ(imported.removedItems, 0);
    EXPECT_GT(imported.metrics.routedLength.GetValue(), 0); // the board's own tracks are all still there
}

TEST(SpecctraRouter, MissingLauncherIsUnavailable)
{
    BoardLoader loaded(Demo("ecc83/ecc83-pp.kicad_pcb"));
    RouterSettings settings = Settings();
    settings.launcher = RepoRootConst() / "build/tools/no-such-router/bin/freerouting";
    const RouterResult result = RunFreerouting(loaded.GetBoard(), settings);
    EXPECT_EQ(result.outcome, RouterOutcome::k_Unavailable);
    EXPECT_NE(result.message.find("no Freerouting at"), std::string::npos);
    EXPECT_TRUE(result.sessionText.empty());
}

// The unrouted demo has 148 connections to route (22 s in D1-T2): stopped long before.
TEST(SpecctraRouter, TimeLimitStopsItAndLeavesNothing)
{
    BoardLoader loaded(Demo("multichannel/multichannel_mixer-unrouted.kicad_pcb"));
    const BoardFingerprint atLoad = ComputeBoardFingerprint(loaded.GetBoard());
    RouterSettings settings = Settings();
    settings.timeLimitMs = 1500;
    const RouterResult result = RunFreerouting(loaded.GetBoard(), settings);
    EXPECT_EQ(result.outcome, RouterOutcome::k_TimedOut) << result.message;
    EXPECT_TRUE(result.sessionText.empty());
    EXPECT_LT(result.routerMs, 5000.0);
    EXPECT_EQ(ComputeBoardFingerprint(loaded.GetBoard()), atLoad);
    EXPECT_TRUE(IsJobFolderGone());
}

TEST(SpecctraRouter, CancelStopsIt)
{
    BoardLoader loaded(Demo("multichannel/multichannel_mixer-unrouted.kicad_pcb"));
    std::atomic<bool> cancel{false};
    const std::jthread canceller([&cancel] {
        std::this_thread::sleep_for(std::chrono::milliseconds(1000));
        cancel = true;
    });
    const RouterResult result = RunFreerouting(loaded.GetBoard(), Settings(), &cancel);
    EXPECT_EQ(result.outcome, RouterOutcome::k_Cancelled) << result.message;
    EXPECT_TRUE(result.sessionText.empty());
    EXPECT_TRUE(IsJobFolderGone());
}

} // namespace
