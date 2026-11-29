// LoomPourCopper (internal, L1-V2): what becomes of a join (LoomPour.hpp) whose via KiCad's fill did not
// join: the store's side of it. Split from LoomPour so each file stays short.
//
// No KiCad: in perfboard_kernel, so its unit test runs without KiCad.
//
// License: GPL-3.0-or-later.

#pragma once

#include "perfboard/solvers/PathSearch.hpp"
#include "perfboard/solvers/RouteCopper.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace perfboard::kernel {

// What became of one walled-in pad's join.
enum class JoinState : std::uint8_t {
    k_NoSite,          // no via site: nothing placed (`PourJoin::why` says why)
    k_Planned,         // a site, not placed (placing off)
    k_Placed,          // placed, not asked: no pour check ran (none was made, a cancel came first, or the
                       // trial import refused the tracks)
    k_Joined,          // the pour check found its via joined to the fill: the join stands
    k_ViaKeptUnjoined, // not joined, but another via of its net, or a track of its net from another layer,
                       // ends on the via (or a track of the stub's layer the stub can't hold): kept as
                       // routing
    k_TakenOut,        // not joined, and nothing else touched it: via and stub taken out
    k_Trimmed, // not joined: the via taken out, the stub cut back to where other copper of its net ends
    k_ViaOutStubKept, // not joined: the via taken out, the stub kept whole (other copper touches its end)
};

// The state's name in the trace ("no_site", "joined", ...).
[[nodiscard]] const char* JoinStateName(JoinState state) noexcept;

// Why an unjoined join's via was kept (TakeOutUnjoined's step 1), the strongest first.
enum class ViaKeptBy : std::uint8_t {
    k_Via,          // another via of its net touches it
    k_OtherLayer,   // a track of its net on another layer than the stub's touches it
    k_SameLayerEnd, // a track of the stub's layer touches it where the stub can't hold it: kept, but then it
                    // joins one layer only (KiCad's `via_dangling`; BACKLOG B747)
    k_None,         // not kept
};

// The reason's name in the trace ("via", "other_layer", "same_layer_end"; "" for k_None).
[[nodiscard]] const char* ViaKeptByName(ViaKeptBy why) noexcept;

// One join whose via the fill did not join (TakeOutUnjoined).
struct UnjoinedJoin
{
    // Its pieces in the store: the stub's legs from the pad, then the via; updated to what is left.
    std::vector<solvers::PieceId> pieces;
    std::size_t stubLayer = 0;             // an index into the routing facts' copper layers
    JoinState state = JoinState::k_Placed; // set by TakeOutUnjoined
    ViaKeptBy keptBy = ViaKeptBy::k_None;  // set by TakeOutUnjoined: why its via stayed
};

// Takes out what is not needed of `joins`, in two steps, so the answer does not hang on their order:
// 1. Each via stays when another via, or a track on another layer, touches it, or a track of the stub's layer
//    that touches it where the stub's last leg can't hold it (k_ViaKeptUnjoined, `keptBy` says which), all
//    judged on the store as it is before anything goes. The pieces of an unjoined join whose via may still go
//    never keep a via (step 2 may cut them); those of a join whose via is kept do, so step 1 goes round
//    again until no more via is kept (the kept set only grows). Then every other via goes.
// 2. Each stub whose via went is cut back from the via's end to the farthest point other copper touches
//    (k_Trimmed; k_ViaOutStubKept when that is its end), or goes whole (k_TakenOut). Every stub is judged on
//    the store as it is at the start of a round; the rounds go on until no stub changes, so no stub is left
//    held by copper that a later cut took away: no free end.
void TakeOutUnjoined(solvers::RouteCopper& store, std::span<UnjoinedJoin> joins);

} // namespace perfboard::kernel
