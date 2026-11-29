// License: GPL-3.0-or-later (links KiCad).
//
// LoomCrossCheck (M7b-T7): a finished route checked piece by piece by KiCad's router. LoomCrossCheck.hpp says
// how and why.

#include "perfboard/kicad/LoomCrossCheck.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/KicadErrorText.hpp"
#include "perfboard/kicad/PnsCollisionReport.hpp"
#include "perfboard/kicad/PnsHeadless.hpp"
#include "perfboard/kicad/PnsPieces.hpp"
#include "perfboard/kicad/TracksHeldOff.hpp"

#include <board.h>
#include <ki_exception.h>
#include <memory>
#include <optional>
#include <pns_item.h>
#include <pns_node.h>
#include <pns_router.h>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::kicad {

namespace {

// KiCad's router with a fresh copy of the board, made as DetailRouter makes its own (`existing`: k_Clear
// holds the board's unlocked copper off while PNS copies it).
class FreshCopy
{
public:
    FreshCopy(BOARD& board, const ExistingTracks existing) : m_board(board)
    {
        if (PNS::ROUTER::GetInstance() != nullptr) {
            throw core::EngineException(core::ErrorCode::k_Conflict,
                                        "the cross-check needs KiCad's router, and a DetailRouter has it");
        }
        m_iface.SetBoard(&board);
        m_router = std::make_unique<PNS::ROUTER>();
        m_router->SetInterface(&m_iface);
        try {
            std::optional<TracksHeldOff> held;
            if (existing == ExistingTracks::k_Clear) {
                held.emplace(board);
            }
            m_router->SyncWorld();
        } catch (const IO_ERROR& error) {
            throw core::EngineException(core::ErrorCode::k_Internal,
                                        "KiCad's router failed to copy the board: " + KicadErrorText(error));
        }
    }

    ~FreshCopy() { m_router.reset(); } // the router first: it points at the interface

    FreshCopy(const FreshCopy&) = delete;
    FreshCopy& operator=(const FreshCopy&) = delete;
    FreshCopy(FreshCopy&&) = delete;
    FreshCopy& operator=(FreshCopy&&) = delete;

    [[nodiscard]] PNS::NODE& World() { return *m_router->GetWorld(); }

    // `track` as an item of KiCad's router (PnsPieces.hpp).
    [[nodiscard]] std::unique_ptr<PNS::ITEM> ItemOf(const TrackData& track)
    {
        return PieceItemOf(m_board, m_iface, track, "cross-check");
    }

private:
    BOARD& m_board;
    ScreenFreeIface m_iface;
    std::unique_ptr<PNS::ROUTER> m_router;
};

void Note(PNS::NODE& world, const PNS::ITEM& item, const TrackData& track, CrossCheck& check)
{
    ++check.pieces;
    std::vector<PieceHit> hits = HitsOf(world, item);
    if (!hits.empty()) {
        check.differences.push_back({track, std::move(hits)});
    }
}

} // namespace

namespace {

CrossCheck CheckRoute(BOARD& board, const std::vector<TrackData>& tracks, const ExistingTracks existing)
{
    FreshCopy copy(board, existing);
    PNS::NODE& world = copy.World();
    std::vector<PNS::ITEM*> items;
    items.reserve(tracks.size());
    for (const TrackData& track : tracks) {
        items.push_back(AddPiece(world, copy.ItemOf(track)));
    }
    CrossCheck check;
    for (std::size_t i = 0; i < tracks.size(); ++i) {
        Note(world, *items[i], tracks[i], check);
    }
    return check;
}

CrossCheck CheckEachAlone(BOARD& board, const std::vector<TrackData>& pieces)
{
    FreshCopy copy(board, ExistingTracks::k_Clear);
    PNS::NODE& world = copy.World();
    CrossCheck check;
    for (const TrackData& piece : pieces) {
        PNS::NODE* alone = world.Branch(); // the piece goes in a branch, dropped after its check
        const PNS::ITEM* item = AddPiece(*alone, copy.ItemOf(piece));
        Note(*alone, *item, piece, check);
        world.KillChildren();
    }
    return check;
}

// KiCad's own errors as ours (Zone B).
template <typename TCheck> CrossCheck Guarded(const TCheck& check)
{
    try {
        return check();
    } catch (const IO_ERROR& error) {
        throw core::EngineException(core::ErrorCode::k_Internal,
                                    "KiCad's router failed in the cross-check: " + KicadErrorText(error));
    }
}

} // namespace

CrossCheck CrossCheckRoute(BOARD& board, const std::vector<TrackData>& tracks, const ExistingTracks existing)
{
    return Guarded([&] { return CheckRoute(board, tracks, existing); });
}

CrossCheck CrossCheckEachAlone(BOARD& board, const std::vector<TrackData>& pieces)
{
    return Guarded([&] { return CheckEachAlone(board, pieces); });
}

} // namespace perfboard::kicad
