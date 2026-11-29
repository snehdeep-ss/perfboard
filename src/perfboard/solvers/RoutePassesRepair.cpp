// RoutePasses' repair after new walls (RoutePasses.hpp, M7b-T10b: the thermal repair's rings), apart from the
// passes themselves (RoutePasses.cpp) to keep both files short.

#include "perfboard/solvers/RoutePasses.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <vector>

namespace perfboard::solvers {

// The connections `opened` (a repair's), drawn again: each tried once as the first pass tries, then passes
// over those still open (and what their tries open), then the via clean-up for those that are joined.
bool RoutePasses::RedrawOpened(const std::vector<std::uint32_t>& opened,
                               const std::function<bool()>& shouldStop)
{
    for (const std::uint32_t c : InOrder(opened)) {
        if (shouldStop()) {
            return false;
        }
        if (m_isDone[c] == 0) {
            (void)Try(c, 0); // other nets' copper as walls: nothing is taken out, so nothing opens
        }
    }
    if (!PassesKeepingBest(shouldStop)) {
        return false;
    }
    const std::int64_t viasBefore = m_store->GetViaCount();
    bool isGoingOn = true;
    for (std::size_t k = 0; isGoingOn && k < m_job.order.size(); ++k) {
        const std::uint32_t c = m_job.order[k];
        if (m_repairSet[c] != 0) {
            isGoingOn = !shouldStop();
            if (isGoingOn) {
                CleanVias(c);
            }
        }
    }
    m_counts.viasCleaned += viasBefore - m_store->GetViaCount();
    return isGoingOn;
}

bool RoutePasses::RunRepair(const std::function<bool()>& shouldStop, const PassWalls& newWalls,
                            RepairCounts& counts)
{
    if (shouldStop()) {
        return false; // before anything is taken out
    }
    SettleAll(); // the fallback may have joined connections since the passes set their flags
    const std::int64_t joinedBefore = JoinedCount();
    const std::vector<std::uint8_t> wasDone = m_isDone;
    std::vector<PieceId> tooNear;
    const std::span<const SearchCopper> live = m_store->GetLive();
    const std::span<const PieceId> ids = m_store->GetLiveIds();
    for (std::size_t i = 0; i < live.size(); ++i) {
        if (!live[i].isLocked && !newWalls.IsClear(live[i])) {
            tooNear.push_back(ids[i]);
        }
    }
    if (tooNear.empty()) {
        return true; // nothing of ours is too near a new wall: nothing is touched
    }
    // The pads' open layers are asked again, since walls were added. "Walled off on every layer" (0) stays:
    // walls are only ever added, and GetNoAccess counts those answers.
    for (std::optional<std::uint64_t>& known : m_legLayers) {
        if (known != 0U) {
            known.reset();
        }
    }
    counts.piecesTakenOut = static_cast<std::int64_t>(m_store->TakeOut(tooNear).pieces.size());
    SettleAll();
    std::vector<std::uint32_t> opened;
    m_repairSet.assign(m_isDone.size(), 0);
    for (std::uint32_t c = 0; c < m_isDone.size(); ++c) {
        if (wasDone[c] != 0 && m_isDone[c] == 0) {
            opened.push_back(c);
            m_repairSet[c] = 1;
        }
    }
    counts.takenOut = opened;
    const bool isDone = RedrawOpened(opened, shouldStop);
    // What the take-out opened, and what the repair's own tries opened in turn.
    for (std::size_t c = 0; c < m_repairSet.size(); ++c) {
        if (m_repairSet[c] != 0) {
            m_wasOpenedByRepair[c] = 1;
            ++counts.connectionsOpened;
            if (m_isDone[c] == 0) {
                ++counts.connectionsLeftOpen;
                counts.lost.push_back(static_cast<std::uint32_t>(c));
            }
        }
    }
    m_repairSet.clear();
    // The passes' gain takes the repair's net change, so the counts still add up to the connections joined.
    m_counts.drawnInPasses += JoinedCount() - joinedBefore;
    return isDone;
}

std::int64_t RoutePasses::GetRepairLeft() const noexcept
{
    std::int64_t left = 0;
    for (std::size_t c = 0; c < m_isDone.size(); ++c) {
        left += m_wasOpenedByRepair[c] != 0 && m_isDone[c] == 0 ? 1 : 0;
    }
    return left;
}

} // namespace perfboard::solvers
