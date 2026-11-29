// LoomPourCopper (L1-V2): LoomPourCopper.hpp says what and why.
//
// License: GPL-3.0-or-later.

#include "perfboard/kernel/LoomPourCopper.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/solvers/WallDistance.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace perfboard::kernel {

namespace {

// The farthest point of `leg` (as a part of its length, 0 to 1) that `other`'s copper overlaps, or nothing.
// Candidates: the leg's own two ends, `other`'s ends and, for a track, where it crosses the leg's centre line
// (worked out in doubles, as the store's own joins are).
std::optional<double> FarthestTouch(const solvers::SearchCopper& leg, const solvers::SearchCopper& other)
{
    const auto toDouble = [](const core::Nm v) { return static_cast<double>(v.GetValue()); };
    const double ax = toDouble(leg.a.x);
    const double ay = toDouble(leg.a.y);
    const double dx = toDouble(leg.b.x) - ax;
    const double dy = toDouble(leg.b.y) - ay;
    const double lengthSq = (dx * dx) + (dy * dy);
    if (lengthSq <= 0.0) {
        return std::nullopt;
    }
    const double reach = (toDouble(leg.widthNm) + toDouble(other.widthNm)) / 2.0;
    std::vector<double> candidates = {0.0, 1.0};
    for (const model::Point p : {other.a, other.b}) {
        candidates.push_back(
            std::clamp(((toDouble(p.x) - ax) * dx + (toDouble(p.y) - ay) * dy) / lengthSq, 0.0, 1.0));
    }
    const double ox = toDouble(other.b.x) - toDouble(other.a.x);
    const double oy = toDouble(other.b.y) - toDouble(other.a.y);
    const double cross = (dx * oy) - (dy * ox);
    if (other.kind == solvers::CopperKind::k_Track && cross != 0.0) {
        const double t = (((toDouble(other.a.x) - ax) * oy) - ((toDouble(other.a.y) - ay) * ox)) / cross;
        candidates.push_back(std::clamp(t, 0.0, 1.0));
    }
    std::optional<double> farthest;
    for (const double t : candidates) {
        const model::Point at{core::Nm(std::llround(ax + (t * dx))), core::Nm(std::llround(ay + (t * dy)))};
        const solvers::wall_distance::SquaredDistance gap =
            solvers::wall_distance::LineToPoint(other.a, other.b, at);
        if (solvers::wall_distance::IsTwiceAtMost(gap, std::llround(2.0 * reach)) &&
            (!farthest || t > *farthest)) {
            farthest = t;
        }
    }
    return farthest;
}

bool IsIn(const std::vector<solvers::PieceId>& pieces, const std::uint32_t piece)
{
    return std::ranges::find(pieces, solvers::PieceId{piece}) != pieces.end();
}

std::vector<solvers::PieceId>::const_iterator ViaOf(const solvers::RouteCopper& store,
                                                    const std::vector<solvers::PieceId>& pieces)
{
    return std::ranges::find_if(pieces, [&store](const solvers::PieceId piece) {
        return store.GetPiece(piece).kind == solvers::CopperKind::k_Via;
    });
}

// Step 1 (the header): why the join's via must stay (the strongest reason any piece touching it gives), or
// k_None. `open`: the pieces of the unjoined joins whose via may still go, ascending; those never hold a via
// (step 2 may cut them).
ViaKeptBy WhyViaKept(const solvers::RouteCopper& store, const UnjoinedJoin& join, const solvers::PieceId via,
                     const std::vector<std::uint32_t>& open)
{
    const std::optional<solvers::PieceId> lastLeg =
        join.pieces.front() == via ? std::nullopt : std::optional(*(ViaOf(store, join.pieces) - 1));
    ViaKeptBy why = ViaKeptBy::k_None;
    for (const std::uint32_t piece : store.GetTouching(via)) {
        if (std::ranges::binary_search(open, piece)) {
            continue;
        }
        const solvers::SearchCopper& other = store.GetPiece(solvers::PieceId{piece});
        ViaKeptBy reason = ViaKeptBy::k_None;
        if (other.kind == solvers::CopperKind::k_Via) {
            reason = ViaKeptBy::k_Via;
        } else if (other.layer != join.stubLayer) {
            reason = ViaKeptBy::k_OtherLayer;
        } else if (!lastLeg || !FarthestTouch(store.GetPiece(*lastLeg), other)) {
            reason = ViaKeptBy::k_SameLayerEnd;
        }
        why = std::min(why, reason); // the enum's order: the strongest first
    }
    return why;
}

// Where the stub (`legs`, from the pad) is touched farthest from the pad by copper not its own: the leg and
// the part of it, or nothing.
std::optional<std::pair<std::size_t, double>> KeepPoint(const solvers::RouteCopper& store,
                                                        const std::vector<solvers::PieceId>& legs)
{
    std::optional<std::pair<std::size_t, double>> keep;
    for (std::size_t leg = 0; leg < legs.size(); ++leg) {
        for (const std::uint32_t piece : store.GetTouching(legs[leg])) {
            if (IsIn(legs, piece)) {
                continue;
            }
            const std::optional<double> t =
                FarthestTouch(store.GetPiece(legs[leg]), store.GetPiece(solvers::PieceId{piece}));
            if (t && (!keep || leg > keep->first || (leg == keep->first && *t > keep->second))) {
                keep = std::pair(leg, *t);
            }
        }
    }
    return keep;
}

// Cuts `legs` back to `keep` (KeepPoint's answer); whether anything changed.
bool CutBack(solvers::RouteCopper& store, std::vector<solvers::PieceId>& legs,
             const std::optional<std::pair<std::size_t, double>>& keep)
{
    const std::size_t before = legs.size();
    const std::size_t keptLegs = keep ? keep->first + 1 : 0;
    for (std::size_t leg = legs.size(); leg > keptLegs; --leg) {
        store.Remove(legs[leg - 1]);
    }
    legs.resize(keptLegs);
    if (!keep) {
        return before != 0;
    }
    solvers::SearchCopper last = store.GetPiece(legs.back());
    const double t = keep->second;
    const model::Point end{
        last.a.x + core::Nm(std::llround(t * static_cast<double>((last.b.x - last.a.x).GetValue()))),
        last.a.y + core::Nm(std::llround(t * static_cast<double>((last.b.y - last.a.y).GetValue())))};
    if (end == last.b) {
        return keptLegs != before;
    }
    store.Remove(legs.back());
    legs.pop_back();
    if (!(end == last.a)) {
        last.b = end;
        legs.push_back(store.Add(last));
    }
    return true;
}

// Step 1 (the header): decides every via on the store as it is, then takes the unused ones out. By join:
// whether its via went.
std::vector<std::uint8_t> TakeOutUnusedVias(solvers::RouteCopper& store, const std::span<UnjoinedJoin> joins)
{
    // Rounds until no more via is kept: a kept join's pieces stay, so they hold from the next round on. The
    // kept set only grows, so the rounds end; nothing is taken out before, so the order of `joins` can't
    // matter.
    for (UnjoinedJoin& join : joins) {
        PB_PRECONDITION(ViaOf(store, join.pieces) != join.pieces.end(),
                        "TakeOutUnjoined: a join with no via");
        join.keptBy = ViaKeptBy::k_None;
    }
    bool isKeptMore = true;
    while (isKeptMore) {
        isKeptMore = false;
        std::vector<std::uint32_t> open;
        for (const UnjoinedJoin& join : joins) {
            if (join.keptBy == ViaKeptBy::k_None) {
                std::ranges::transform(join.pieces, std::back_inserter(open),
                                       [](const solvers::PieceId piece) { return piece.value; });
            }
        }
        std::ranges::sort(open);
        std::vector<ViaKeptBy> found(joins.size(), ViaKeptBy::k_None);
        for (std::size_t k = 0; k < joins.size(); ++k) {
            if (joins[k].keptBy == ViaKeptBy::k_None) {
                found[k] = WhyViaKept(store, joins[k], *ViaOf(store, joins[k].pieces), open);
            }
        }
        for (std::size_t k = 0; k < joins.size(); ++k) {
            if (found[k] != ViaKeptBy::k_None) {
                joins[k].keptBy = found[k];
                isKeptMore = true;
            }
        }
    }
    std::vector<std::uint8_t> isViaOut(joins.size(), 0);
    for (std::size_t k = 0; k < joins.size(); ++k) {
        isViaOut[k] = joins[k].keptBy == ViaKeptBy::k_None ? 1 : 0;
        if (isViaOut[k] != 0) {
            const auto via = ViaOf(store, joins[k].pieces);
            store.Remove(*via);
            joins[k].pieces.erase(via);
        }
    }
    return isViaOut;
}

// Step 2 (the header): rounds of cuts of the stubs whose via went, each judged on the store as the round
// starts, until none changes. By join: whether its stub was cut.
std::vector<std::uint8_t> CutStubs(solvers::RouteCopper& store, const std::span<UnjoinedJoin> joins,
                                   const std::vector<std::uint8_t>& isViaOut)
{
    std::vector<std::uint8_t> isCut(joins.size(), 0);
    bool isChanged = true;
    while (isChanged) {
        isChanged = false;
        std::vector<std::optional<std::pair<std::size_t, double>>> keeps(joins.size());
        for (std::size_t k = 0; k < joins.size(); ++k) {
            if (isViaOut[k] != 0) {
                keeps[k] = KeepPoint(store, joins[k].pieces);
            }
        }
        for (std::size_t k = 0; k < joins.size(); ++k) {
            if (isViaOut[k] != 0 && CutBack(store, joins[k].pieces, keeps[k])) {
                isCut[k] = 1;
                isChanged = true;
            }
        }
    }
    return isCut;
}

JoinState StateAfter(const UnjoinedJoin& join, const bool isViaOut, const bool isCut)
{
    if (!isViaOut) {
        return JoinState::k_ViaKeptUnjoined;
    }
    if (join.pieces.empty()) {
        return JoinState::k_TakenOut;
    }
    return isCut ? JoinState::k_Trimmed : JoinState::k_ViaOutStubKept;
}

} // namespace

void TakeOutUnjoined(solvers::RouteCopper& store, const std::span<UnjoinedJoin> joins)
{
    const std::vector<std::uint8_t> isViaOut = TakeOutUnusedVias(store, joins);
    const std::vector<std::uint8_t> isCut = CutStubs(store, joins, isViaOut);
    for (std::size_t k = 0; k < joins.size(); ++k) {
        joins[k].state = StateAfter(joins[k], isViaOut[k] != 0, isCut[k] != 0);
    }
}

const char* ViaKeptByName(const ViaKeptBy why) noexcept
{
    switch (why) {
    case ViaKeptBy::k_Via:
        return "via";
    case ViaKeptBy::k_OtherLayer:
        return "other_layer";
    case ViaKeptBy::k_SameLayerEnd:
        return "same_layer_end";
    case ViaKeptBy::k_None:
        return "";
    }
    return "?";
}

const char* JoinStateName(const JoinState state) noexcept
{
    switch (state) {
    case JoinState::k_NoSite:
        return "no_site";
    case JoinState::k_Planned:
        return "planned";
    case JoinState::k_Placed:
        return "placed";
    case JoinState::k_Joined:
        return "joined";
    case JoinState::k_ViaKeptUnjoined:
        return "via_kept_unjoined";
    case JoinState::k_TakenOut:
        return "taken_out";
    case JoinState::k_Trimmed:
        return "trimmed";
    case JoinState::k_ViaOutStubKept:
        return "via_out_stub_kept";
    }
    return "?";
}

} // namespace perfboard::kernel
