// FindStarvedPads after a route (M7b-T10b, the T10b rule's point 2), long tier: Loom 2.0 routes
// multichannel's engineer's placement (the recorded route of SessionRouteTest.cpp), the import refills the
// pours, and kicad::FindStarvedPads names exactly the pads and layers a full DRC reports as
// `starved_thermal`, with KiCad's own counts in its message. Today that is one: C2's pad 1 (net vbias) on
// F.Cu, which asks for 2 spokes and gets 1 (the T8b note's base row; its "isolated island" came only with the
// spokes kept free). Neither call changes the board. Then the route is undone.
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kernel/RouteRequest.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/ThermalJoins.hpp"
#include "perfboard/model/Digest.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <gtest/gtest.h>
#include <iostream>
#include <map>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {

using namespace perfboard;
using namespace perfboard::kernel;

// A starved finding as a DRC finding names it: its two items' IDs in ID order, and the layer.
using Finding = std::tuple<std::string, std::string, int>;

Finding FindingOf(std::string a, std::string b, const int layer)
{
    if (b < a) {
        std::swap(a, b);
    }
    return {std::move(a), std::move(b), layer};
}

// What KiCad's message says for this count (drc_test_provider_zone_connections.cpp, lines 290 and 297).
std::string MessagePart(const kicad::StarvedPad& pad)
{
    return pad.IsOnIsland() ? std::format("{} spokes connected to isolated island", pad.spokesOnIsland)
                            : std::format("spoke count {}; actual {}", pad.spokesAsked, pad.spokesFound);
}

double MsSince(const std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

TEST(LoomThermalLong, StarvedPadsAfterLoomsRouteAreTheDrcs)
{
    SessionOptions options{"test", "test", /* shouldFingerprintEntries */ true};
    options.isRepairingThermals =
        false; // the drawing as the passes left it: the repair would end the finding
    options.routerLauncher =
        std::filesystem::path(PERFBOARD_REPO_ROOT) / "build/tools/no-such-router/bin/freerouting";
    Session session(std::filesystem::path(PERFBOARD_REPO_ROOT) /
                        "third_party/kicad/demos/multichannel/multichannel_mixer.kicad_pcb",
                    options);
    const std::uint64_t modelAtLoad = model::Digest(session.GetModelConst());
    // The joins are read on the board as loaded, as the kernel will (pads and pours don't move in a route).
    const std::vector<kicad::ThermalJoin> joins =
        kicad::ReadThermalJoins(session.GetBoardForTests(), session.GetModelConst());
    ASSERT_FALSE(joins.empty());

    RouteRequest request;
    request.expectRevision = 0;
    request.intent = "route the control with Loom";
    request.timeBudgetMs = 120'000;
    request.clearExisting = true;
    request.router = k_loomName;
    const RouteResult routed = session.Route(request);
    ASSERT_TRUE(routed.apply.isCommitted) << routed.apply.transactionError.value_or(ErrorInfo{}).message;
    // The recorded route (SessionRouteTest.cpp): another hash means the route changed, and so may the count.
    // Recorded anew by M7b-T14's pick (the search's via price 12 mm, the take-out price 0).
    EXPECT_EQ(routed.report.value_or(RouteReport{}).run.outputSha256,
              "45562070c8edfc9765363793427ec1eea33f74d6390dd00e621c4790fb5adcaa");

    const kicad::BoardFingerprint routedPrint = session.ComputeFingerprint();
    const auto start = std::chrono::steady_clock::now();
    const std::vector<kicad::StarvedPad> starved =
        kicad::FindStarvedPads(session.GetBoardForTests(), session.GetModelConst(), joins);
    const double findMs = MsSince(start);
    EXPECT_EQ(session.ComputeFingerprint(), routedPrint);

    std::map<Finding, std::string> drc;
    const kicad::BoardInspector::DrcResult result = session.RunDrc();
    ASSERT_TRUE(result.failure.empty()) << result.failure;
    for (const kicad::BoardInspector::DrcViolation& violation : result.violations) {
        if (violation.type == "starved_thermal") {
            // KiCad names the pour and the pad: `items` holds both, in ID order (B441).
            EXPECT_EQ(violation.items.size(), 2U) << violation.message;
            if (violation.items.size() == 2) {
                drc[FindingOf(violation.items[0].id, violation.items[1].id, violation.layer)] =
                    violation.items[0].refdes + violation.items[1].refdes + " " + violation.message;
            }
        }
    }
    std::map<Finding, std::string> ours;
    for (const kicad::StarvedPad& pad : starved) {
        ours[FindingOf(pad.padId, pad.pourId, pad.layer)] = MessagePart(pad);
    }
    ASSERT_EQ(ours.size(), starved.size()) << "a pad and layer twice";
    EXPECT_EQ(ours.size(), drc.size());
    for (const auto& [finding, message] : drc) {
        const auto mine = ours.find(finding);
        ASSERT_NE(mine, ours.end()) << "the DRC's finding is missed: " << message;
        EXPECT_NE(message.find(mine->second), std::string::npos) << message << " / ours: " << mine->second;
        std::cout << "[ thermal ] multichannel routed by Loom: the DRC: " << message
                  << "; ours: " << mine->second << "\n";
    }
    std::cout << "[ thermal ] multichannel routed by Loom: " << joins.size() << " joins, starved "
              << starved.size() << " (the DRC " << drc.size() << "), starved check " << findMs << " ms\n";
    // Today exactly one: C2's pad 1 (vbias) on F.Cu (KiCad's layer 0), 1 spoke of 2, none to an island.
    ASSERT_EQ(starved.size(), 1U);
    const model::Board& built = session.GetModelConst();
    EXPECT_EQ(built.GetDesignConst().partRefdes.at(built.GetPart(starved.front().pad).value), "C2");
    EXPECT_EQ(built.GetDesignConst().padNumbers.at(starved.front().pad.value), "1");
    EXPECT_EQ(starved.front().layer, 0);
    EXPECT_EQ(starved.front().spokesAsked, 2);
    EXPECT_EQ(starved.front().spokesFound, 1);
    EXPECT_FALSE(starved.front().IsOnIsland());

    ASSERT_TRUE(session.Undo(0, "take the route back").isCommitted);
    EXPECT_EQ(session.ComputeFingerprint(), session.GetHeaderConst().loadFingerprint);
    EXPECT_EQ(model::Digest(session.GetModelConst()), modelAtLoad);
}

} // namespace
