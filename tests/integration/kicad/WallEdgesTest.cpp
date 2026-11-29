// The walls' clearances against KiCad's router's own check (M7b-T7, the review's probes made tests). At each
// wall's edge, pieces a few nm either side of where our exact check (solvers::CheckPiece) flips are given to
// KiCad's router's check (the cross-check, each piece alone against the board) and to ours: KiCad never
// refuses a piece for the board's own items that ours accepts. In every test run: the walls with their own
// clearance above every net's (CM5's module holes, tinytapeout's fiducials); with smoke (LONG): every wall of
// the core and extended boards. And on every corpus board, no pad's own net is refused at the pad's own
// anchor where KiCad's router allows it (a net tie's copper lies on its pads: tinytapeout's JP and NT parts),
// but where a pad's or footprint's own clearance is below the net's: there KiCad allows less, and the search
// keeps its own rule (the larger stays; counted and printed).
//
// License: GPL-3.0-or-later (links KiCad).

#include "TestBoards.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/LoomCrossCheck.hpp"
#include "perfboard/kicad/ModelBuilder.hpp"
#include "perfboard/kicad/RoutingReader.hpp"
#include "perfboard/kicad/RoutingWallsReader.hpp"
#include "perfboard/kicad/TrackData.hpp"
#include "perfboard/model/RoutingWalls.hpp"
#include "perfboard/solvers/WallShapes.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <gtest/gtest.h>
#include <iostream>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace perfboard;
using core::Nm;
using test_boards::TestBoard;

// A board loaded with its model, facts and walls.
struct Loaded
{
    explicit Loaded(const std::string& path)
        : board(path), model(kicad::BuildModel(board.GetBoard()).model),
          facts(kicad::ReadRouting(board.GetBoard(), model)),
          walls(kicad::ReadRoutingWalls(board.GetBoard(), model, facts))
    {
    }

    kicad::BoardLoader board;
    model::Board model;
    model::RoutingFacts facts;
    model::RoutingWalls walls;
};

kicad::TrackData TrackOf(const solvers::WallPiece& piece, const Loaded& loaded)
{
    kicad::TrackData track;
    const bool isVia = piece.kind == solvers::PieceKind::k_Via;
    track.kind = isVia ? kicad::TrackKind::k_Via : kicad::TrackKind::k_Segment;
    track.net = loaded.model.GetDesignConst().netNames[piece.net.value];
    track.layer =
        isVia ? loaded.facts.copperLayers.front().number : loaded.facts.copperLayers[piece.layer].number;
    track.endLayer = isVia ? loaded.facts.copperLayers.back().number : track.layer;
    track.start = {piece.a.x, piece.a.y};
    track.end = {piece.b.x, piece.b.y};
    track.width = piece.widthNm;
    track.drill = piece.drillNm;
    return track;
}

bool IsBoardItem(const kicad::PieceHit& hit)
{
    return !hit.isDrawn && hit.kind != kicad::HitKind::k_Track && hit.kind != kicad::HitKind::k_Via &&
           hit.kind != kicad::HitKind::k_Arc;
}

// Each piece's KiCad verdict: what of the board's own items KiCad's router refuses it for (empty: nothing),
// as "kind name net clearance".
std::vector<std::string> KicadRefuses(Loaded& loaded, const std::vector<kicad::TrackData>& tracks)
{
    const kicad::CrossCheck check = kicad::CrossCheckEachAlone(loaded.board.GetBoard(), tracks);
    std::vector<std::string> refuses;
    std::size_t next = 0; // the differences come in the pieces' order
    for (const kicad::TrackData& track : tracks) {
        std::string why;
        if (next < check.differences.size() && check.differences[next].piece == track) {
            for (const kicad::PieceHit& hit : check.differences[next].hits) {
                if (IsBoardItem(hit)) {
                    why += std::string(kicad::HitKindName(hit.kind)) + " '" + hit.name + "' net '" + hit.net +
                           "' clearance " + std::to_string(hit.clearanceNm) + "; ";
                }
            }
            ++next;
        }
        refuses.push_back(why);
    }
    return refuses;
}

// Two nets of the board's pads: a piece of another net than a wall's takes the first that isn't the wall's.
std::array<model::NetIndex, 2> TwoNets(const model::Board& model)
{
    std::vector<model::NetIndex> nets;
    for (std::uint32_t pad = 0; pad < model.PadCount() && nets.size() < 2; ++pad) {
        if (const auto net = model.GetNet({pad}); net && (nets.empty() || nets[0].value != net->value)) {
            nets.push_back(*net);
        }
    }
    EXPECT_EQ(nets.size(), 2U);
    nets.resize(2);
    return {nets[0], nets[1]};
}

// The last t that `isRefused` holds for, from 0 (refused) to 100 mm (not): nothing if it doesn't flip so.
std::optional<std::int64_t> LastRefused(const std::function<bool(std::int64_t)>& isRefused)
{
    std::int64_t low = 0;
    std::int64_t high = 100'000'000;
    if (!isRefused(low) || isRefused(high)) {
        return std::nullopt;
    }
    while (high - low > 1) {
        const std::int64_t middle = low + ((high - low) / 2);
        (isRefused(middle) ? low : high) = middle;
    }
    return low;
}

// One probe round wall `w`: a piece of `net` (a track along the ray, a track across it, or a via) moved out
// along `ray` from `centre`, at the place our check flips and a few nm either side of it.
struct Probe
{
    std::size_t wall = 0;
    std::size_t layer = 0;
    model::Point centre;
    std::array<std::int64_t, 2> ray{};
    int shape = 0; // 0: a track along the ray, 1: across it, 2: a via
    model::NetIndex net;
};

void AddProbePieces(const Loaded& loaded, const Probe& probe, std::vector<solvers::WallPiece>& pieces)
{
    constexpr std::array<std::int64_t, 7> k_offsetsNm{-600, -100, -1, 0, 1, 100, 600};
    constexpr std::int64_t k_halfLengthNm = 12'000; // a track's half length, per step of the ray
    const model::NetSizes& sizes = loaded.facts.SizesFor(probe.net, probe.layer);
    const std::array<std::int64_t, 2>& ray = probe.ray;
    const std::int64_t hx = (probe.shape == 0 ? ray[0] : -ray[1]) * k_halfLengthNm;
    const std::int64_t hy = (probe.shape == 0 ? ray[1] : ray[0]) * k_halfLengthNm;
    const auto pieceAt = [&](const std::int64_t t) {
        const model::Point at{probe.centre.x + Nm(ray[0] * t), probe.centre.y + Nm(ray[1] * t)};
        if (probe.shape == 2) {
            return solvers::WallPiece{
                solvers::PieceKind::k_Via, at, at, sizes.viaDiameter, sizes.viaDrill, 0, probe.net};
        }
        return solvers::WallPiece{solvers::PieceKind::k_Track,
                                  {at.x - Nm(hx), at.y - Nm(hy)},
                                  {at.x + Nm(hx), at.y + Nm(hy)},
                                  sizes.trackWidth,
                                  Nm(0),
                                  probe.layer,
                                  probe.net};
    };
    const std::optional<std::int64_t> last = LastRefused([&](const std::int64_t t) {
        return solvers::CheckPiece(loaded.walls, probe.wall, pieceAt(t), loaded.facts).has_value();
    });
    if (!last) {
        return;
    }
    const std::int64_t step = std::max(std::abs(ray[0]), std::abs(ray[1]));
    for (const std::int64_t offsetNm : k_offsetsNm) {
        if (*last + (offsetNm / step) >= 0) {
            pieces.push_back(pieceAt(*last + (offsetNm / step)));
        }
    }
}

// Pieces round wall `w` (AddProbePieces): each shape, of another net and of its own (if it has one).
void AddEdgePieces(const Loaded& loaded, const std::size_t w, const std::array<model::NetIndex, 2>& nets,
                   std::vector<solvers::WallPiece>& pieces)
{
    constexpr std::array<std::array<std::int64_t, 2>, 8> k_rays{
        {{1, 0}, {0, 1}, {-1, 0}, {0, -1}, {1, 1}, {-1, 1}, {3, 1}, {-2, 5}}};
    const model::Wall& wall = loaded.walls.walls[w];
    if (wall.layers == 0) {
        return;
    }
    Probe probe;
    probe.wall = w;
    while (((wall.layers >> probe.layer) & 1U) == 0) {
        ++probe.layer;
    }
    const model::Box box = model::BoundsOf(wall.shape);
    probe.centre = {Nm((box.min.x.GetValue() + box.max.x.GetValue()) / 2),
                    Nm((box.min.y.GetValue() + box.max.y.GetValue()) / 2)};
    const model::NetIndex other = wall.net == nets[0] ? nets[1] : nets[0];
    for (int variant = 0; variant < 6; ++variant) {
        if (variant >= 3 && !wall.net) {
            continue;
        }
        probe.shape = variant % 3;
        probe.net = variant >= 3 ? wall.net.value_or(other) : other;
        probe.ray = k_rays.at((w + static_cast<std::size_t>(variant)) % k_rays.size());
        AddProbePieces(loaded, probe, pieces);
    }
}

// The walls `which` picks, probed: the number of pieces KiCad refuses and ours accepts (0 expected).
std::int64_t ProbeWalls(const std::string& path, const std::function<bool(const Loaded&, std::size_t)>& which)
{
    Loaded loaded(path);
    const std::array<model::NetIndex, 2> nets = TwoNets(loaded.model);
    std::vector<solvers::WallPiece> pieces;
    for (std::size_t w = 0; w < loaded.walls.walls.size(); ++w) {
        if (which(loaded, w)) {
            AddEdgePieces(loaded, w, nets, pieces);
        }
    }
    std::vector<kicad::TrackData> tracks;
    tracks.reserve(pieces.size());
    for (const solvers::WallPiece& piece : pieces) {
        tracks.push_back(TrackOf(piece, loaded));
    }
    const std::vector<std::string> kicad = KicadRefuses(loaded, tracks);
    std::int64_t kicadOnly = 0;
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        if (!kicad[i].empty() &&
            solvers::CheckPieceAgainstAll(loaded.walls, pieces[i], loaded.facts).empty()) {
            ++kicadOnly;
            ADD_FAILURE() << "KiCad refuses, ours accepts: net " << tracks[i].net << " at "
                          << tracks[i].start.x.GetValue() << "," << tracks[i].start.y.GetValue() << " -> "
                          << tracks[i].end.x.GetValue() << "," << tracks[i].end.y.GetValue() << "; KiCad hit "
                          << kicad[i];
        }
    }
    std::cout << "[edges] " << path << ": " << pieces.size() << " pieces, KiCad refuses and ours accepts "
              << kicadOnly << "\n";
    return kicadOnly;
}

// A wall whose own clearance is above every net's clearance on the board (a pad's or footprint's own).
bool HasOwnClearance(const Loaded& loaded, const std::size_t w)
{
    std::int64_t largest = loaded.facts.minimums.clearance.GetValue();
    for (const model::NetSizes& sizes : loaded.facts.netSizes) {
        largest = std::max(largest, sizes.clearance.GetValue());
    }
    const model::Wall& wall = loaded.walls.walls[w];
    const std::int64_t usual = wall.kind == model::WallKind::k_Hole
                                   ? std::max(largest, loaded.facts.minimums.holeClearance.GetValue())
                                   : largest;
    return wall.clearanceNm.GetValue() > usual;
}

TEST(WallEdges, OwnClearancesAreKept)
{
    for (const char* name : {"CM5_MINIMA_3", "tinytapeout-demo"}) {
        const std::string path = test_boards::FindTestBoard(name).path.string();
        std::int64_t probed = 0;
        EXPECT_EQ(ProbeWalls(path,
                             [&probed](const Loaded& loaded, const std::size_t w) {
                                 const bool isOwn = HasOwnClearance(loaded, w);
                                 probed += isOwn ? 1 : 0;
                                 return isOwn;
                             }),
                  0);
        EXPECT_GT(probed, 0) << name << ": no wall with its own clearance (the board changed?)";
    }
}

class WallEdgesTest : public ::testing::TestWithParam<TestBoard>
{
};

TEST_P(WallEdgesTest, KicadNeverRefusesWhatOursAccepts)
{
    EXPECT_EQ(ProbeWalls(GetParam().path.string(), [](const Loaded&, std::size_t) { return true; }), 0);
}

INSTANTIATE_TEST_SUITE_P(Corpus, WallEdgesTest,
                         ::testing::ValuesIn(test_boards::LoadTestBoards({"core", "extended", "edge"})),
                         [](const ::testing::TestParamInfo<TestBoard>& board) { return board.param.name; });

class PadAnchorTest : public ::testing::TestWithParam<TestBoard>
{
};

// A track of a pad's own net at the pad's own anchor, on each layer the pad has copper on: ours never refuses
// it where KiCad's router allows it.
TEST_P(PadAnchorTest, NoPadIsWalledInFromItsOwnNet)
{
    Loaded loaded(GetParam().path.string());
    std::vector<solvers::WallPiece> pieces;
    for (std::uint32_t pad = 0; pad < loaded.model.PadCount(); ++pad) {
        const auto net = loaded.model.GetNet({pad});
        if (!net) {
            continue;
        }
        const model::Point at = loaded.model.GetBoardPosition({pad});
        for (std::size_t layer = 0; layer < loaded.facts.copperLayers.size(); ++layer) {
            const auto number = static_cast<unsigned>(loaded.facts.copperLayers[layer].number);
            if (((loaded.facts.padCopperLayers[pad] >> number) & 1U) != 0) {
                pieces.push_back({solvers::PieceKind::k_Track,
                                  at,
                                  {at.x, at.y + Nm(1'000)},
                                  loaded.facts.SizesFor(*net, layer).trackWidth,
                                  Nm(0),
                                  layer,
                                  *net});
            }
        }
    }
    std::vector<kicad::TrackData> tracks;
    tracks.reserve(pieces.size());
    for (const solvers::WallPiece& piece : pieces) {
        tracks.push_back(TrackOf(piece, loaded));
    }
    const std::vector<std::string> kicad = KicadRefuses(loaded, tracks);
    std::int64_t walledIn = 0;
    std::int64_t byLargerRule = 0; // refused only by walls whose own clearance is below the search's rule
    for (std::size_t i = 0; i < pieces.size(); ++i) {
        const std::vector<solvers::WallHit> ours =
            solvers::CheckPieceAgainstAll(loaded.walls, pieces[i], loaded.facts);
        if (!kicad[i].empty() || ours.empty()) {
            continue;
        }
        // KiCad lets a pad's or footprint's own clearance go below the net's (tinytapeout's U6: 0.18 mm
        // against 0.2 and 0.23); the search keeps its own rule there, as the rule says (the larger stays).
        const bool isByLargerRule = std::ranges::all_of(ours, [&](const solvers::WallHit& hit) {
            return loaded.walls.walls[hit.wall].clearanceNm.GetValue() < hit.clearanceNm;
        });
        if (isByLargerRule) {
            ++byLargerRule;
            continue;
        }
        ++walledIn;
        const model::Wall& wall = loaded.walls.walls[ours.front().wall];
        ADD_FAILURE() << "ours refuses, KiCad allows: net " << tracks[i].net << " at "
                      << tracks[i].start.x.GetValue() << "," << tracks[i].start.y.GetValue() << " by a "
                      << model::WallKindName(wall.kind) << " wall of "
                      << (wall.net ? loaded.model.GetDesignConst().netNames[wall.net->value] : "no net")
                      << ", short " << ours.front().shortNm << " nm at clearance "
                      << ours.front().clearanceNm;
    }
    std::cout << "[anchors] " << GetParam().name << ": " << pieces.size()
              << " pad anchors, walled in by ours only " << walledIn
              << ", refused where KiCad's own clearance there is below the search's rule " << byLargerRule
              << "\n";
}

INSTANTIATE_TEST_SUITE_P(Corpus, PadAnchorTest,
                         ::testing::ValuesIn(test_boards::LoadTestBoards({"core", "extended", "edge"})),
                         [](const ::testing::TestParamInfo<TestBoard>& board) { return board.param.name; });

} // namespace
