// RoutePasses' via clean-up (RoutePasses.hpp), apart from the first pass and the passes (RoutePasses.cpp) to
// keep both files short.

#include "perfboard/solvers/RoutePasses.hpp"
#include "perfboard/solvers/RoutePieces.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <iterator>
#include <optional>
#include <span>
#include <vector>

namespace perfboard::solvers {

bool RoutePasses::RunCleanUp(const std::function<bool()>& shouldStop)
{
    const std::int64_t viasBefore = m_store->GetViaCount();
    bool isGoingOn = true;
    for (std::size_t k = 0; isGoingOn && k < m_job.order.size(); ++k) {
        isGoingOn = !shouldStop();
        if (isGoingOn) {
            CleanVias(m_job.order[k]);
        }
    }
    m_counts.viasCleaned += viasBefore - m_store->GetViaCount();
    return isGoingOn;
}

// The clean-up's new copper for connection c (the header): a path with no via on one of the job's layers,
// passing nothing, between the copper still joined to its two pads, written into the store.
std::optional<FoundPath> RoutePasses::RedrawWithNoVia(const std::uint32_t c, std::vector<PieceId>& written)
{
    const Connection& pads = m_job.connections[c];
    std::optional<FoundPath> path;
    for (std::size_t layer = 0; layer < m_facts->copperLayers.size() && !path; ++layer) {
        if (((m_job.layers >> layer) & 1U) != 0) {
            path = Search(c, 0, k_passReachNm, std::uint64_t{1} << layer, m_closed[c]);
        }
    }
    if (!path || path->corners.size() < 2) {
        Tell(c, PlainCleanUpMark(), TryOutcome::k_NoPath, nullptr, 0);
        return std::nullopt;
    }
    std::vector<SearchCopper> pieces = PathCopper(*path, pads, *m_board, *m_facts);
    DropCopperAlreadyThere(pieces); // what other connections of the net still have on the same line
    const CopperInWay inWay = FindCopperInWay(pieces, *m_store, *m_facts);
    if (IsRefused(pieces, true, inWay.others, inWay.hasOwnViaClash)) {
        for (const Failing& failed : FailingPieces(c, pieces, PlainCleanUpMark(), true, *path)) {
            if (failed.reason == RefusalReason::k_Walls) {
                m_closed[c].push_back(failed.piece);
            }
        }
        Tell(c, PlainCleanUpMark(), TryOutcome::k_Refused, &*path, 1);
        return std::nullopt;
    }
    SplitAtJoins(JoinsOf(*path), *path);
    written.reserve(pieces.size());
    for (const SearchCopper& piece : pieces) {
        written.push_back(m_store->Add(piece, c));
    }
    return path;
}

// The connection's own copper in the store (the pieces made for it), and whether a via is among them.
std::vector<PieceId> RoutePasses::OwnCopper(const std::uint32_t c, bool& hasVia) const
{
    std::vector<PieceId> own;
    hasVia = false;
    const std::span<const SearchCopper> live = m_store->GetLive();
    const std::span<const PieceId> ids = m_store->GetLiveIds();
    for (std::size_t i = 0; i < live.size(); ++i) {
        if (m_store->GetConnection(ids[i]) == c) {
            own.push_back(ids[i]);
            hasVia = hasVia || live[i].kind == CopperKind::k_Via;
        }
    }
    return own;
}

void RoutePasses::CleanVias(const std::uint32_t c)
{
    if (m_job.isTried[c] == 0 || m_isDone[c] == 0) {
        return;
    }
    const Connection& pads = m_job.connections[c];
    const std::optional<CopperChain> chain = m_store->FindChain(pads.from, pads.to);
    if (!chain || chain->vias == 0) {
        return;
    }
    // Only the connection's own copper is replaced, and only if it has a via.
    bool hasVia = false;
    const std::vector<PieceId> own = OwnCopper(c, hasVia);
    if (!hasVia) {
        return;
    }
    std::vector<std::uint32_t> ofNet; // its net's connections done now: each must stay joined
    std::ranges::copy_if(m_netConnections[pads.net.value], std::back_inserter(ofNet),
                         [this](const std::uint32_t k) { return m_isDone[k] != 0; });
    const CopperMark mark = m_store->Save();
    (void)m_store->TakeOut(own);
    std::vector<PieceId> written;
    std::optional<FoundPath> path;
    // If other copper of the net still joins the pads, the copper taken out was not needed: nothing to draw.
    if (!m_store->AreJoined(pads.from, pads.to)) {
        path = RedrawWithNoVia(c, written);
        if (!path) {
            m_store->PutBack(mark);
            return;
        }
    }
    const bool isKept = IsCleanUpGain(c, *chain, written, ofNet);
    Tell(c, PlainCleanUpMark(), isKept ? TryOutcome::k_Kept : TryOutcome::k_NotKept, path ? &*path : nullptr,
         0, {}, isKept ? std::span<const PieceId>(written) : std::span<const PieceId>());
    if (!isKept) {
        m_store->PutBack(mark);
        return;
    }
    Settle(pads.net.value);
}

// The clean-up's rule for a gain (the header): the chain between the pads has fewer vias and is at most a
// via's price longer for each via saved (the chain can run over other connections' copper, whose vias stay:
// only the vias saved count), none of the new copper is loose, and every connection of `ofNet` is joined.
bool RoutePasses::IsCleanUpGain(const std::uint32_t c, const CopperChain& chain,
                                const std::span<const PieceId> written,
                                const std::span<const std::uint32_t> ofNet) const
{
    const Connection& pads = m_job.connections[c];
    const std::optional<CopperChain> now = m_store->FindChain(pads.from, pads.to);
    const bool isBetter =
        now.has_value() && now->vias < chain.vias &&
        now->lengthNm <= chain.lengthNm + (m_job.viaCostNm * (chain.vias - now->vias)) &&
        std::ranges::none_of(written, [this](const PieceId id) { return m_store->IsLoose(id); });
    return isBetter && std::ranges::all_of(ofNet, [this](const std::uint32_t k) {
               return m_store->AreJoined(m_job.connections[k].from, m_job.connections[k].to);
           });
}

} // namespace perfboard::solvers
