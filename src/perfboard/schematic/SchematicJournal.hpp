// SchematicJournal: the append-only history of one schematic session (M8b-T7, ADR-0030 points 5 and 6). The
// rules are the lead's, written before the code: "M8b-T7: the journal and undo rules" in
// docs/plan/milestones/M8b-schematic-engine.md. The board's journal is the model (kernel/Journal.hpp).
//
// The design and its journal are the truth (Q63 a); undo is a replay. Revision 0 is the start (an empty
// project the engine made, or an opened one). Every accepted transaction is one `apply` entry with the next
// revision; an undo is a new `undo_to N` entry that brings back revision N's state; since M8b2-T8 a re-layout
// (the tidy op, T2.11 T8) is a `layout` entry of its own, even when nothing moved. Revisions only grow and
// entries are never changed or removed. A refused transaction or re-layout makes no entry.
//
// Every entry keeps the facts "after" it (JournalFacts): the layout text, the design's digest, the sha256 of
// each saved sheet and the push count. A replay checks itself against them step by step (CheckReplayStep),
// so a replay that drifts stops at the first step that differs with REPLAY_DIFFERS.
//
// No clock time anywhere (S-12): the same work gives the same journal, byte for byte.
//
// Plain data and pure functions: no KiCad, no files. The session that replays (kicad_sch's SchematicSession)
// runs in the worker.
//
// The JSON lines: one line for the header, then one line per entry, each ending with a newline. Keys are
// written in a fixed order, so the same journal always gives the same bytes:
//   {"format":"perfboard-schematic-journal","version":2,"drawing_method":2,"engine_commit":"...","kicad_pin":"...",
//    "start":{"kind":"empty"|"opened","path":"...","files_sha256":{"name.kicad_sch":"<64 hex>",...}},
//    "seed":1000}
//   {"revision":1,"kind":"apply","transaction":{<TransactionJson.hpp's form>},
//    "results":[{"op_id","status":"ok"|"rejected"|"skipped","reference","error":null|{code,message,hint},
//                "notes":[...],"nets_left_short":[...]}],
//    "pwr_flags":[{"net","pin":{"ref","pin"},"reference","why"}],
//    "after":{"design_digest":"<16 hex>","push_count":n,"sheets_sha256":{...},"layout":"<ToLayoutText>"}}
//   {"revision":5,"kind":"undo_to","undo_to":3,"after":{...}}
//   {"revision":6,"kind":"layout","sheets":["/","power"],"after":{...}}   (M8b2-T8; [] is every page)
// The reader is strict: an unknown key, a missing key, a wrong type, a revision out of order, a `layout`
// entry whose sheets are not strings or name one twice, an `undo_to` at
// or above its own revision, an `undo_to` whose facts are not its target's, or a line not in the writer's own
// form (key order, spacing) is refused with its line number and what was expected. So read then write gives
// the same bytes.

#pragma once

#include "perfboard/schematic/SchematicPlanner.hpp"
#include "perfboard/schematic/SchematicTransaction.hpp"
#include "perfboard/schematic/TransactionReport.hpp"

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

namespace perfboard::schematic {

// The journal's form version (M8b2-T7, T2.11 T7 rule 7: 2, the header's new key). Two numbers, as each can
// change without the other: the form is what a tool that only reads a journal needs; the drawing method is
// what a replay must draw (1: part 1's plain drawing, replaced; 2: the readable drawing, step by step). A
// journal of form version 1, or of version 2 with another drawing method, is refused as OLD_DRAWING_METHOD
// (the reader looks at "format" and "version" first); any other version is a line error.
inline constexpr std::uint32_t k_schematicJournalVersion = 2;
inline constexpr std::uint32_t k_schematicDrawingMethod = 2;
// A line longer than this is refused before it is parsed (a whole layout text is in every entry).
inline constexpr std::size_t k_maxSchematicJournalLineBytes = std::size_t{256} << 20U; // 256 MB

namespace sch_error_code {
// A replay ended up different from the journal: the board's code, the same string
// (kernel/TransactionPlanner.hpp).
inline constexpr std::string_view k_replayDiffers = "REPLAY_DIFFERS";
// The session holds an opened project, which takes no change in M8b-1 (Q64 a).
inline constexpr std::string_view k_readOnlyProject = "READ_ONLY_PROJECT";
// An undo to a revision above the head; and one to the head itself. The board's codes, the same strings
// (kernel/TransactionPlanner.hpp).
inline constexpr std::string_view k_unknownRevision = "UNKNOWN_REVISION";
inline constexpr std::string_view k_nothingToUndo = "NOTHING_TO_UNDO";
// M8b2-T7: a journal made by another drawing method (part 1's journals among them): its replay would not give
// its own layout. Its hint is k_oldDrawingMethodHint.
inline constexpr std::string_view k_oldDrawingMethod = "OLD_DRAWING_METHOD";
} // namespace sch_error_code

inline constexpr std::string_view k_oldDrawingMethodHint =
    "made by another drawing method; run its transactions again, or open its saved project read only";

// Where revision 0 came from.
struct JournalStart
{
    enum class Kind : std::uint8_t {
        k_Empty,  // an empty project the engine made
        k_Opened, // a project opened from disk (read only in M8b-1, Q64 a)
    };
    Kind kind = Kind::k_Empty;
    std::string path; // k_Opened: the project's path as opened; else empty
    std::map<std::string, std::string>
        filesSha256; // k_Opened: each file's sha256 (64 lowercase hex), by name

    bool operator==(const JournalStart&) const = default;
};

struct SchematicJournalHeader
{
    std::uint32_t formatVersion = k_schematicJournalVersion;
    std::uint32_t drawingMethod = k_schematicDrawingMethod; // M8b2-T7
    std::string engineCommit;                               // the engine's git commit
    std::string kicadPin;                                   // KiCad's pinned commit
    JournalStart start;
    std::uint64_t seed = 0; // the session's seed

    bool operator==(const SchematicJournalHeader&) const = default;
};

// The state after an entry, which a replay must give again.
struct JournalFacts
{
    std::string layoutText;         // ToLayoutText of the layout after (SchematicLayout.hpp), whole
    std::uint64_t designDigest = 0; // Digest of the design after (Digest.hpp)
    // The sha256 (64 lowercase hex) of each saved sheet file after, by file name.
    std::map<std::string, std::string> sheetsSha256;
    // The pushes that stayed, after: the engine's ID seed is 1000 plus this (BACKLOG B530), so a project
    // replayed from its journal goes on with the same IDs.
    std::uint64_t pushCount = 0;

    bool operator==(const JournalFacts&) const = default;
};

struct SchematicJournalEntry
{
    enum class Kind : std::uint8_t {
        k_Apply,  // an accepted transaction
        k_UndoTo, // brought back revision `undoTo`'s state
        k_Layout, // M8b2-T8: the sheets `sheets` laid out again at once (T2.11 T8 rule 3); the design is the
                  // same
    };

    std::uint64_t revision = 0; // set by SchematicJournal::Append
    Kind kind = Kind::k_Apply;
    // k_Apply only: the transaction as given (a dry run makes no entry; `run_erc` asks for a check, not a
    // change, so neither of those two flags is kept), and what the plan gave: each op's result (references,
    // notes, refused ops under allow_partial) and the PWR_FLAGs the drawing added, with why.
    SchematicTransaction transaction;
    std::vector<SchOpResult> results;
    std::vector<PwrFlagNote> pwrFlags;
    std::uint64_t undoTo = 0; // k_UndoTo only: the revision brought back, below this entry's own
    // k_Layout only: the sheets as the request named them ("/" the root page, a sheet by its name), each
    // once, in the request's order; empty: every page (T2.11 T8 rule 1).
    std::vector<std::string> sheets;
    JournalFacts after; // k_UndoTo: the same as revision undoTo's

    bool operator==(const SchematicJournalEntry&) const = default;
};

class SchematicJournal
{
public:
    explicit SchematicJournal(SchematicJournalHeader header) : m_header(std::move(header)) {}

    [[nodiscard]] const SchematicJournalHeader& GetHeaderConst() const noexcept { return m_header; }

    [[nodiscard]] const std::vector<SchematicJournalEntry>& GetEntriesConst() const noexcept
    {
        return m_entries;
    }

    // 0 when nothing has been accepted (the start).
    [[nodiscard]] std::uint64_t GetHeadRevision() const noexcept { return m_entries.size(); }

    // Adds `entry` as the next revision, sets its revision and returns it. An undo_to entry must name a
    // revision below its own (a bug otherwise).
    std::uint64_t Append(SchematicJournalEntry entry);

    // The facts after `revision` (an entry's, 1 to the head); nullptr for 0 (the start keeps none in the
    // journal) and above the head.
    [[nodiscard]] const JournalFacts* FindFactsPtrConst(std::uint64_t revision) const noexcept;

    bool operator==(const SchematicJournal&) const = default;

private:
    SchematicJournalHeader m_header;
    std::vector<SchematicJournalEntry> m_entries; // m_entries[k] has revision k + 1
};

// The revisions of the `apply` and `layout` entries to replay from the start, in order, to reach revision
// `target`'s state. An undo_to entry on the way counts as the state it brought back, so the path follows it:
// with 1 to 4 applies, 5 undo_to 3, 6 and 7 applies, 8 undo_to 5, the plan for 8 is {1, 2, 3} and for 7 it is
// {1, 2, 3, 6, 7}. Each apply or layout entry is replayed on the state before it (revision - 1's), which is
// the state the plan has reached (M8b2-T8: a layout entry is a step like an apply). Empty for 0. `target`
// must be at most the head.
[[nodiscard]] std::vector<std::uint64_t> MakeReplayPlan(const SchematicJournal& journal,
                                                        std::uint64_t target);

// Whether the saved sheets are compared (only at the end of a replay: the sheets are saved once).
enum class SheetCheck : std::uint8_t { k_Skip, k_Compare };

// The first difference between the journal's facts and a replay's, in plain English ("the layout differs at
// line 12: the journal has `...`, the replay `...`"), in this order: the design digest, the layout text, the
// push count, then (k_Compare) the saved sheets. nullopt when equal.
[[nodiscard]] std::optional<std::string> FindFactsDifference(const JournalFacts& journal,
                                                             const JournalFacts& replayed, SheetCheck sheets);

// FindFactsDifference as the refusal of a replay step: REPLAY_DIFFERS, its message naming the revision
// ("revision 7: the layout differs at line 12: ..."). nullopt when equal.
[[nodiscard]] std::optional<SchErrorInfo> CheckReplayStep(std::uint64_t revision, const JournalFacts& journal,
                                                          const JournalFacts& replayed, SheetCheck sheets);

// The header's line and an entry's line, with no newline at the end.
[[nodiscard]] std::string ToJournalLine(const SchematicJournalHeader& header);
[[nodiscard]] std::string ToJournalLine(const SchematicJournalEntry& entry);

// The whole journal: the header's line, then each entry's, each ending with a newline.
[[nodiscard]] std::string ToJournalText(const SchematicJournal& journal);

// Reads ToJournalText's form back. Or: OLD_DRAWING_METHOD (SchErrorInfo, its hint k_oldDrawingMethodHint)
// for a journal of another drawing method, found from the header's "format" and "version" before anything
// else (M8b2-T7); or, for every other fault, a plain-English reason naming the line ("line 4: ..."). The text
// must end with a newline (a journal cut short is refused) and hold no blank line.
using JournalRead = std::variant<SchematicJournal, SchErrorInfo, std::string>;
[[nodiscard]] JournalRead ReadJournalText(std::string_view text);

} // namespace perfboard::schematic
