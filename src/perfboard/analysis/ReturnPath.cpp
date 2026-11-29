// Over the ~400 lines of docs/STRUCTURE.md: the gap rule's steps (pieces, parts with no plane, stretches,
// their measure and their kind) read best in one file; the layer changes are in ReturnPathVias.cpp.

#include "perfboard/analysis/ReturnPath.hpp"

#include "perfboard/analysis/PlaneFills.hpp"
#include "perfboard/analysis/ReturnPathVias.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <numeric>
#include <tuple>
#include <utility>

namespace perfboard::analysis {

namespace {

// A straight piece of a signal track: a segment, or one straight piece of an arc's polyline.
struct Piece
{
    model::Point a;
    model::Point b;
    std::int32_t layer = 0;
    model::NetIndex net;
};

// A plane fill found under a track: its layer and net.
struct PlaneHit
{
    std::int32_t layer = 0;
    model::NetIndex net;
};

// A part of a piece with no plane under its centre line, from fraction t0 to t1 of the piece.
struct Interval
{
    std::uint32_t piece = 0;
    double t0 = 0.0;
    double t1 = 0.0;
    std::optional<PlaneHit> before; // the plane just before t0 (nothing: t0 is the piece's start)
    std::optional<PlaneHit> after;  // ... just after t1
    bool isStartJoined = false;     // t0 is the piece's start and the stretch goes on in the next piece
    bool isEndJoined = false;
    // The fill's edge where the plane ends: at t0 if there is plane before it, else at t1 (none: no plane at
    // either end). The gap's reach is measured along it.
    std::optional<EdgeCrossing> edge;
};

double LengthNm(const model::Point a, const model::Point b)
{
    const auto dx = static_cast<double>((b.x - a.x).GetValue());
    const auto dy = static_cast<double>((b.y - a.y).GetValue());
    return std::sqrt(dx * dx + dy * dy);
}

model::Point At(const Piece& piece, const double t)
{
    return {piece.a.x + core::Nm(std::llround(t * static_cast<double>((piece.b.x - piece.a.x).GetValue()))),
            piece.a.y + core::Nm(std::llround(t * static_cast<double>((piece.b.y - piece.a.y).GetValue())))};
}

double Mm(const core::Nm length)
{
    return static_cast<double>(length.GetValue()) / 1e6;
}

std::string LayerName(const model::Stackup& stackup, const std::int32_t layer)
{
    const std::optional<std::size_t> index = model::StackIndexOf(stackup, layer);
    return index ? stackup.layers[*index].name : std::format("layer {}", layer);
}

std::vector<Piece> SignalPieces(const model::Board& board, const model::Copper& copper,
                                const std::span<const NetRoleInfo> roles,
                                std::vector<std::string>& unknownNets)
{
    std::vector<Piece> pieces;
    std::vector<std::uint32_t> unknown;
    const auto isSignal = [&](const model::NetIndex net) {
        const NetRole role = roles[net.value].role;
        if (role == NetRole::k_Unknown) {
            unknown.push_back(net.value);
        }
        return role == NetRole::k_Signal;
    };
    for (const model::CopperSegment& segment : copper.GetSegments()) {
        const std::optional<model::NetIndex> net = segment.net;
        if (net && isSignal(*net) && !(segment.start == segment.end)) {
            pieces.push_back({segment.start, segment.end, segment.layer, *net});
        }
    }
    for (std::size_t i = 0; i < copper.GetArcs().size(); ++i) {
        const model::CopperArc& arc = copper.GetArcs()[i];
        if (!arc.net || !isSignal(*arc.net)) {
            continue;
        }
        const model::NetIndex net = *arc.net;
        const std::span<const model::CompactPoint> line = copper.GetArcPolyline(i);
        for (std::size_t k = 0; k + 1 < line.size(); ++k) {
            if (!(line[k] == line[k + 1])) {
                pieces.push_back({line[k].ToPoint(), line[k + 1].ToPoint(), arc.layer, net});
            }
        }
    }
    std::ranges::sort(unknown);
    const auto [from, to] = std::ranges::unique(unknown);
    unknown.erase(from, to);
    for (const std::uint32_t net : unknown) {
        unknownNets.push_back(board.GetDesignConst().netNames[net]);
    }
    return pieces;
}

// The parts of `piece` with no plane fill under them on `references`, each with the plane nets beside it.
void AddIntervals(const PlaneFills& fills, const Piece& piece, const std::uint32_t index,
                  const std::span<const std::int32_t> references, std::vector<Interval>& intervals)
{
    std::vector<EdgeCrossing> cuts{{0.0, {}, {}}, {1.0, {}, {}}};
    for (const std::int32_t layer : references) {
        fills.AddCrossings(layer, piece.a, piece.b, cuts);
    }
    std::ranges::sort(cuts, {}, &EdgeCrossing::fraction);
    const double length = LengthNm(piece.a, piece.b);
    std::optional<PlaneHit> previousNet; // the last part's plane (nothing: none, or no part yet)
    bool isOpen = false;                 // the last part had no plane: intervals.back() goes on
    for (std::size_t i = 0; i + 1 < cuts.size(); ++i) {
        const double t0 = cuts[i].fraction;
        const double t1 = cuts[i + 1].fraction;
        if ((t1 - t0) * length < 1.0) {
            continue; // under a nanometre: a slit, or two edges at one place
        }
        const model::Point middle = At(piece, (t0 + t1) / 2.0);
        std::optional<PlaneHit> net;
        for (const std::int32_t layer : references) {
            if (const std::optional<model::NetIndex> found = fills.NetAt(layer, middle)) {
                net = PlaneHit{layer, *found};
                break;
            }
        }
        if (!net && isOpen) {
            intervals.back().t1 = t1; // still no plane: the same interval goes on
        } else if (!net) {
            // The first part starts at the piece's start (a part under a nanometre before it is no plane).
            intervals.push_back({index, previousNet ? t0 : 0.0, t1, previousNet, std::nullopt, false, false,
                                 previousNet ? std::optional(cuts[i]) : std::nullopt});
            isOpen = true;
        } else if (isOpen) {
            intervals.back().after = net;
            if (!intervals.back().edge) {
                intervals.back().edge = cuts[i];
            }
            isOpen = false;
        }
        previousNet = net;
    }
    if (isOpen) {
        intervals.back().t1 = 1.0;
    }
}

std::size_t Root(std::vector<std::size_t>& parent, std::size_t i)
{
    while (parent[i] != i) {
        parent[i] = parent[parent[i]];
        i = parent[i];
    }
    return i;
}

// A piece's end, keyed by where it is: its layer, its net and its point.
struct PieceEnd
{
    std::tuple<std::int32_t, std::uint32_t, std::int64_t, std::int64_t> key;
    std::size_t end = 0; // the piece times 2, plus 0 for its start, 1 for its end
};

std::vector<PieceEnd> PieceEnds(const std::vector<Piece>& pieces)
{
    std::vector<PieceEnd> ends;
    ends.reserve(pieces.size() * 2);
    for (std::size_t p = 0; p < pieces.size(); ++p) {
        const Piece& piece = pieces[p];
        ends.push_back({{piece.layer, piece.net.value, piece.a.x.GetValue(), piece.a.y.GetValue()}, 2 * p});
        ends.push_back(
            {{piece.layer, piece.net.value, piece.b.x.GetValue(), piece.b.y.GetValue()}, 2 * p + 1});
    }
    std::ranges::sort(ends, {}, [](const PieceEnd& end) { return std::tuple(end.key, end.end); });
    return ends;
}

void MarkJoined(Interval& interval, const std::size_t end)
{
    (end % 2 == 0 ? interval.isStartJoined : interval.isEndJoined) = true;
}

// Joins the intervals that meet at a piece end shared by exactly two pieces of one net on one layer. Gives
// each interval's group (the lowest root of a union-find).
std::vector<std::size_t> JoinAtEnds(const std::vector<Piece>& pieces, std::vector<Interval>& intervals)
{
    constexpr auto k_none = std::numeric_limits<std::size_t>::max();
    std::vector<std::size_t> intervalAt(pieces.size() * 2, k_none); // by piece end: the interval touching it
    for (std::size_t i = 0; i < intervals.size(); ++i) {
        if (intervals[i].t0 == 0.0) {
            intervalAt[2 * std::size_t{intervals[i].piece}] = i;
        }
        if (intervals[i].t1 == 1.0) {
            intervalAt[2 * std::size_t{intervals[i].piece} + 1] = i;
        }
    }
    const std::vector<PieceEnd> ends = PieceEnds(pieces);
    std::vector<std::size_t> parent(intervals.size());
    std::iota(parent.begin(), parent.end(), std::size_t{0});
    for (std::size_t i = 0; i < ends.size();) {
        std::size_t j = i;
        while (j < ends.size() && ends[j].key == ends[i].key) {
            ++j;
        }
        const std::size_t first = j - i == 2 ? intervalAt[ends[i].end] : k_none;
        const std::size_t second = j - i == 2 ? intervalAt[ends[i + 1].end] : k_none;
        if (first != k_none && second != k_none) {
            parent[Root(parent, first)] = Root(parent, second);
            MarkJoined(intervals[first], ends[i].end);
            MarkJoined(intervals[second], ends[i + 1].end);
        }
        i = j;
    }
    for (std::size_t i = 0; i < intervals.size(); ++i) {
        parent[i] = Root(parent, i);
    }
    return parent;
}

// What every stretch's judgement reads (non-owning pointers, never null).
struct Context
{
    const model::Board* board = nullptr;
    const model::Stackup* stackup = nullptr;
    const PlaneFills* fills = nullptr;
    core::Nm rayLimitNm;
    const model::Copper* copper = nullptr;
};

// What a stretch's parts say together: its length, its longest part, the planes at its ends, whether an end
// has no plane next to it, and the plane's edge where the track leaves it.
struct Stretch
{
    double lengthNm = 0.0;
    std::size_t longest = 0;
    bool hasDeadEnd = false; // an end with no plane next to it (the track ends, or branches, off the plane)
    std::vector<PlaneHit> hits; // the planes at its ends
    std::vector<model::Point> openEnds;
    std::optional<EdgeCrossing> edge;
};

Stretch Gather(const std::vector<Piece>& pieces, const std::vector<Interval>& intervals,
               const std::span<const std::size_t> members)
{
    Stretch stretch;
    stretch.longest = members[0];
    double longestNm = -1.0;
    for (const std::size_t m : members) {
        const Interval& interval = intervals[m];
        const Piece& piece = pieces[interval.piece];
        const double partNm = (interval.t1 - interval.t0) * LengthNm(piece.a, piece.b);
        stretch.lengthNm += partNm;
        if (partNm > longestNm) {
            longestNm = partNm;
            stretch.longest = m;
        }
        stretch.hasDeadEnd = stretch.hasDeadEnd || (!interval.isStartJoined && !interval.before) ||
                             (!interval.isEndJoined && !interval.after);
        if (!interval.isStartJoined) {
            stretch.openEnds.push_back(At(piece, interval.t0));
            if (interval.before) {
                stretch.hits.push_back(*interval.before);
            }
        }
        if (!interval.isEndJoined) {
            stretch.openEnds.push_back(At(piece, interval.t1));
            if (interval.after) {
                stretch.hits.push_back(*interval.after);
            }
        }
    }
    // The longest part's own edge first, else any part's.
    stretch.edge = intervals[stretch.longest].edge;
    for (const std::size_t m : members) {
        stretch.edge = stretch.edge ? stretch.edge : intervals[m].edge;
    }
    std::ranges::sort(stretch.openEnds, {}, model::PointOrder);
    return stretch;
}

// The finding's place, height, band and reaches. The reach is measured along the plane's edge where the track
// leaves it (a slot crossed at a slant is measured along the slot), else, with no plane at either end, at
// right angles to the track.
GapCrossing Measure(const Context& context, const Piece& piece, const Interval& main, const Stretch& stretch,
                    const std::span<const std::int32_t> references)
{
    GapCrossing gap;
    gap.net = piece.net;
    gap.layer = piece.layer;
    gap.referenceLayers.assign(references.begin(), references.end());
    gap.heightNm = model::LayerDistance(*context.stackup, piece.layer, references[0]);
    gap.bandNm = core::Nm(std::llround(k_band90PerHeight * static_cast<double>(gap.heightNm.GetValue())));
    gap.lengthNm = core::Nm(std::llround(stretch.lengthNm));
    gap.start = stretch.openEnds.empty() ? At(piece, main.t0) : stretch.openEnds.front();
    gap.end = stretch.openEnds.empty() ? At(piece, main.t1) : stretch.openEnds.back();
    gap.middle = At(piece, (main.t0 + main.t1) / 2.0);
    for (const PlaneHit& hit : stretch.hits) {
        gap.planeNets.push_back(hit.net);
    }
    const std::optional<EdgeCrossing>& edge = stretch.edge;
    const model::Point from = edge ? edge->edgeStart : piece.a;
    const model::Point to =
        edge ? edge->edgeEnd
             : model::Point{piece.a.x - (piece.b.y - piece.a.y), piece.a.y + (piece.b.x - piece.a.x)};
    const double directionNm = LengthNm(from, to);
    const double dirX = static_cast<double>((to.x - from.x).GetValue()) / directionNm;
    const double dirY = static_cast<double>((to.y - from.y).GetValue()) / directionNm;
    gap.reachLeftNm = context.fills->Reach(references, gap.middle, dirX, dirY, context.rayLimitNm);
    gap.reachRightNm = context.fills->Reach(references, gap.middle, -dirX, -dirY, context.rayLimitNm);
    return gap;
}

// Two ends over two different nets of one layer (ends over two layers, each the other's neighbour, are judged
// by the reach, as a hole in both).
std::optional<std::pair<model::NetIndex, model::NetIndex>> SplitOf(const std::vector<PlaneHit>& hits)
{
    for (std::size_t i = 0; i < hits.size(); ++i) {
        for (std::size_t j = i + 1; j < hits.size(); ++j) {
            if (hits[i].layer == hits[j].layer && !(hits[i].net == hits[j].net)) {
                return std::pair(hits[i].net, hits[j].net);
            }
        }
    }
    return std::nullopt;
}

// Sorts a measured stretch into a kind, writes its reason, and keeps it if it's reported (ReturnPath.hpp).
std::optional<GapCrossing> Judge(const Context& context, GapCrossing gap, const Stretch& stretch)
{
    const std::vector<std::string>& names = context.board->GetDesignConst().netNames;
    const std::string where =
        std::format("{} on {} over {} (h {:.4f} mm, band {:.3f} mm (heuristic))", names[gap.net.value],
                    LayerName(*context.stackup, gap.layer),
                    LayerName(*context.stackup, gap.referenceLayers[0]), Mm(gap.heightNm), Mm(gap.bandNm));
    if (const auto split = SplitOf(stretch.hits)) {
        gap.kind = GapKind::k_Split;
        gap.reason =
            std::format("{} crosses a split between {} and {}: {:.3f} mm with no plane under it, no way "
                        "round in the plane",
                        where, names[split->first.value], names[split->second.value], Mm(gap.lengthNm));
        return gap;
    }
    const std::string plane =
        gap.planeNets.empty() ? std::string("the plane") : names[gap.planeNets[0].value];
    if (gap.reachLeftNm && gap.reachRightNm) {
        gap.kind = GapKind::k_Void;
        gap.wayRoundNm = std::min(*gap.reachLeftNm, *gap.reachRightNm);
        gap.reason =
            std::format("{} crosses a hole in {}: {:.3f} mm along the track, the way round {:.3f} mm", where,
                        plane, Mm(gap.lengthNm), Mm(*gap.wayRoundNm));
        const bool isReported = *gap.wayRoundNm > gap.bandNm && *gap.wayRoundNm > gap.lengthNm;
        return isReported ? std::optional(gap) : std::nullopt;
    }
    gap.kind = GapKind::k_OffPlane;
    if (stretch.hasDeadEnd && !gap.planeNets.empty()) {
        // It leaves the plane at its edge and ends off it: the return can follow only as far as the edge.
        gap.wayRoundNm = gap.lengthNm;
        gap.reason =
            std::format("{} runs {:.3f} mm past the edge of {} to its end", where, Mm(gap.lengthNm), plane);
        return gap.lengthNm > gap.bandNm ? std::optional(gap) : std::nullopt;
    }
    gap.wayRoundNm = gap.reachLeftNm ? gap.reachLeftNm : gap.reachRightNm;
    if (!gap.wayRoundNm) {
        gap.reason = std::format("{} runs off {}: {:.3f} mm with no plane on either side", where, plane,
                                 Mm(gap.lengthNm));
        return gap;
    }
    gap.reason = std::format("{} runs past the edge of {}: {:.3f} mm, the plane {:.3f} mm to one side", where,
                             plane, Mm(gap.lengthNm), Mm(*gap.wayRoundNm));
    return *gap.wayRoundNm > gap.bandNm ? std::optional(gap) : std::nullopt;
}

// The nearest plane beyond the track's neighbour layer, on either side, whose fill lies under every part of
// the stretch (each side: the first such layer going outward; the nearer side by height, the upper on a tie).
std::optional<FarPlane> FindFarPlane(const Context& context, const std::vector<Piece>& pieces,
                                     const std::vector<Interval>& intervals,
                                     const std::span<const std::size_t> members, const std::int32_t layer)
{
    const model::Stackup& stackup = *context.stackup;
    const std::optional<std::size_t> index = model::StackIndexOf(stackup, layer);
    if (!index) {
        return std::nullopt;
    }
    // The track's own vias cut a clearance hole in every plane they pass: a part of the stretch within one
    // (the via's radius plus k_viaClearanceAllowanceNm) still counts as over the far plane.
    std::vector<PlaneFills::Hole> holes;
    const model::NetIndex trackNet = pieces[intervals[members[0]].piece].net;
    for (const model::CopperVia& via : context.copper->GetVias()) {
        if (via.net == std::optional(trackNet)) {
            holes.push_back({via.at, core::Nm(via.diameter.GetValue() / 2) + k_viaClearanceAllowanceNm});
        }
    }
    const auto underAll = [&](const std::int32_t far) -> std::optional<model::NetIndex> {
        std::optional<model::NetIndex> net;
        for (const std::size_t m : members) {
            const Piece& piece = pieces[intervals[m].piece];
            if (!context.fills->IsUnder(far, At(piece, intervals[m].t0), At(piece, intervals[m].t1), holes,
                                        net)) {
                return std::nullopt;
            }
        }
        return net; // nothing if every part lay in the track's own via holes
    };
    std::optional<FarPlane> best;
    const auto consider = [&](const std::size_t k) {
        const std::int32_t far = stackup.layers[k].number;
        if (!context.fills->IsPlaneLayer(far)) {
            return false;
        }
        const std::optional<model::NetIndex> net = underAll(far);
        if (!net) {
            return false;
        }
        const core::Nm height = model::LayerDistance(stackup, layer, far);
        if (!best || height < best->heightNm) {
            best = FarPlane{far, *net, height};
        }
        return true;
    };
    for (std::size_t k = *index; k >= 2; --k) { // upward, beyond the neighbour above
        if (consider(k - 2)) {
            break;
        }
    }
    for (std::size_t k = *index + 2; k < stackup.layers.size(); ++k) { // downward, beyond the neighbour below
        if (consider(k)) {
            break;
        }
    }
    return best;
}

// One stretch (intervals joined end to end): measured, sorted into a kind, and kept if it's reported. A hole
// or an edge also names a farther plane under the whole stretch, if there is one (not judged).
std::optional<GapCrossing> JudgeStretch(const Context& context, const std::vector<Piece>& pieces,
                                        const std::vector<Interval>& intervals,
                                        const std::span<const std::size_t> members,
                                        const std::span<const std::int32_t> references)
{
    const Stretch stretch = Gather(pieces, intervals, members);
    const Interval& main = intervals[stretch.longest];
    std::optional<GapCrossing> gap =
        Judge(context, Measure(context, pieces[main.piece], main, stretch, references), stretch);
    if (gap && gap->kind != GapKind::k_Split) {
        gap->farPlane = FindFarPlane(context, pieces, intervals, members, gap->layer);
        if (gap->farPlane) {
            gap->reason +=
                std::format("; a plane on {} ({}) lies under this stretch, {:.4f} mm away: the return may "
                            "run there; whether it can get there (a via or a capacitor near each end) "
                            "is not judged",
                            LayerName(*context.stackup, gap->farPlane->layer),
                            context.board->GetDesignConst().netNames[gap->farPlane->net.value],
                            Mm(gap->farPlane->heightNm));
        }
    }
    return gap;
}

std::vector<GapCrossing> FindGaps(const Context& context, const model::Copper& copper,
                                  const std::span<const NetRoleInfo> roles, ReturnPathResult& result)
{
    std::vector<Piece> pieces = SignalPieces(*context.board, copper, roles, result.unknownNets);
    std::vector<Interval> intervals;
    for (std::size_t p = 0; p < pieces.size(); ++p) {
        const std::vector<std::int32_t> references =
            ReferenceLayers(*context.stackup, *context.fills, pieces[p].layer);
        if (references.empty()) {
            ++result.piecesWithNoPlane;
            continue;
        }
        ++result.signalPieces;
        AddIntervals(*context.fills, pieces[p], static_cast<std::uint32_t>(p), references, intervals);
    }
    const std::vector<std::size_t> root = JoinAtEnds(pieces, intervals);
    std::vector<std::size_t> order(intervals.size());
    std::iota(order.begin(), order.end(), std::size_t{0});
    std::ranges::stable_sort(order, {}, [&](const std::size_t i) { return root[i]; });
    std::vector<GapCrossing> gaps;
    for (std::size_t i = 0; i < order.size();) {
        std::size_t j = i;
        while (j < order.size() && root[order[j]] == root[order[i]]) {
            ++j;
        }
        const std::span<const std::size_t> members = std::span(order).subspan(i, j - i);
        const std::vector<std::int32_t> references =
            ReferenceLayers(*context.stackup, *context.fills, pieces[intervals[members[0]].piece].layer);
        if (std::optional<GapCrossing> gap = JudgeStretch(context, pieces, intervals, members, references)) {
            gap->likelyFast = LikelyFastReason(*context.board, gap->net);
            gaps.push_back(std::move(*gap));
        }
        i = j;
    }
    std::ranges::sort(gaps, {}, [](const GapCrossing& gap) {
        return std::tuple(gap.wayRoundNm.has_value(), gap.wayRoundNm ? -gap.wayRoundNm->GetValue() : 0,
                          gap.net.value, gap.layer, model::PointOrder(gap.start), model::PointOrder(gap.end));
    });
    return gaps;
}

} // namespace

std::string_view GapKindName(const GapKind kind) noexcept
{
    switch (kind) {
    case GapKind::k_Split:
        return "split";
    case GapKind::k_Void:
        return "void";
    case GapKind::k_OffPlane:
        return "off-plane";
    }
    return "?";
}

ReturnPathResult FindReturnPathProblems(const model::Board& board, const model::Copper& copper,
                                        const std::span<const NetRoleInfo> roles)
{
    ReturnPathResult result;
    result.hasTracks = !copper.GetSegments().empty() || !copper.GetArcs().empty();
    result.isStackupAssumed = copper.GetStackupConst().isAssumed;
    result.areFillsStale = copper.AreFillsStale();
    std::vector<std::uint8_t> isPlaneNet(roles.size(), 0);
    for (std::size_t n = 0; n < roles.size(); ++n) {
        isPlaneNet[n] = roles[n].role == NetRole::k_Ground || roles[n].role == NetRole::k_Power ? 1 : 0;
    }
    const PlaneFills fills(copper, isPlaneNet);
    std::vector<std::uint8_t> isZoneFilled(copper.GetZones().size(), 0);
    for (const model::CopperFill& fill : copper.GetFills()) {
        isZoneFilled[fill.zone] = 1;
    }
    for (std::size_t z = 0; z < copper.GetZones().size(); ++z) {
        const model::CopperZone& zone = copper.GetZones()[z];
        const bool isPlaneZone = !zone.isTeardrop && zone.net && isPlaneNet[zone.net->value] != 0;
        if (isPlaneZone && isZoneFilled[z] == 0) {
            ++result.planeZonesUnfilled;
        }
    }
    core::Nm limit(1'000'000);
    if (const std::optional<model::Box> box = fills.GetBox()) {
        limit += core::Nm(std::llround(LengthNm(box->min, box->max)));
    }
    const Context context{&board, &copper.GetStackupConst(), &fills, limit, &copper};
    result.gaps = FindGaps(context, copper, roles, result);
    result.layerChanges = FindLayerChanges(board, copper, fills, roles, result);
    return result;
}

} // namespace perfboard::analysis
