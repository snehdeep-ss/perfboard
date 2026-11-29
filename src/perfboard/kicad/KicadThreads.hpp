// KicadThreads: the size of KiCad's thread pool, asked for by each kind of work (M5-T7a, ADR-0019 point 6).
//
// The pool is the process's own (GetKiCadThreadPool), and every KiCad call runs on the one board thread
// (ADR-0013), so two asks never meet. Changing its size costs 2.6 to 3.3 ms (M5-T3), more than a scoped DRC
// can pay on every edit, so the size changes only when the size wanted differs from the size it has: a run of
// scoped DRCs stays at its size, and so does a run of full DRCs.
//
// Who asks: a scoped DRC (ScopedDrc) wants its own size (k_scopedDrcThreads unless the Session's options set
// another: SessionOptions::scopedDrcThreads, for the check program's pool table); a full DRC
// (BoardInspector::RunFullDrc), a zone refill, a route import (BoardEditor), a library load
// (FootprintLibraries), a route and a picture (Session) want all of them, as KiCad makes the pool at
// start-up. Other KiCad work (a placement commit, building the model, the views) takes the pool as it is
// (BACKLOG B456).
//
// A plain public header (no KiCad types; KiCad is in the .cpp), so the Session can ask too.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <cstddef>
#include <cstdint>

namespace perfboard::kicad {

// A scoped DRC's pool: waking more threads costs more than its checks (M5-T3: 2 beat 8 on every board).
// M5-T7b's pool table kept 2 (build machine, quiet; One-Air-Max, Apply plus the scoped check, p99: 26.2 ms at
// 1 thread, 25.1 at 2, 24.0 at 4): the plan changes it only for a size with a p99 at least 20 % lower, and 4
// is 4.4 % lower.
inline constexpr std::size_t k_scopedDrcThreads = 2;

enum class ThreadUse : std::uint8_t {
    k_All, // as many as KiCad gives itself at start-up (its "maximum threads" setting; 0: one per core)
};

// The size KiCad gives its pool at start-up, what ThreadUse::k_All asks for: its "maximum threads" setting,
// or one per hardware thread when that is 0.
[[nodiscard]] std::size_t CountAllKicadThreads();

// Makes KiCad's pool the size `use` wants, or `threads` big, if it isn't already. Waits for any task in it
// first (the pool's own reset). The new threads run at the normal priority (KiCad's start-up lowers it,
// which only matters beside a GUI). Needs a running HeadlessProgram. `threads` must be at least 1.
void SizeKicadThreadPool(ThreadUse use);
void SizeKicadThreadPool(std::size_t threads);

} // namespace perfboard::kicad
