// LoomFallback (internal, M7b-T8; ADR-0020 point 13; the M7b plan's "The rule for T6 to T10", point 7): the
// last resort for what Loom's own passes leave. After the passes and the via clean-up, each connection still
// left gets one try by KiCad's push-and-shove router (PNS) in shove mode along its planned way, as Loom 1.0's
// shove retry drew, on PNS's copy of the board loaded with Loom's copper.
//
// - It runs only when the job turns it on (RouteRequest::loomFallback; off by default since the user's
//   Q18 a). With nothing left, KiCad's router isn't started at all.
// - Our copper stays the truth. Shove may move other nets' copper, so after a try the store's copper of every
//   net whose copper in PNS's copy changed is replaced by what the copy holds for it. The try is kept only
//   if, on the store, every connection joined before is still joined, the tried one is joined, none of the
//   replaced copper is loose (solvers::RouteCopper's rules, which are KiCad's), and every piece that came in
//   keeps our own clearances from the other copper, hole to hole from its own net's vias too (PNS can stack
//   two vias of a net: BACKLOG B361, B379). If not, the store and PNS's copy are put back exactly. PNS's own
//   rule for keeping a route (ADR-0020 point 5) has run before that, inside the try.
// - A connection an earlier try joined by chance is passed over. An arc, or a via that isn't a through via,
//   in a touched net's copper (the store holds straight tracks and through vias only) means the try isn't
//   kept.
// - The tries go in the plan's order. `stop` is asked before each: a stop for time ends the tries there with
//   what is kept (FallbackCounts::isCutShort), a cancel is returned as the reason.
// - Afterwards the store's pieces of the touched nets are no longer tied to connections. So nothing may run
//   on it but counts, reading it out, and the thermal repair (M7b-T10b, solvers::RoutePasses::RunRepair),
//   which works by what is joined and needs no such tie (its via clean-up passes such copper over).
// - The same route every time: PNS's copy is loaded in the store's order of making, read back sorted
//   (DetailRouter::CollectTracks), and the touched nets are taken in by name.
//
// It makes a DetailRouter: none other may live meanwhile (and no cross-check). KiCad's own failures come out
// as core::EngineException, as from any drawing by DetailRouter.
//
// License: GPL-3.0-or-later (links KiCad through perfboard_kicad).

#pragma once

#include "perfboard/kernel/LoomDraw.hpp"
#include "perfboard/kernel/LoomPlan.hpp"
#include "perfboard/kernel/LoomTrace.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/solvers/RouteCopper.hpp"

#include <cstdint>
#include <optional>

class BOARD; // KiCad's

namespace perfboard::kernel {

struct FallbackCounts
{
    std::int64_t tries = 0;  // connections KiCad's router tried
    std::int64_t drawn = 0;  // of those, kept
    bool isCutShort = false; // the job's time ran out before every connection left had its try
    // Whether a clock limit of KiCad's router may have fired (DetailRouter::MayHaveHitTimeLimit), and, if
    // counted, how often each did (-1: not counted).
    bool mayHaveHitTimeLimit = false;
    std::int64_t walkaroundLimitsFired = -1;
    std::int64_t shoveLimitsFired = -1;
    double slowestCallMs = 0.0; // the slowest single call into KiCad's router
};

// Tries every tried connection of `plan` that `store`'s copper doesn't join (the header). `store` must hold
// the drawing the passes ended with, made for `plan`'s model and facts. With a trace (null: off): a `draw`
// line with stage "fallback" for every try, whether it was kept and, since M7c (BACKLOG B438), the store's
// numbers of the vias a kept try made (`new_vias`) and of those it took out and put in again on the same spot
// (`same_vias`: old, new, old, new, ...; LoomTrace.hpp's TraceSwappedVias).
[[nodiscard]] std::optional<ErrorInfo> DrawLeftWithKicad(BOARD& board, const LoomPlan& plan,
                                                         solvers::RouteCopper& store, const StopCheck& stop,
                                                         bool isCountingTimeLimits, FallbackCounts& counts,
                                                         LoomTrace* trace = nullptr);

} // namespace perfboard::kernel
