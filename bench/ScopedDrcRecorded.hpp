// ScopedDrcRecorded: perfboard-scoped-drc-check's recorded edits (M5-T11, exit check 7): an AI's edits from a
// saved head-to-head run, judged in place of part 1's seeded ones. The run's file holds request lines
// (`apply` and `undo`, the undos with the AI session's own revisions; scripts/ai-run-edits.py writes them
// from the run's journal); the start's file holds the requests that made the board the AI was given. Each
// edit is made as the AI made it and judged by JudgedPass (ScopedDrcJudgedPass.hpp), the parts pass after
// each.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "ScopedDrcCheckOptions.hpp"
#include "perfboard/kernel/Session.hpp"

#include <nlohmann/json.hpp>

namespace perfboard::bench {

// Applies options.start's requests unchecked (each must be an apply that commits), then judges each of
// options.recorded's edits. An edit the planner now refuses is counted and left out, and so is an undo that
// would take back nothing here; the AI's later revisions still map onto this session's. The board after the
// last edit is saved where options.saveCopy says. Throws core::EngineException on a file that doesn't read or
// parse, or an undo to a revision the AI's session never had.
[[nodiscard]] nlohmann::json RunRecorded(kernel::Session& session, const ScopedDrcCheckOptions& options);

} // namespace perfboard::bench
