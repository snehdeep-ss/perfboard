// The pads a pour of their own net joins by a thermal relief, and which of them are starved (M7b-T10b,
// kicad::ReadThermalJoins and kicad::FindStarvedPads), on four of KiCad's demo boards as shipped:
// - FindStarvedPads names exactly the pads and layers a full DRC reports as `starved_thermal`, with KiCad's
// own
//   counts (its message), and neither call changes the board (its fingerprint);
// - the joins come in the model's pad order, then the layers, each once, and twice the same;
// - C2's two pads on multichannel join their pours with the pours' values;
// - how many joins each board has and what the two calls cost, printed.
// The check on a board Loom routed (one starved pad) is the kernel's: LoomThermalJoinsTest.cpp.
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/ThermalJoins.hpp"

#include "perfboard/kicad/BoardFingerprint.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/ModelBuilder.hpp"

#include <algorithm>
#include <chrono>
#include <cstdint>
#include <filesystem>
#include <format>
#include <gtest/gtest.h>
#include <iostream>
#include <map>
#include <optional>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace {

using namespace perfboard;
using core::Nm;

struct DemoBoard
{
    std::string name;
    std::filesystem::path path; // under third_party/kicad/demos
};

void PrintTo(const DemoBoard& board, std::ostream* out)
{
    *out << board.name;
}

std::filesystem::path Demo(const std::string& relative)
{
    return std::filesystem::path(PERFBOARD_REPO_ROOT) / "third_party/kicad/demos" / relative;
}

double MsSince(const std::chrono::steady_clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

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

// The full DRC's starved_thermal findings, each with its message.
std::map<Finding, std::string> DrcStarved(BOARD& board)
{
    const kicad::BoardInspector::DrcResult drc = kicad::BoardInspector(board).RunFullDrc();
    EXPECT_TRUE(drc.failure.empty()) << drc.failure;
    std::map<Finding, std::string> found;
    for (const kicad::BoardInspector::DrcViolation& violation : drc.violations) {
        if (violation.type == "starved_thermal") {
            // KiCad names the pour and the pad: `items` holds both, in ID order (B441).
            EXPECT_EQ(violation.items.size(), 2U) << violation.message;
            if (violation.items.size() == 2) {
                found[FindingOf(violation.items[0].id, violation.items[1].id, violation.layer)] =
                    violation.message;
            }
        }
    }
    return found;
}

// The model's pad `number` of the part `refdes`.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): refdes, then pad number, as KiCad says them
std::optional<model::PadIndex> FindPad(const model::Board& model, const std::string& refdes,
                                       const std::string& number)
{
    for (const std::uint32_t part : model.FindPartsByRefdes(refdes)) {
        const model::PadIndex first = model.GetFirstPad(model::PartIndex{part});
        for (std::uint32_t k = 0; k < model.GetPadCount(model::PartIndex{part}); ++k) {
            if (model.GetDesignConst().padNumbers.at(first.value + k) == number) {
                return model::PadIndex{first.value + k};
            }
        }
    }
    return std::nullopt;
}

class ThermalJoinsTest : public ::testing::TestWithParam<DemoBoard>
{
};

TEST_P(ThermalJoinsTest, StarvedPadsAreTheDrcsAndNothingChanges)
{
    kicad::BoardLoader loaded(GetParam().path);
    BOARD& board = loaded.GetBoard();
    const model::Board model = kicad::BuildModel(board).model;
    const kicad::BoardFingerprint before = kicad::ComputeBoardFingerprint(board);

    const auto readStart = std::chrono::steady_clock::now();
    const std::vector<kicad::ThermalJoin> joins = kicad::ReadThermalJoins(board, model);
    const double readMs = MsSince(readStart);
    const auto findStart = std::chrono::steady_clock::now();
    const std::vector<kicad::StarvedPad> starved = kicad::FindStarvedPads(board, model, joins);
    const double findMs = MsSince(findStart);
    EXPECT_EQ(kicad::ComputeBoardFingerprint(board), before);
    EXPECT_EQ(kicad::ReadThermalJoins(board, model), joins);
    EXPECT_EQ(kicad::FindStarvedPads(board, model, joins), starved);

    // The model's pad order, then the layers ascending, each once.
    for (std::size_t i = 1; i < joins.size(); ++i) {
        EXPECT_LT(std::pair(joins[i - 1].pad.value, joins[i - 1].layer),
                  std::pair(joins[i].pad.value, joins[i].layer))
            << "join " << i;
    }
    std::int64_t pads = 0;
    for (std::size_t i = 0; i < joins.size(); ++i) {
        pads += i == 0 || joins[i].pad != joins[i - 1].pad ? 1 : 0;
    }

    // The same findings as the full DRC, with KiCad's own counts.
    const std::map<Finding, std::string> drc = DrcStarved(board);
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
    }
    std::cout << "[ thermal ] " << GetParam().name << ": " << joins.size() << " joins on " << pads << " of "
              << model.PadCount() << " pads; read " << readMs << " ms, starved check " << findMs
              << " ms; starved " << starved.size() << " (the DRC " << drc.size() << ")\n";
}

INSTANTIATE_TEST_SUITE_P(
    Demos, ThermalJoinsTest,
    ::testing::Values(DemoBoard{"multichannel", Demo("multichannel/multichannel_mixer.kicad_pcb")},
                      DemoBoard{"kitdevcoldfire",
                                Demo("kit-dev-coldfire-xilinx_5213/kit-dev-coldfire-xilinx_5213.kicad_pcb")},
                      DemoBoard{"OneAirMax", Demo("openair-max/One-Air-Max.kicad_pcb")},
                      DemoBoard{"picprogrammer", Demo("pic_programmer/pic_programmer.kicad_pcb")}),
    [](const ::testing::TestParamInfo<DemoBoard>& board) { return board.param.name; });

// One-Air-Max has no pad joined to a pour by a thermal relief: the repair never runs on it (the T10b rule,
// point 1).
TEST(ThermalJoins, OneAirMaxHasNone)
{
    kicad::BoardLoader loaded(Demo("openair-max/One-Air-Max.kicad_pcb"));
    const model::Board model = kicad::BuildModel(loaded.GetBoard()).model;
    EXPECT_TRUE(kicad::ReadThermalJoins(loaded.GetBoard(), model).empty());
}

// C2 on multichannel (two round through-hole pads): pad 1 (vbias; the pad Loom 2.0 starves) joins the vbias
// pour, which is on F.Cu only; pad 2 (GND) joins the GND pours on both layers. Each pour: thermal gap 0.5 mm,
// smallest width 0.25 mm, its own clearance 0.3 mm (the board's least), 2 spokes asked.
TEST(ThermalJoins, MultichannelC2sPadsJoinTheirPours)
{
    kicad::BoardLoader loaded(Demo("multichannel/multichannel_mixer.kicad_pcb"));
    const model::Board model = kicad::BuildModel(loaded.GetBoard()).model;
    const std::optional<model::PadIndex> vbias = FindPad(model, "C2", "1");
    const std::optional<model::PadIndex> ground = FindPad(model, "C2", "2");
    ASSERT_TRUE(vbias.has_value() && ground.has_value());
    std::vector<kicad::ThermalJoin> c2;
    for (const kicad::ThermalJoin& join : kicad::ReadThermalJoins(loaded.GetBoard(), model)) {
        if (join.pad == vbias || join.pad == ground) {
            c2.push_back(join);
        }
    }
    constexpr std::int32_t k_frontCopper = 0; // KiCad's F_Cu
    constexpr std::int32_t k_backCopper = 2;  // KiCad's B_Cu
    const model::PadIndex one = vbias.value_or(model::PadIndex{});
    const model::PadIndex two = ground.value_or(model::PadIndex{});
    EXPECT_EQ(c2, (std::vector<kicad::ThermalJoin>{
                      {one, k_frontCopper, Nm(500'000), Nm(250'000), Nm(300'000), 2},
                      {two, k_frontCopper, Nm(500'000), Nm(250'000), Nm(300'000), 2},
                      {two, k_backCopper, Nm(500'000), Nm(250'000), Nm(300'000), 2},
                  }));
}

} // namespace
