// OwnKicadThread: runs KiCad work on a thread of its own and waits for it (L1-T3).
//
// KiCad keeps some state per thread: its item-ID generator (kiid.cpp: every new item draws an ID from it) and
// its version-control context (text_eval_vcs.cpp: a project load sets it). The board thread's next ID is part
// of a session's determinism (B447: two sessions with the same edits must draw the same IDs), so work that
// only reads the session's board or files, but would draw IDs or load a project, runs here: the exports
// (BoardWriter's ExportBoardFiles; BoardDowngrade's copy for an older KiCad; the board's fingerprint and
// hashes, BoardFingerprint, B809; the pads' read ReadRoutingApart, M5-T18; the placement tries' copper
// check CheckPlacedCopper, L1-P1). The new thread's ID generator
// is seeded with k_ownThreadItemIdSeed first, so the same work gives the same IDs, whatever the caller's
// thread drew before. That seed is not the board thread's (BoardLoader's k_itemIdSeed): the two threads draw
// different sequences, so an item an export makes (a barcode a downgrade turns into polygons, accepted as a
// loss) never takes an ID the session drew for an item still on the board. The caller waits, so nothing runs
// beside the caller's own KiCad work. An exception from the work is thrown again on the caller's thread.
//
// Internal to the kicad library (a plain header, but only the library's own exports should need it).
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <cstdint>
#include <functional>

namespace perfboard::kicad {

// The ID seed of every thread RunOnOwnKicadThread starts: fixed, and not BoardLoader's k_itemIdSeed (1).
inline constexpr std::uint32_t k_ownThreadItemIdSeed = 0x9e3779b9U;

void RunOnOwnKicadThread(const std::function<void()>& work);

} // namespace perfboard::kicad
