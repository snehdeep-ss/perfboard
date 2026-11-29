// A check run, not part of the test suite's runs (M7b-T7, done-when 5): whole Loom routes, each loaded whole
// into the cross-check (kicad::CrossCheckRoute), and each piece held against the board's walls by our own
// exact check (solvers::WallHitsOf). Printed: what KiCad's router found by kind of item hit, and whether our
// check refuses each piece KiCad's found against the board's own items (not Loom's copper, which the walls
// don't hold), and the other way round. It expects our check to refuse every piece KiCad's router refuses
// for a board item.
//
// Runs only when PERFBOARD_ROUTE_TRACKS names a file (skipped otherwise). Its lines: "board <path>" (the
// board the route ran on: a placed one is saved with `perfboard-engine run ... --save-copy`), then for each
// piece "track <segment|via> <net> <layer> <end layer> <sx> <sy> <ex> <ey> <width> <drill>" (nm; layers by
// KiCad's names). How to make it (scripts/cross-check-inputs.py, whose header gives the format):
//   build/Release/bin/perfboard-engine run <board> <placement-only requests> --save-copy build/t7/p.kicad_pcb
//   build/Release/bin/perfboard-engine run <board> <requests> > p.out.jsonl
//   scripts/cross-check-inputs.py "$PWD/build/t7/p.kicad_pcb" p.out.jsonl >> tracks.txt
//   PERFBOARD_ROUTE_TRACKS=tracks.txt
//       build/Release/bin/perfboard-kicad-integration-test --gtest_filter='LoomCrossCheckTrace.*'  (one line)
// (M7b-T7 ran it on Loom 2.0-a's routes. Its first check run, the pieces Loom 1.0's trace said collided, went
// with Loom 1.0's passes in M7b-T8: that trace line no longer exists.)
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/LoomCrossCheck.hpp"
#include "perfboard/kicad/ModelBuilder.hpp"
#include "perfboard/kicad/RoutingReader.hpp"
#include "perfboard/kicad/RoutingWallsReader.hpp"
#include "perfboard/kicad/TrackData.hpp"
#include "perfboard/model/RoutingWalls.hpp"
#include "perfboard/solvers/WallShapes.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <fstream>
#include <gtest/gtest.h>
#include <iostream>
#include <map>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace {

using namespace perfboard;

std::size_t IndexOfLayer(const model::RoutingFacts& facts, const std::int32_t number)
{
    for (std::size_t i = 0; i < facts.copperLayers.size(); ++i) {
        if (facts.copperLayers[i].number == number) {
            return i;
        }
    }
    return 0;
}

// The board a check runs on: loaded, with its model, facts and walls.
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

// The routes PERFBOARD_ROUTE_TRACKS names (the file's header gives its lines), by board.
std::vector<std::pair<std::string, std::vector<kicad::TrackData>>> ReadRoutes(const std::string& file)
{
    std::vector<std::pair<std::string, std::vector<kicad::TrackData>>> routes;
    std::ifstream in(file);
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream words(line);
        std::string tag;
        words >> tag;
        if (tag == "board") {
            routes.emplace_back();
            words >> routes.back().first;
        } else if (tag == "track" && !routes.empty()) {
            std::string kind;
            std::string layer;
            std::string endLayer;
            std::int64_t sx = 0;
            std::int64_t sy = 0;
            std::int64_t ex = 0;
            std::int64_t ey = 0;
            std::int64_t width = 0;
            std::int64_t drill = 0;
            kicad::TrackData track;
            words >> kind >> track.net >> layer >> endLayer >> sx >> sy >> ex >> ey >> width >> drill;
            track.kind = kind == "via" ? kicad::TrackKind::k_Via : kicad::TrackKind::k_Segment;
            track.layer = kicad::CopperLayerNumber(layer).value_or(0);
            track.endLayer = kicad::CopperLayerNumber(endLayer).value_or(0);
            track.start = {core::Nm(sx), core::Nm(sy)};
            track.end = {core::Nm(ex), core::Nm(ey)};
            track.width = core::Nm(width);
            track.drill = core::Nm(drill);
            routes.back().second.push_back(track);
        }
    }
    return routes;
}

bool IsBoardItem(const kicad::PieceHit& hit)
{
    return !hit.isDrawn && hit.kind != kicad::HitKind::k_Track && hit.kind != kicad::HitKind::k_Via &&
           hit.kind != kicad::HitKind::k_Arc;
}

// A route's track as the search and the copper store keep it.
solvers::SearchCopper CopperOf(const kicad::TrackData& track, const Loaded& loaded)
{
    const std::vector<std::string>& names = loaded.model.GetDesignConst().netNames;
    const auto net = static_cast<std::uint32_t>(std::ranges::find(names, track.net) - names.begin());
    EXPECT_LT(net, names.size()) << track.net;
    const bool isVia = track.kind == kicad::TrackKind::k_Via;
    solvers::SearchCopper piece;
    piece.kind = isVia ? solvers::CopperKind::k_Via : solvers::CopperKind::k_Track;
    piece.net = model::NetIndex{net < names.size() ? net : 0};
    piece.layer = IndexOfLayer(loaded.facts, track.layer);
    piece.a = {track.start.x, track.start.y};
    piece.b = {track.end.x, track.end.y};
    piece.widthNm = track.width;
    piece.drillNm = track.drill;
    return piece;
}

// What a whole route's check found.
struct RouteCounts
{
    std::map<std::string, std::int64_t> kicadByKind; // hits by kind ("loom_" before Loom's copper)
    std::map<std::string, std::int64_t> oursByKind;  // our check's hits by kind of wall
    std::int64_t kicadOnBoard = 0; // pieces KiCad's router refused for one of the board's own items
    std::int64_t bothRefuse = 0;   // of those, the ones our check refuses too
    std::int64_t oursOnly = 0;     // pieces only our check refuses
};

void CountRoutePiece(const kicad::TrackData& track, const std::vector<solvers::WallHit>& ours,
                     const kicad::CrossCheck& check, const Loaded& loaded, RouteCounts& counts)
{
    for (const solvers::WallHit& hit : ours) {
        ++counts.oursByKind[model::WallKindName(loaded.walls.walls[hit.wall].kind)];
    }
    const auto found = std::ranges::find_if(
        check.differences, [&](const kicad::CrossCheckDifference& d) { return d.piece == track; });
    if (found != check.differences.end()) {
        for (const kicad::PieceHit& hit : found->hits) {
            ++counts.kicadByKind[std::string(hit.isDrawn ? "loom_" : "") + kicad::HitKindName(hit.kind)];
        }
    }
    if (found != check.differences.end() && std::ranges::any_of(found->hits, IsBoardItem)) {
        ++counts.kicadOnBoard;
        counts.bothRefuse += ours.empty() ? 0 : 1;
        if (ours.empty()) {
            std::cout << "[route] KiCad's only: " << track.net << " " << track.start.x.GetValue() << ","
                      << track.start.y.GetValue() << " " << track.end.x.GetValue() << ","
                      << track.end.y.GetValue() << "\n";
        }
    } else if (!ours.empty()) {
        ++counts.oursOnly;
        std::cout << "[route] ours only: " << track.net << " short " << ours.front().shortNm << " nm, "
                  << model::WallKindName(loaded.walls.walls[ours.front().wall].kind) << "\n";
    }
}

void CheckRoute(const std::string& path, const std::vector<kicad::TrackData>& tracks)
{
    Loaded loaded(path); // not const: KiCad's board is handed out for reading as non-const
    const kicad::CrossCheck check =
        kicad::CrossCheckRoute(loaded.board.GetBoard(), tracks, kicad::ExistingTracks::k_Clear);
    RouteCounts counts;
    std::vector<std::vector<solvers::WallHit>> ours;
    ours.reserve(tracks.size());
    const auto start = std::chrono::steady_clock::now(); // shown, never judged
    for (const kicad::TrackData& track : tracks) {
        ours.push_back(solvers::WallHitsOf(CopperOf(track, loaded), loaded.walls, loaded.facts));
    }
    const double oursMs =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        CountRoutePiece(tracks[i], ours[i], check, loaded, counts);
    }
    std::cout << "[route] " << path << ": " << check.pieces << " pieces against " << loaded.walls.walls.size()
              << " walls by our check in " << oursMs << " ms; " << check.differences.size()
              << " differences;";
    for (const auto& [kind, count] : counts.kicadByKind) {
        std::cout << " " << kind << " " << count;
    }
    std::cout << "; against the board's items " << counts.kicadOnBoard << ", our check refuses "
              << counts.bothRefuse << " of them; ours alone " << counts.oursOnly << " (ours by wall:";
    for (const auto& [kind, count] : counts.oursByKind) {
        std::cout << " " << kind << " " << count;
    }
    std::cout << ")\n";
    EXPECT_EQ(counts.bothRefuse, counts.kicadOnBoard);
}

TEST(LoomCrossCheckTrace, WholeRoutesAgainstTheWalls)
{
    const char* file =
        std::getenv("PERFBOARD_ROUTE_TRACKS"); // NOLINT(concurrency-mt-unsafe): no thread sets it
    if (file == nullptr) {
        GTEST_SKIP() << "a check run: set PERFBOARD_ROUTE_TRACKS (the comment above says how)";
    }
    for (const auto& [path, tracks] : ReadRoutes(file)) {
        CheckRoute(path, tracks);
    }
}

} // namespace
