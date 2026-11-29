// M7-T12f: which pads are tight (solvers::FindTightPads, the M7 plan's "M7-T12f rule"), on small hand-made
// boards: two pads of different nets closer than one track with its clearance on both sides are both tight;
// further apart, neither; one net's pads never make each other tight; a pad with no net makes its neighbour
// tight but is never tight itself; pads on different layers don't count.

#include "perfboard/solvers/PadAccess.hpp"

#include "HandBoards.hpp"
#include "perfboard/model/BoardBuilder.hpp"

#include <cstddef>
#include <cstdint>
#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <vector>

namespace {

using perfboard::core::Nm;
using namespace perfboard::model;
using namespace perfboard::solvers;
using perfboard::solvers::test::Mm;
using perfboard::solvers::test::MmBox;

constexpr std::uint64_t k_front = 0b1;  // F.Cu
constexpr std::uint64_t k_back = 0b100; // B.Cu

// Two one-pad parts on a 20 x 10 mm board, at x = 10 mm and x = 10 mm + `pitchMm`, y = 5 mm, on the given
// nets (nothing: no net); each pad's copper 0.4 mm square. Nets N0 and N1 have 0.2 mm tracks with 0.2 mm
// clearance, so a track needs a 0.6 mm gap.
struct TwoPads
{
    double pitchMm = 1.0;
    std::optional<std::uint32_t> firstNet = 0;
    std::optional<std::uint32_t> secondNet = 1;
    std::uint64_t secondLayers = k_front;

    [[nodiscard]] std::vector<std::uint8_t> Tight() const
    {
        BoardBuilder builder({"N0", "N1"});
        builder.SetOutlineBox(MmBox(0, 0, 20, 10));
        const auto add = [&builder](const std::string& name, const double x,
                                    const std::optional<std::uint32_t> net) {
            const PartIndex part = builder.AddPart(perfboard::solvers::test::Part(name, x, 5.0, 1.0, 1.0));
            builder.AddPad(
                {part, Mm(0, 0), net ? std::optional(NetIndex{*net}) : std::nullopt, std::nullopt});
        };
        add("A", 10.0, firstNet);
        add("B", 10.0 + pitchMm, secondNet);
        const Board board = builder.Build();
        RoutingFacts facts;
        facts.padLibCopper.assign(board.PadCount(), MmBox(-0.2, -0.2, 0.2, 0.2));
        facts.padCopperLayers = {k_front, secondLayers};
        facts.copperLayers = {{0, "F.Cu", false}, {2, "B.Cu", false}};
        facts.minimums.clearance = Nm(200'000);
        facts.minimums.trackWidth = Nm(200'000);
        NetSizes sizes;
        sizes.trackWidth = Nm(200'000);
        sizes.clearance = Nm(200'000);
        sizes.viaDiameter = Nm(600'000);
        sizes.viaDrill = Nm(300'000);
        facts.netSizes.assign(board.NetCount() * 2, sizes);
        facts.netTrackLayers.assign(board.NetCount(), k_front | k_back);
        facts.netCanHaveVias.assign(board.NetCount(), 1);
        return FindTightPads(board, facts);
    }
};

// Pads on one-pad parts of a 20 x 10 mm board, all on F.Cu, with the same sizes as TwoPads.
struct PadSpec
{
    double xMm = 0.0;
    double yMm = 0.0;
    std::optional<std::uint32_t> net;
    Box copper; // in the part's own frame
    double angleDegrees = 0.0;
};

std::vector<std::uint8_t> TightOf(const std::vector<PadSpec>& specs)
{
    BoardBuilder builder({"N0", "N1"});
    builder.SetOutlineBox(MmBox(0, 0, 20, 10));
    for (std::size_t i = 0; i < specs.size(); ++i) {
        PartInput part =
            perfboard::solvers::test::Part("P" + std::to_string(i), specs[i].xMm, specs[i].yMm, 0.2, 0.2);
        part.pose.angleDegrees = specs[i].angleDegrees;
        std::optional<NetIndex> net;
        if (const std::optional<std::uint32_t> number = specs[i].net) {
            net = NetIndex{*number};
        }
        builder.AddPad({builder.AddPart(part), Mm(0, 0), net, std::nullopt});
    }
    const Board board = builder.Build();
    RoutingFacts facts;
    for (const PadSpec& spec : specs) {
        facts.padLibCopper.push_back(spec.copper);
    }
    facts.padCopperLayers.assign(board.PadCount(), k_front);
    facts.copperLayers = {{0, "F.Cu", false}, {2, "B.Cu", false}};
    facts.minimums.clearance = Nm(200'000);
    facts.minimums.trackWidth = Nm(200'000);
    NetSizes sizes;
    sizes.trackWidth = Nm(200'000);
    sizes.clearance = Nm(200'000);
    facts.netSizes.assign(board.NetCount() * 2, sizes);
    facts.netTrackLayers.assign(board.NetCount(), k_front | k_back);
    facts.netCanHaveVias.assign(board.NetCount(), 1);
    return FindTightPads(board, facts);
}

} // namespace

TEST(PadAccessTest, TwoNetsCloserThanATrackAreBothTight)
{
    // Centres 0.8 mm apart, copper 0.4 mm wide: a 0.4 mm gap, less than the 0.6 mm a track needs.
    EXPECT_EQ(TwoPads{.pitchMm = 0.8}.Tight(), (std::vector<std::uint8_t>{1, 1}));
}

TEST(PadAccessTest, ATracksRoomBetweenThemLeavesNeitherTight)
{
    // Centres 1.0 mm apart: a 0.6 mm gap, just enough.
    EXPECT_EQ(TwoPads{.pitchMm = 1.0}.Tight(), (std::vector<std::uint8_t>{0, 0}));
}

TEST(PadAccessTest, OneNetsPadsNeverMakeEachOtherTight)
{
    EXPECT_EQ((TwoPads{.pitchMm = 0.8, .firstNet = 0, .secondNet = 0}.Tight()),
              (std::vector<std::uint8_t>{0, 0}));
}

TEST(PadAccessTest, APadWithNoNetMakesItsNeighbourTightButIsNeverTight)
{
    EXPECT_EQ((TwoPads{.pitchMm = 0.8, .firstNet = 0, .secondNet = std::nullopt}.Tight()),
              (std::vector<std::uint8_t>{1, 0}));
}

TEST(PadAccessTest, PadsOnDifferentLayersDontCount)
{
    EXPECT_EQ((TwoPads{.pitchMm = 0.8, .secondLayers = k_back}.Tight()), (std::vector<std::uint8_t>{0, 0}));
}

TEST(PadAccessTest, TheSweepFindsEveryNearPadAndNoFarOne)
{
    // A long pad of net 0 (3 mm along x) with two net-1 pads beside it, one near each end (0.2 mm gaps across
    // y), and a third net-1 pad far to the right: the first three are tight, the far one is not.
    const Box small = MmBox(-0.2, -0.2, 0.2, 0.2);
    EXPECT_EQ(TightOf({{10.0, 5.0, 0, MmBox(-1.5, -0.2, 1.5, 0.2)},
                       {9.0, 5.6, 1, small},
                       {11.0, 5.6, 1, small},
                       {16.0, 5.0, 1, small}}),
              (std::vector<std::uint8_t>{1, 1, 1, 0}));
}

TEST(PadAccessTest, ADiagonalPairCountsTheCornerDistance)
{
    // Gaps of 0.4 mm along x and along y, each below the 0.6 mm a track needs: corners 0.57 mm apart, tight.
    const Box small = MmBox(-0.2, -0.2, 0.2, 0.2);
    EXPECT_EQ(TightOf({{10.0, 5.0, 0, small}, {10.8, 5.8, 1, small}}), (std::vector<std::uint8_t>{1, 1}));
    // Gaps of 0.45 mm each way: corners 0.64 mm apart, enough.
    EXPECT_EQ(TightOf({{10.0, 5.0, 0, small}, {10.85, 5.85, 1, small}}), (std::vector<std::uint8_t>{0, 0}));
}

TEST(PadAccessTest, APartsTurnIsApplied)
{
    // A tall pad (0.2 x 1.0 mm) turned 90 degrees lies along x: its end is 0.4 mm from the next pad, so both
    // are tight; unturned, it is 0.8 mm away and neither is.
    const Box tall = MmBox(-0.1, -0.5, 0.1, 0.5);
    const Box small = MmBox(-0.1, -0.1, 0.1, 0.1);
    EXPECT_EQ(TightOf({{10.0, 5.0, 0, tall, 90.0}, {11.0, 5.0, 1, small}}),
              (std::vector<std::uint8_t>{1, 1}));
    EXPECT_EQ(TightOf({{10.0, 5.0, 0, tall, 0.0}, {11.0, 5.0, 1, small}}), (std::vector<std::uint8_t>{0, 0}));
}
