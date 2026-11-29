// TransactionPlanner: checks a transaction against the board and turns its valid ops into placement
// changes for kicad::BoardEditor. A pure function of (transaction, board model, head revision): it never
// touches the board. It reads each part's ID, refdes, anchor, side, lock, group lock and reach from our board
// model (model::Board, which the Session keeps equal to KiCad's board after every commit; M4-T14).
//
// Each op is checked against the state left by the valid ops before it, so "unlock U3, then move U3"
// works and "flip U3, flip U3" puts U3 back. Every problem has a stable code (below) and a hint.
//
// - A transaction error (unknown branch, stale revision, too many ops, ...) rejects the whole
//   transaction: every op is reported as skipped and there are no changes.
// - Atomic transaction: if any op is rejected, the others are reported as skipped and there are no
//   changes (all ops are still checked, so the caller sees every problem at once).
// - Non-atomic transaction: valid ops become changes, invalid ones are rejected.
//
// Locks are checked here, not in BoardEditor: KiCad lets a locked footprint move.

#pragma once

#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/model/Board.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace perfboard::kernel {

// Limits. Generous for real use; they stop a runaway caller from filling memory or the journal.
inline constexpr std::size_t k_maxOps = 10'000;
inline constexpr std::size_t k_maxOpIdBytes = 128;
inline constexpr std::size_t k_maxNameBytes = 256;          // branch, refdes or uuid, op kind
inline constexpr std::size_t k_maxTextBytes = 4'000;        // intent, rationale
inline constexpr std::size_t k_maxSources = 32;             // per op
inline constexpr std::size_t k_maxSourceFieldBytes = 2'000; // each field of a Source
inline constexpr std::int32_t k_maxRotationDdeg = 3'600;    // |rotation| in an op, tenths of a degree
inline constexpr std::string_view k_mainBranch = "main";

// The stable error codes (ErrorInfo::code). Part of the API contract: never change one, only add.
namespace error_code {
// transaction errors
inline constexpr std::string_view k_unknownBranch = "UNKNOWN_BRANCH";
inline constexpr std::string_view k_staleRevision = "STALE_REVISION";
inline constexpr std::string_view k_noOps = "NO_OPS";
inline constexpr std::string_view k_tooManyOps = "TOO_MANY_OPS";
inline constexpr std::string_view k_unsupportedCheck = "UNSUPPORTED_CHECK";
inline constexpr std::string_view k_textTooLong = "TEXT_TOO_LONG"; // also an op error
// op errors
inline constexpr std::string_view k_emptyOpId = "EMPTY_OP_ID";
inline constexpr std::string_view k_duplicateOpId = "DUPLICATE_OP_ID";
inline constexpr std::string_view k_unsupportedOp = "UNSUPPORTED_OP";
inline constexpr std::string_view k_refKindNotAllowed = "REF_KIND_NOT_ALLOWED";
inline constexpr std::string_view k_unknownRef = "UNKNOWN_REF";
inline constexpr std::string_view k_ambiguousRef = "AMBIGUOUS_REF";
inline constexpr std::string_view k_rotationOutOfRange = "ROTATION_OUT_OF_RANGE";
inline constexpr std::string_view k_locked = "LOCKED";
inline constexpr std::string_view k_lockedByGroup = "LOCKED_BY_GROUP"; // unlocking a part of a locked group
inline constexpr std::string_view k_outOfRange = "OUT_OF_RANGE";
// session errors (kernel::Session)
inline constexpr std::string_view k_journalFull = "JOURNAL_FULL";      // maxJournalEntries reached (M3-T10)
inline constexpr std::string_view k_nothingToUndo = "NOTHING_TO_UNDO"; // undo to the current revision
inline constexpr std::string_view k_unknownRevision = "UNKNOWN_REVISION"; // undo past the head
inline constexpr std::string_view k_boardMismatch = "BOARD_MISMATCH";     // replay on another board
inline constexpr std::string_view k_replayDiffers = "REPLAY_DIFFERS";     // replay ended up different
// A scoped DRC of an entry it can't check (M5-T7a: none yet, or one that changed tracks); the same code as
// the API's.
inline constexpr std::string_view k_unsupportedScope = "UNSUPPORTED_SCOPE";
// A scoped DRC whose region no part meets (M5-T8b): nothing to check; the same code as the API's.
inline constexpr std::string_view k_emptyScope = "EMPTY_SCOPE";
// A scoped DRC of more parts than Session::k_maxScopeParts (M5-T8b's review); the same code as the API's.
inline constexpr std::string_view k_scopeTooBig = "SCOPE_TOO_BIG";
// placement jobs (kernel::Session::OptimizePlacement, D1-T7)
inline constexpr std::string_view k_invalidJob =
    "INVALID_JOB"; // a number out of range, a rule that can't hold
// A field the job's router doesn't take (M7-T5: allowed_layers with Freerouting); the same code as the API's.
inline constexpr std::string_view k_unsupportedField = "UNSUPPORTED_FIELD";
inline constexpr std::string_view k_placementNotLegal =
    "PLACEMENT_NOT_LEGAL"; // the best seed still breaks a rule
inline constexpr std::string_view k_unknownScoreTerm =
    "UNKNOWN_SCORE_TERM"; // a weight for a term we don't score
inline constexpr std::string_view k_jobCancelled =
    "JOB_CANCELLED"; // stopped from outside (D1-T8): nothing changed
// the route step (kernel::Session::Route, D1-T13); nothing changed in each case
inline constexpr std::string_view k_routerUnavailable =
    "ROUTER_UNAVAILABLE"; // no Freerouting where the engine looks, or its box can't start
inline constexpr std::string_view k_routerTimeout = "ROUTER_TIMEOUT"; // stopped at the job's time budget
inline constexpr std::string_view k_routerFailed =
    "ROUTER_FAILED"; // the export failed, or Freerouting gave no session KiCad could read
// a refill on request (kernel::Session::Apply with checks.refill_zones, M5-T10); nothing changed
inline constexpr std::string_view k_zonesTied =
    "ZONES_TIED"; // two pours KiCad's fill can't put in an order (B601): the fill would wait forever
// any change on a board whose parts, tracks or vias don't all have an ID of their own (L1-F3, B612): nothing
// changed
inline constexpr std::string_view k_sharedItemIds = "SHARED_ITEM_IDS";
} // namespace error_code

struct Plan
{
    std::optional<ErrorInfo> transactionError; // set: the whole transaction is rejected
    std::vector<OpResult> results;             // one per op, in op order
    // What to apply, in op order, one per valid op (a footprint may appear more than once). Empty when
    // nothing may be applied. Each change's footprintId is the resolved KiCad ID.
    std::vector<kicad::PlacementChange> changes;

    [[nodiscard]] bool HasChanges() const noexcept { return !changes.empty(); }
};

// `headRevision` is the branch's current revision (for expect_revision).
[[nodiscard]] Plan PlanTransaction(const Transaction& transaction, const model::Board& board,
                                   std::uint64_t headRevision);

// Caller text echoed back in messages and results, cut to `maxBytes` (never inside a UTF-8 character) with
// "..." after it, so a huge string can't make results or the journal huge.
[[nodiscard]] std::string Shorten(std::string_view text, std::size_t maxBytes);

// The checks PlanTransaction makes first, for a call that must not start long work on a stale board (a
// placement job): the branch name (TEXT_TOO_LONG, UNKNOWN_BRANCH) and the expected revision
// (STALE_REVISION).
[[nodiscard]] std::optional<ErrorInfo> CheckBranchAndRevision(const std::string& branchId,
                                                              std::optional<std::uint64_t> expectRevision,
                                                              std::uint64_t headRevision);

// The footprint `ref` names (by uuid, or by a refdes only one footprint has), or why it can't be used:
// TEXT_TOO_LONG, UNKNOWN_REF, AMBIGUOUS_REF (with the candidates' uuids), REF_KIND_NOT_ALLOWED (a net,
// group or region).
[[nodiscard]] std::variant<model::PartIndex, ErrorInfo> ResolvePart(const ItemRef& ref,
                                                                    const model::Board& board);

} // namespace perfboard::kernel
