// License: GPL-3.0-or-later (links KiCad).
//
// PnsCacheCheck (M7-T12s): PnsCacheCheck.hpp says what and why.

#include "perfboard/kicad/PnsCacheCheck.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/core/EngineException.hpp"

#include <array>
#include <board.h>
#include <cstddef>
#include <geometry/seg.h>
#include <math/vector2d.h>
#include <netinfo.h>
#include <optional>
#include <pns_node.h>
#include <pns_segment.h>
#include <string>

namespace perfboard::kicad {

namespace {

// A 0.2 mm track of `net`, 1 mm long on the first copper layer, made in `slot` (where it lies doesn't change
// a clearance). Its owner is `world`: an owner is what puts its clearances in the long-lived cache. `emplace`
// ends the slot's old track first and makes the new one in the very same memory.
const PNS::SEGMENT& MakeTrack(std::optional<PNS::SEGMENT>& slot, const PNS::NODE& world, NETINFO_ITEM* net)
{
    constexpr int k_lengthNm = 1'000'000;
    constexpr int k_widthNm = 200'000;
    PNS::SEGMENT& track = slot.emplace(SEG(VECTOR2I(0, 0), VECTOR2I(k_lengthNm, 0)), net);
    track.SetLayer(0);
    track.SetWidth(k_widthNm);
    track.SetOwner(&world);
    return track;
}

// The board's first two nets (net 0 is "no net"); a missing one is null.
std::array<NETINFO_ITEM*, 2> TwoNets(const BOARD& board)
{
    std::array<NETINFO_ITEM*, 2> nets{};
    std::size_t found = 0;
    for (NETINFO_ITEM* net : board.GetNetInfo()) {
        if (net->GetNetCode() > 0) {
            nets.at(found++) = net;
            if (found == nets.size()) {
                break;
            }
        }
    }
    return nets;
}

} // namespace

void CheckCacheForgetsFreedItems(const PNS::NODE& world, const BOARD& board)
{
    const std::array<NETINFO_ITEM*, 2> nets = TwoNets(board);
    if (nets[1] == nullptr) {
        return;
    }
    PNS::RULE_RESOLVER* const rules = world.GetRuleResolver();
    PB_ASSERT_ALWAYS(rules != nullptr, "CheckCacheForgetsFreedItems: PNS's copy has no rule resolver");
    constexpr bool k_isUsingEpsilon = false;
    std::optional<PNS::SEGMENT> anchorSlot;
    const PNS::SEGMENT& anchor = MakeTrack(anchorSlot, world, nets[0]);
    // A track of the anchor's own net: no clearance (KiCad answers -1), and the answer is cached.
    std::optional<PNS::SEGMENT> reusedSlot;
    const PNS::SEGMENT* const firstTrack = &MakeTrack(reusedSlot, world, nets[0]);
    const int sameNet = rules->Clearance(firstTrack, &anchor, k_isUsingEpsilon);
    // It is freed without telling the cache (as a line frees its own via), and a track of the other net made
    // in its memory.
    const PNS::SEGMENT& second = MakeTrack(reusedSlot, world, nets[1]);
    PB_ASSERT_ALWAYS(&second == firstTrack,
                     "CheckCacheForgetsFreedItems: the new track isn't at the old place");
    const int atSameAddress = rules->Clearance(&second, &anchor, k_isUsingEpsilon);
    std::optional<PNS::SEGMENT> elsewhereSlot;
    const int fresh = rules->Clearance(&MakeTrack(elsewhereSlot, world, nets[1]), &anchor, k_isUsingEpsilon);
    if (fresh <= 0 || fresh == sameNet) {
        return; // the rules give both nets the same answer, so a leftover couldn't be told apart
    }
    if (atSameAddress != fresh) {
        const std::string answers = std::to_string(atSameAddress) + " nm where a fresh look-up gives " +
                                    std::to_string(fresh) + " nm (-1: none)";
        throw core::EngineException(core::ErrorCode::k_Internal,
                                    "KiCad's router gave a new track a freed track's clearance, " + answers +
                                        ": KiCad patch 0010 is missing or broken; run scripts/bootstrap.sh, "
                                        "then scripts/build.sh");
    }
}

} // namespace perfboard::kicad
