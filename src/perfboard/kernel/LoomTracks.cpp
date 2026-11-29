#include "perfboard/kernel/LoomTracks.hpp"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <string>
#include <vector>

namespace perfboard::kernel {

kicad::TrackData ToTrack(const solvers::SearchCopper& piece, const LoomPlan& plan)
{
    const model::RoutingFacts& facts = plan.GetFactsConst();
    kicad::TrackData track;
    track.net = plan.GetModelConst().GetDesignConst().netNames[piece.net.value_or(model::NetIndex{}).value];
    track.start = {piece.a.x, piece.a.y};
    track.end = {piece.b.x, piece.b.y};
    track.width = piece.widthNm;
    if (piece.kind == solvers::CopperKind::k_Via) {
        track.kind = kicad::TrackKind::k_Via;
        track.layer = facts.copperLayers.front().number;
        track.endLayer = facts.copperLayers.back().number;
        track.drill = piece.drillNm;
    } else {
        track.kind = kicad::TrackKind::k_Segment;
        track.layer = plan.LayerNumber(static_cast<std::uint32_t>(piece.layer));
        track.endLayer = track.layer;
    }
    return track;
}

std::optional<solvers::SearchCopper> ToCopper(const kicad::TrackData& track, const model::NetIndex net,
                                              const model::RoutingFacts& facts)
{
    const std::vector<model::CopperLayer>& layers = facts.copperLayers;
    solvers::SearchCopper piece;
    piece.net = net;
    piece.a = {track.start.x, track.start.y};
    piece.widthNm = track.width;
    switch (track.kind) {
    case kicad::TrackKind::k_Arc:
        return std::nullopt;
    case kicad::TrackKind::k_Via:
        if (track.layer != layers.front().number || track.endLayer != layers.back().number) {
            return std::nullopt; // not a through via
        }
        piece.kind = solvers::CopperKind::k_Via;
        piece.b = piece.a;
        piece.drillNm = track.drill;
        return piece;
    case kicad::TrackKind::k_Segment:
        break;
    }
    const auto layer = std::ranges::find(layers, track.layer, &model::CopperLayer::number);
    if (layer == layers.end()) {
        return std::nullopt;
    }
    piece.layer = static_cast<std::size_t>(layer - layers.begin());
    piece.b = {track.end.x, track.end.y};
    return piece;
}

namespace {

std::string KindName(const kicad::TrackKind kind)
{
    switch (kind) {
    case kicad::TrackKind::k_Via:
        return "via";
    case kicad::TrackKind::k_Arc:
        return "arc";
    case kicad::TrackKind::k_Segment:
        break;
    }
    return "track";
}

// The arc through `track`'s start, mid and end as points along its chords (start and end exact), each chord
// within k_arcChordErrorNm of the arc. Points on one line: just the two ends.
std::vector<kicad::PointNm> ArcPoints(const kicad::TrackData& track)
{
    const auto x = [](const kicad::PointNm& p) { return static_cast<double>(p.x.GetValue()); };
    const auto y = [](const kicad::PointNm& p) { return static_cast<double>(p.y.GetValue()); };
    const double ax = x(track.start);
    const double ay = y(track.start);
    const double bx = x(track.mid);
    const double by = y(track.mid);
    const double cx = x(track.end);
    const double cy = y(track.end);
    const double d = 2.0 * ((ax * (by - cy)) + (bx * (cy - ay)) + (cx * (ay - by)));
    if (std::abs(d) < 1.0) {
        return {track.start, track.end};
    }
    const double a2 = (ax * ax) + (ay * ay);
    const double b2 = (bx * bx) + (by * by);
    const double c2 = (cx * cx) + (cy * cy);
    const double ux = ((a2 * (by - cy)) + (b2 * (cy - ay)) + (c2 * (ay - by))) / d;
    const double uy = ((a2 * (cx - bx)) + (b2 * (ax - cx)) + (c2 * (bx - ax))) / d;
    const double radius = std::hypot(ax - ux, ay - uy);
    const double from = std::atan2(ay - uy, ax - ux);
    const double turnMid = std::remainder(std::atan2(by - uy, bx - ux) - from, 2.0 * std::numbers::pi);
    double sweep = std::remainder(std::atan2(cy - uy, cx - ux) - from, 2.0 * std::numbers::pi);
    // The arc runs through the mid point: the same way round as it, and past it.
    if ((turnMid > 0.0) != (sweep > 0.0) || std::abs(sweep) < std::abs(turnMid)) {
        sweep += sweep > 0.0 ? -2.0 * std::numbers::pi : 2.0 * std::numbers::pi;
    }
    const auto error = static_cast<double>(k_arcChordErrorNm);
    const double step = radius > error ? 2.0 * std::acos(1.0 - (error / radius)) : std::numbers::pi;
    const auto pieces =
        std::max<std::int64_t>(1, static_cast<std::int64_t>(std::ceil(std::abs(sweep) / step)));
    std::vector<kicad::PointNm> points{track.start};
    for (std::int64_t k = 1; k < pieces; ++k) {
        const double angle = from + (sweep * static_cast<double>(k) / static_cast<double>(pieces));
        points.push_back({core::Nm(std::llround(ux + (radius * std::cos(angle)))),
                          core::Nm(std::llround(uy + (radius * std::sin(angle))))});
    }
    points.push_back(track.end);
    return points;
}

} // namespace

FixedCopper ToFixedCopper(const std::vector<kicad::TrackData>& tracks, const model::Board& model,
                          const model::RoutingFacts& facts)
{
    const std::vector<std::string>& names = model.GetDesignConst().netNames;
    FixedCopper fixed;
    const auto refuse = [&fixed](const kicad::TrackData& track, const std::string& why) {
        fixed.pieces.clear();
        const std::string whose = track.net.empty() ? " with no net" : " of net '" + track.net + "'";
        fixed.problem = "a " + KindName(track.kind) + whose + " " + why;
        return fixed;
    };
    for (const kicad::TrackData& track : tracks) {
        const auto name = std::ranges::find(names, track.net);
        if (track.net.empty()) { // the store holds copper with a net only (BACKLOG B386)
            return refuse(track, "can't be held by Loom's copper store");
        }
        if (name == names.end()) {
            return refuse(track, "is on a net Loom doesn't know");
        }
        const model::NetIndex net{static_cast<std::uint32_t>(name - names.begin())};
        if (track.kind != kicad::TrackKind::k_Arc) {
            std::optional<solvers::SearchCopper> piece = ToCopper(track, net, facts);
            if (!piece) {
                return refuse(track, track.kind == kicad::TrackKind::k_Via
                                         ? "isn't a through via"
                                         : "is on a layer Loom can't route");
            }
            piece->isLocked = true;
            fixed.pieces.push_back(*piece);
            continue;
        }
        kicad::TrackData chord = track;
        chord.kind = kicad::TrackKind::k_Segment;
        chord.mid = {};
        chord.width = track.width + core::Nm(k_arcWidenNm);
        const std::vector<kicad::PointNm> points = ArcPoints(track);
        for (std::size_t i = 0; i + 1 < points.size(); ++i) {
            chord.start = points[i];
            chord.end = points[i + 1];
            std::optional<solvers::SearchCopper> piece = ToCopper(chord, net, facts);
            if (!piece) {
                return refuse(track, "is on a layer Loom can't route");
            }
            piece->isLocked = true;
            fixed.pieces.push_back(*piece);
        }
    }
    return fixed;
}

} // namespace perfboard::kernel
