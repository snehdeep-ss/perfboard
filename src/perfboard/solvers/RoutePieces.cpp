#include "perfboard/solvers/RoutePieces.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/solvers/CopperTouch.hpp"
#include "perfboard/solvers/WallShapes.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>

namespace perfboard::solvers {

namespace {

SearchCopper TrackPiece(const Connection& pads, const std::size_t layer, const model::Point& from,
                        const model::Point& to, const model::RoutingFacts& facts)
{
    SearchCopper track;
    track.kind = CopperKind::k_Track;
    track.net = pads.net;
    track.layer = layer;
    track.a = from;
    track.b = to;
    track.widthNm = facts.SizesFor(pads.net, layer).trackWidth;
    return track;
}

SearchCopper ViaPiece(const Connection& pads, const std::size_t fromLayer, const model::Point& at,
                      const model::RoutingFacts& facts)
{
    const model::NetSizes& sizes = facts.SizesFor(pads.net, fromLayer);
    SearchCopper via;
    via.kind = CopperKind::k_Via;
    via.net = pads.net;
    via.a = at;
    via.b = at;
    via.widthNm = sizes.viaDiameter;
    via.drillNm = sizes.viaDrill;
    return via;
}

// The larger of two nets' clearances on a layer and the board's minimum.
double ClearanceNm(const std::uint32_t one, const std::uint32_t other, const std::size_t layer,
                   const model::RoutingFacts& facts) noexcept
{
    return static_cast<double>(
        std::max({facts.SizesFor(model::NetIndex{one}, layer).clearance,
                  facts.SizesFor(model::NetIndex{other}, layer).clearance, facts.minimums.clearance})
            .GetValue());
}

// The largest such clearance over every copper layer: a via's.
double ViaClearanceNm(const std::uint32_t one, const std::uint32_t other,
                      const model::RoutingFacts& facts) noexcept
{
    double most = 0.0;
    for (std::size_t layer = 0; layer < facts.copperLayers.size(); ++layer) {
        most = std::max(most, ClearanceNm(one, other, layer, facts));
    }
    return most;
}

double HoleRadiusNm(const SearchCopper& via) noexcept
{
    return static_cast<double>(via.drillNm.GetValue()) / 2.0;
}

// Whether two pieces of different nets are closer than allowed (the header's second point).
bool IsTooNear(const SearchCopper& fresh, const SearchCopper& old, const model::RoutingFacts& facts) noexcept
{
    const bool isFreshVia = fresh.kind == CopperKind::k_Via;
    const bool isOldVia = old.kind == CopperKind::k_Via;
    if (!isFreshVia && !isOldVia && fresh.layer != old.layer) {
        return false;
    }
    const std::uint32_t freshNet = fresh.net.value_or(model::NetIndex{}).value;
    const std::uint32_t oldNet = old.net.value_or(model::NetIndex{}).value;
    const std::size_t layer = isFreshVia ? old.layer : fresh.layer; // the track's, if one is a track
    // NOLINTBEGIN(readability-suspicious-call-argument): two nets' clearance is the same either way round
    const double clearance = (isFreshVia && isOldVia) ? ViaClearanceNm(freshNet, oldNet, facts)
                                                      : ClearanceNm(freshNet, oldNet, layer, facts);
    // NOLINTEND(readability-suspicious-call-argument)
    const double apart = BetweenCentreLinesNm(fresh, old);
    if (apart < CopperRadiusNm(fresh) + CopperRadiusNm(old) + clearance) {
        return true;
    }
    const auto holeClearance = static_cast<double>(facts.minimums.holeClearance.GetValue());
    if (isFreshVia && apart < HoleRadiusNm(fresh) + CopperRadiusNm(old) + holeClearance) {
        return true;
    }
    return isOldVia && apart < HoleRadiusNm(old) + CopperRadiusNm(fresh) + holeClearance;
}

// Whether two vias' holes are nearer than the board's hole-to-hole minimum, or overlap.
bool AreHolesTooNear(const SearchCopper& one, const SearchCopper& other,
                     const model::RoutingFacts& facts) noexcept
{
    return ViaHoleShort(one.a, one.drillNm, other.a, other.drillNm, facts.minimums.holeToHole).has_value();
}

// The box round a piece, grown by the most any check here can reach: its own clearance and the hole rules.
model::Box ReachBox(const SearchCopper& piece, const model::RoutingFacts& facts)
{
    std::int64_t most = std::max(facts.minimums.holeClearance, facts.minimums.holeToHole).GetValue();
    for (const model::NetSizes& sizes : facts.netSizes) {
        most = std::max(most, sizes.clearance.GetValue());
    }
    most = std::max(most, facts.minimums.clearance.GetValue()) + 1;
    model::Box box = CopperBox(piece);
    box.min.x = box.min.x - core::Nm(most);
    box.min.y = box.min.y - core::Nm(most);
    box.max.x = box.max.x + core::Nm(most);
    box.max.y = box.max.y + core::Nm(most);
    return box;
}

} // namespace

SearchCopper LegProbe(const Connection& pads, const std::size_t layer, const model::Point& at,
                      const model::RoutingFacts& facts)
{
    return TrackPiece(pads, layer, at, at, facts);
}

std::uint64_t PadLayerMask(const model::PadIndex pad, const model::RoutingFacts& facts) noexcept
{
    std::uint64_t mask = 0;
    for (std::size_t i = 0; i < facts.copperLayers.size(); ++i) {
        const auto number = static_cast<unsigned>(facts.copperLayers[i].number);
        if (((facts.padCopperLayers[pad.value] >> number) & 1U) != 0) {
            mask |= std::uint64_t{1} << i;
        }
    }
    return mask;
}

std::vector<SearchCopper> PathCopper(const FoundPath& path, const Connection& pads, const model::Board& board,
                                     const model::RoutingFacts& facts)
{
    PB_PRECONDITION(path.corners.size() >= 2, "PathCopper: a path has a start and an end");
    std::vector<SearchCopper> pieces;
    const auto addTrack = [&](const std::size_t layer, const model::Point& from, const model::Point& to) {
        if (!(from == to)) {
            pieces.push_back(TrackPiece(pads, layer, from, to, facts));
        }
    };
    // The bend of a long leg between a pad's centre point and the path's corner `at` (the header): on the
    // axis the leg mostly runs along, exactly level with the centre point.
    const auto bendOf = [](const model::Point& centre, const model::Point& at) {
        const bool isMostlyAcross =
            std::abs((at.x - centre.x).GetValue()) >= std::abs((at.y - centre.y).GetValue());
        return isMostlyAcross ? model::Point{at.x, centre.y} : model::Point{centre.x, at.y};
    };
    std::size_t layer = path.corners.front().layer;
    model::Point at = path.corners.front().at;
    if (!path.fromCopper) { // it starts at the pad: the leg from the pad's centre point
        const model::Point first = board.GetBoardPosition(pads.from);
        const model::Point firstBend = path.isFromCentre ? at : bendOf(first, at);
        addTrack(layer, first, firstBend);
        addTrack(layer, firstBend, at);
    }
    for (std::size_t k = 1; k < path.corners.size(); ++k) {
        const solvers::PathCorner& corner = path.corners[k];
        addTrack(layer, at, corner.at);
        at = corner.at;
        if (corner.layer != layer) {
            pieces.push_back(ViaPiece(pads, layer, at, facts));
            layer = corner.layer;
        }
    }
    if (!path.toCopper) { // it ends at the pad: the leg to the pad's centre point
        const model::Point last = board.GetBoardPosition(pads.to);
        const model::Point lastBend = path.isToCentre ? at : bendOf(last, at);
        addTrack(layer, at, lastBend);
        addTrack(layer, lastBend, last);
    }
    return pieces;
}

CopperInWay FindCopperInWay(const std::span<const SearchCopper> pieces, const RouteCopper& store,
                            const model::RoutingFacts& facts)
{
    CopperInWay inWay;
    for (const SearchCopper& fresh : pieces) {
        PB_PRECONDITION(fresh.net.has_value(), "FindCopperInWay: a piece needs a net");
        for (const PieceId id : store.FindNear(ReachBox(fresh, facts))) {
            const SearchCopper& old = store.GetPiece(id);
            const bool areBothVias = fresh.kind == CopperKind::k_Via && old.kind == CopperKind::k_Via;
            if (old.net == fresh.net) {
                inWay.hasOwnViaClash =
                    inWay.hasOwnViaClash || (areBothVias && AreHolesTooNear(fresh, old, facts));
                continue;
            }
            if (IsTooNear(fresh, old, facts) || (areBothVias && AreHolesTooNear(fresh, old, facts))) {
                inWay.others.push_back(id);
            }
        }
    }
    std::ranges::sort(inWay.others, {}, &PieceId::value);
    inWay.others.erase(std::ranges::unique(inWay.others).begin(), inWay.others.end());
    return inWay;
}

} // namespace perfboard::solvers
