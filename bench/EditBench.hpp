// EditBench: edit timings and the memory soak for perfboard-bench (M2-T11, exit checks 3 and 4).
//
// - RunEditBench: through the real kernel::Session, one-op edits (PlaceAt: the footprint moved 1 mm to
//   the right, same angle and side), each followed by a one-step undo. Footprints are taken in ID order,
//   locked ones skipped, round and round. One warm-up pass over every footprint first (the first edit of
//   a footprint still builds caches), then the measured edits. Times are ApplyResult::durationMs: the
//   whole call (plan + commit + ratsnest + metrics + model sync + journal); no zone refill, no fingerprint.
//   The model sync (M4-T6) is also timed on its own: ApplyResult::modelSyncMs, one per edit and per undo.
//   Every result is checked: each edit commits, each undo brings the metrics back to the loaded board's,
//   with no net left changed, and at the end the board's fingerprint is the loaded one again.
// - RunSoak: the same edit + undo pairs, many times, with the heap measured (glibc mallinfo2). Two parts,
//   one after the other (one board per process): through kicad::BoardEditor alone (nothing is kept
//   between pairs, so any growth is a leak: exit check 4), then through Session (its journal keeps two
//   entries per pair on purpose, so growth there is the journal's size).
//
// Program code of perfboard-bench, not part of the perfboard_bench library (it uses kicad and kernel).
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

namespace perfboard::bench {

struct EditBenchResult
{
    std::int64_t footprintsEdited = 0; // unlocked footprints, each edited in turn
    std::int64_t warmupEdits = 0;      // one pass over them, not timed
    std::vector<double> applyMs;       // one per measured edit, in order
    std::vector<double> undoMs;
    std::vector<double> modelSyncMs; // the model sync inside each measured edit and undo (two per edit)
    // FNV-1a over every measured edit's metrics after apply: two runs of the same build on the same
    // board must print the same digest.
    std::uint64_t resultsDigest = 0;
    // Edits that broke a rule above (not committed, metrics not back, nets not restored). Must be 0.
    std::int64_t problems = 0;
    bool isFingerprintRestored = false; // after the last undo, the board is exactly the loaded one
};

// `edits` >= 1 (checked, also in Release builds). Needs a running HeadlessProgram and no other loaded
// board. Throws core::EngineException if the board can't be loaded or has no unlocked footprint.
[[nodiscard]] EditBenchResult RunEditBench(const std::filesystem::path& boardPath, std::int64_t edits);

// The heap in use (glibc mallinfo2: small blocks + mmapped blocks), in bytes.
struct HeapSample
{
    std::int64_t pair = 0; // after this many edit + undo pairs
    std::int64_t heapBytes = 0;
};

struct SoakPart
{
    std::vector<HeapSample> samples; // every 1,000 pairs, and after the last one
    std::int64_t problems = 0;       // pairs whose undo didn't bring the metrics back; must be 0
};

struct SoakResult
{
    std::int64_t pairs = 0;
    SoakPart editor;  // kicad::BoardEditor: apply + RestorePlacements, nothing kept
    SoakPart session; // kernel::Session: Apply + Undo, the journal grows
};

// The pair from which growth is measured (exit check 4: "between pair 1,000 and pair 10,000").
inline constexpr std::int64_t k_soakGrowthFromPair = 1'000;

// `pairs` > k_soakGrowthFromPair (checked, also in Release builds). Same requirements and errors as
// RunEditBench.
[[nodiscard]] SoakResult RunSoak(const std::filesystem::path& boardPath, std::int64_t pairs);

} // namespace perfboard::bench
