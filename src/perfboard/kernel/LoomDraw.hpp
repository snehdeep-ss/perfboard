// LoomDraw (internal, M7-T12g; moved out of SessionLoom.cpp): drawing one connection of a Loom route with
// KiCad's router (Loom 2.0: the fallback, LoomFallback.hpp, and the trace's look, LoomLook.hpp); when to stop
// between connections; M7b-T2: how the trace names a connection and a drawing try.
//
// License: GPL-3.0-or-later (links KiCad through perfboard_kicad).

#pragma once

#include "perfboard/kernel/LoomPlan.hpp"
#include "perfboard/kernel/LoomTrace.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kicad/DetailRouter.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <string_view>

namespace perfboard::kernel {

// Whether to stop between connections: the caller's cancel (JOB_CANCELLED) or the job's time budget
// (ROUTER_TIMEOUT), with the reason; nothing to go on.
using StopCheck = std::function<std::optional<ErrorInfo>()>;

// Draws connection i: along its plan, or, with none, on its layers in turn. M7-T12f: a planned try that stops
// near its end pad is drawn once more at once from that pad, along the same plan reversed, in the same mode.
[[nodiscard]] kicad::DrawTry DrawOne(kicad::DetailRouter& router, const LoomPlan& plan, std::uint32_t i,
                                     kicad::DrawMode mode);

// The try left its connection undrawn: it failed, or PNS couldn't start it.
[[nodiscard]] bool IsLeft(const kicad::DrawTry& attempt) noexcept;

// M7b-T2: a trace line (LoomTrace.hpp) for event `event` about connection i: "c" (its index), "net", and its
// two pads "from" and "to" ("U5.17").
[[nodiscard]] TraceLine TraceConnection(std::string_view event, const LoomPlan& plan, std::uint32_t i);

// M7b-T2: a drawing try by KiCad's router (Loom 2.0: the fallback's, `stage`): `connection`
// (TraceConnection's line, event "draw") with the try's outcome and counts.
[[nodiscard]] TraceLine TraceDraw(TraceLine connection, std::string_view stage,
                                  const kicad::DrawTry& attempt);

} // namespace perfboard::kernel
