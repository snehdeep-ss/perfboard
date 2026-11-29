// LoomPourCheck (internal, L1-V2; the M7c plan's "T6a's rule and design", point 6): the pour check on a drawn
// Loom route (LoomPour.hpp says what it asks and why).
//
// - Only when a placed join has a via and a check was made (`check` not empty).
// - A cancel before the trial skips it, and one that came during it is seen right after it: either way the
//   cancel is returned, and the caller refuses the route as for a cancel anywhere else (nothing of it reaches
//   the board); a `pour_check` line says which.
// - A time stop does not skip it: a route cut short for time is still drawn on the board, so its join vias
// are
//   asked too (one trial import more, which can't be stopped part way: BACKLOG B748); the `pour_check` line
//   says so, with the trial's time.
// - A trial import that refuses the tracks gives no answer: every via stays, counted unchecked, and a
//   `pour_check` line says why (the real import reports the refusal).
//
// License: GPL-3.0-or-later (links KiCad through perfboard_kicad).

#pragma once

#include "perfboard/kernel/LoomDraw.hpp"
#include "perfboard/kernel/LoomPasses.hpp"
#include "perfboard/kernel/LoomPour.hpp"
#include "perfboard/kernel/RouteRequest.hpp"
#include "perfboard/kernel/Transaction.hpp"

#include <optional>

namespace perfboard::kernel {

// The check on `route` (the header); the trial's time into `timing.pourCheckMs`. A cancel, if one came
// before or during the trial (then the route must be refused).
[[nodiscard]] std::optional<ErrorInfo> CheckPours(OwnRoute& route, const PourCheck& check,
                                                  const StopCheck& stop, RouteTiming& timing);

} // namespace perfboard::kernel
