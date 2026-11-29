// Journal: the append-only history of one board session (feat 5: a journal with reasons and sources,
// undo to any revision, and a replay that proves the result).
//
// Every committed transaction and every undo is one entry with the next revision. Revisions only grow
// and entries are never changed or removed (Q2): undo is a NEW entry that brings back an older state, and
// "redo" is an undo to a later revision. Revision 0 is the board as loaded; entry k has revision k.
//
// Each entry keeps the steps that reverse it: a kicad::UndoRecord for placement (ADR-0012: KiCad's exact
// angle, text states, nets KiCad changed) or a routing step for a route (D1-T13, ADR-0016 point 7) and for a
// refill of the copper pours (M5-T10: a routing step with no created or removed items). That is
// true for undo entries too (their steps are the "redo records" BoardEditor returns), so UndoPath can walk
// back through any mix of entries the same way.
//
// No wall-clock time in entries: the same work gives the same journal (determinism, S-12).

#pragma once

#include "perfboard/core/Result.hpp"
#include "perfboard/kernel/Op.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardFingerprint.hpp"
#include "perfboard/kicad/SpecctraRouter.hpp"
#include "perfboard/kicad/TrackData.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace perfboard::kernel {

// An op as it was applied: the op itself (with rationale and sources) and the footprint it resolved to.
struct JournalOp
{
    Op op;
    std::string footprintId;

    bool operator==(const JournalOp&) const = default;
};

// One routing edit, as an undo step: kicad::BoardEditor::RestoreRouting reverses it with `record`. A refill
// (M5-T10) is one too, with no items: its summary holds the fills after it (their zone-layer hashes). The
// journal file keeps only the summary (D1-T13 Q1 a, user 2026-10-24), so a journal read from a file has no
// record: such a journal is only replayed, and replay makes every edit again, with its record
// (Session::Replay).
struct RoutingStep
{
    kicad::RoutingSummary summary;
    std::optional<kicad::RoutingRecord> record; // in memory only; never in the journal file

    // Two steps are equal when their summaries are: what a replay must give again.
    bool operator==(const RoutingStep& other) const { return summary == other.summary; }
};

// One step of reversing an entry: a placement record (RestorePlacements) or a routing step (RestoreRouting).
using UndoStep = std::variant<kicad::UndoRecord, RoutingStep>;

struct JournalEntry
{
    // k_Refill (M5-T10, B7): every copper pour refilled (kicad::BoardEditor::RefillAllZones), its own entry.
    enum class Kind : std::uint8_t { k_Apply, k_Undo, k_Route, k_Refill };

    std::uint64_t revision = 0; // set by Journal::Append
    Kind kind = Kind::k_Apply;
    std::string intent;
    std::optional<std::uint64_t> expectRevision; // as the caller sent it
    std::uint64_t undoneToRevision = 0;          // k_Undo only: the revision whose state it brought back
    std::vector<JournalOp> ops;                  // k_Apply only: the ops applied, in order
    // Reverses this entry exactly, step by step in this order: one placement record for k_Apply, one routing
    // step for k_Route and for k_Refill (with no items), the redo steps of whatever it reversed for k_Undo.
    std::vector<UndoStep> undo;
    std::vector<kicad::FootprintSnapshot> after; // each footprint a placement step touched, after the entry
    std::optional<kicad::BoardFingerprint> fingerprint; // the board's fingerprint after, if one was computed
    // k_Route only (D1-T13): the router's run and the session file it gave, which replay takes in again
    // instead of running the router. A Loom route (M7-T5) keeps its track list instead of a session.
    kicad::RouterRun router;
    std::string session;
    std::vector<kicad::TrackData> tracks;
};

// Where one entry's bytes go (M3-T10). An estimate of its memory: each struct's own size plus the length of
// every string in it (not the allocator's extra space; short strings that live inside the string object
// are counted twice). The same entry always gives the same numbers.
struct EntryBytes
{
    // the undo record: footprints before (with their texts), the nets changed and the saved fills of zones
    // inside parts (M5-T10, B477: UndoRecord::partFillsBytes)
    std::size_t before = 0;
    std::size_t after = 0; // the footprints after (with their texts)
    std::size_t ops = 0;   // the ops as applied: IDs, rationale, sources, the footprint each resolved to
    // routing steps (their item IDs and texts; the saved fills: kicad::SavedFillBytes; since L1-F2 the
    // record's other lists too: the tracks' order, the fills' hashes, the zone overrides, the nets KiCad
    // changed, the groups' members) and a route entry's router run and session file (D1-T13)
    std::size_t routing = 0;
    std::size_t other = 0; // the entry itself, its intent and fingerprint
    // Parts of the above, to see what a leaner entry could save:
    std::size_t ids = 0;   // every ID string (footprints, texts, net-changed items, resolved ops; not the
                           // op's own reference, which may be a refdes)
    std::size_t texts = 0; // every text snapshot (with its ID), before and after

    [[nodiscard]] std::size_t Total() const noexcept { return before + after + ops + routing + other; }
};

[[nodiscard]] EntryBytes MeasureEntry(const JournalEntry& entry);

// L1-F2: the bytes MeasureEntry counts for these undo steps alone (their `before` and `routing` parts). An
// undo that applies `steps` keeps the reverse of each, which is about as big, so this is about its size
// before it is made: not exact, since it leaves out the undo entry's `after` snapshots and its own fields,
// and a routing step's reverse holds a fresh copy of the board's fills as they are then, not the saved ones.
[[nodiscard]] std::size_t MeasureSteps(const std::vector<UndoStep>& steps);

// proto Decision: why a change was made (for the Evidence Pack).
struct Decision
{
    std::uint64_t revision = 0;
    std::string intent;
    std::string rationale;
    std::vector<Source> sources;
    std::vector<ItemRef> items;
};

class Journal
{
public:
    // 0 when nothing has been committed (the board as loaded).
    [[nodiscard]] std::uint64_t GetHeadRevision() const noexcept { return m_entries.size(); }

    [[nodiscard]] const std::vector<JournalEntry>& GetEntriesConst() const noexcept { return m_entries; }

    // The estimated memory of all entries (MeasureEntry), kept up to date by Append. A session limits it
    // (L1-F2: SessionOptions::maxJournalBytes).
    [[nodiscard]] std::size_t GetBytes() const noexcept { return m_bytes; }

    // Adds `entry` as the next revision and returns that revision. An undo entry must bring back a revision
    // that exists (≤ the current head); a bug otherwise.
    std::uint64_t Append(JournalEntry entry);

    // The steps that bring the board from the head back to its state at `toRevision`, in the order to apply
    // them: the later entries' steps, newest entry first. Placement steps next to each other merge into ONE
    // UndoRecord for kicad::BoardEditor::RestorePlacements: each footprint they touched, as it was before the
    // OLDEST of them, and each item whose net they changed, with the net it had before the oldest of them.
    // Each footprint and item appears once, in order of first appearance from the oldest, so the record stays
    // as small as the set of touched items however long the history is. A routing step stands alone: a
    // placement step can't move past it, since it may name an item only that routing has. Without route
    // entries the path is one record, as before D1-T13. Empty for `toRevision` == head. k_OutOfRange if
    // `toRevision` > head.
    [[nodiscard]] core::Result<std::vector<UndoStep>> UndoPath(std::uint64_t toRevision) const;

    // One Decision per applied op (revision, intent, the op's rationale and sources, its footprint as a
    // uuid ref), one per undo (its intent, and the footprints it changed), one per route (its intent, the
    // router and the session's hash) and one per refill (its intent, how many zone layers it filled), in
    // revision order.
    [[nodiscard]] std::vector<Decision> ToDecisions() const;

private:
    std::vector<JournalEntry> m_entries; // m_entries[k] has revision k + 1
    std::size_t m_bytes = 0;
};

} // namespace perfboard::kernel
