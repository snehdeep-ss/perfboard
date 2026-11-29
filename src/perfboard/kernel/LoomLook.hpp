// LoomLook (internal, M7b-T2; split out of SessionLoom.cpp): the trace's lines about a Loom route as a whole
// (LoomTrace.hpp): its first line, each stage, and at the end what Loom left, a look at each connection left
// on a copy of the board with nothing drawn, and KiCad's own list of what is left after the import. The lines
// of each try are LoomPasses.cpp's; the fallback's drawing tries are LoomDraw.hpp's.
//
// None of it may cost a route: the looks after the drawing catch what they throw, say it once
// (LoomTrace::Fail), and let the route finish.
//
// License: GPL-3.0-or-later (links KiCad through perfboard_kicad).

#pragma once

#include "perfboard/kernel/LoomPlan.hpp"
#include "perfboard/kernel/LoomTrace.hpp"
#include "perfboard/kernel/SessionTypes.hpp"
#include "perfboard/kicad/BoardViews.hpp"

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

class BOARD;

namespace perfboard::kernel {

// The trace, if `options` names a file (else nothing), with its first line ("route": the connections, the
// prices, the plan's time, whether the fallback is on for this route, `isFallbackOn`, and since M7c the
// plan's vias, `planned_vias`: BACKLOG B433).
[[nodiscard]] std::optional<LoomTrace> OpenTrace(const SessionOptions& options, const LoomPlan& plan,
                                                 double planMs, bool isFallbackOn);

// A "stage" line (its name, its wall time, the connections left); then the trace is flushed. Nothing if
// `trace` is null (off).
void TraceStage(LoomTrace* trace, std::string_view name, double ms, std::span<const std::uint32_t> left);

// One "left" line per connection `left` holds (its pads and other nets' pads within 0.5 mm), then each one
// looked at on a copy of `board` with nothing drawn ("left_on_empty_board": our search, solvers::PathSearch,
// as the passes search, with the board's walls, and by the fine search alone from each end; KiCad's router
// alone, walk-around, along its plan and with no plan on its layers). It makes its own DetailRouter: call it
// only when the fallback's is gone.
// The board isn't changed. A failure is caught and said (LoomTrace::Fail).
void LookOnEmptyBoardSafely(BOARD& board, const LoomPlan& plan, std::span<const std::uint32_t> left,
                            LoomTrace& trace);

// A "kicad_left" line: KiCad's own list of what is left (`unrouted`, asked here), Loom's count, its tracks'
// hash; then the trace is flushed. A failure is caught and said (LoomTrace::Fail).
void TraceKicadLeftSafely(LoomTrace& trace,
                          const std::function<std::vector<kicad::UnroutedConnection>()>& unrouted,
                          std::int64_t loomFailed, const std::string& tracksSha256);

} // namespace perfboard::kernel
