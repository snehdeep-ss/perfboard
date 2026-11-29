// JsonCodec: the command line's JSON lines (M2-T10), before gRPC exists (M3).
//
// Requests in: one JSON object per line, with exactly one of
//   {"apply": Transaction}  {"undo": {"to_revision": N, "intent": "..."}}  {"fingerprint": {}}
//   {"journal": {}}  {"footprints": {}}  {"optimize_placement": PlacementJob} (D1-T7, JsonPlacement.hpp)
//   {"route": RouteJob} (D1-T13, JsonRoute.hpp)
// A Transaction uses the proto's own field and enum names (proto/perfboard/engine/v2/perfboard_engine.proto:
// snake_case, enums as strings such as "SIDE_TOP"), so M3 reads the same files with protobuf's JSON parser
// (api::ProtoMapping; a test checks both readers agree on every request file). As in the proto, a missing
// field takes the proto's default ("allow_partial" is false: all-or-nothing). One direction only: protobuf
// writes 64-bit numbers as strings and accepts lowerCamel names, which M2 doesn't read. "expect_revision": 0
// means "expect revision 0" (the proto field is `optional`). branch.session_id is ignored here (the service
// checks it, M3-T5).
// Strict: unknown fields, wrong types, numbers out of range, a line over 1 MB, two op kinds in one op ...
// → an error, never a crash.
//
// Results out: one JSON object per line. Timings are under a separate "timing" key, never inside a
// result, so two runs of the same requests print the same journal byte for byte.
//
// The journal line ({"journal": {...}}) holds the header, every entry and the fingerprint at the head,
// and reads back exactly (doubles included), so `perfboard-engine replay` can rebuild and re-run it.

#pragma once

#include "perfboard/kernel/Journal.hpp"
#include "perfboard/kernel/PlacementRequest.hpp"
#include "perfboard/kernel/PlacementScore.hpp"
#include "perfboard/kernel/RouteRequest.hpp"
#include "perfboard/kernel/SessionTypes.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardFingerprint.hpp"
#include "perfboard/kicad/BoardInspector.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace perfboard::kernel {

inline constexpr std::size_t k_maxLineBytes = std::size_t{1} << 20U; // 1 MB per request line
// A journal grows with the session (~10 KB per entry on multichannel), so its line gets more room.
inline constexpr std::size_t k_maxJournalLineBytes = std::size_t{256} << 20U; // 256 MB

struct UndoRequest
{
    std::uint64_t toRevision = 0;
    std::string intent;
    CheckPolicy checks; // M5-T9: scoped_drc checks the undo
};
// M5-T9: a full DRC at the head; it starts the findings an edit's check compares with (Session::RunDrc).
struct DrcRequest
{
};
struct FingerprintRequest
{
};
struct JournalRequest
{
};
struct FootprintsRequest // every footprint: uuid, refdes, placement (what an agent needs to name parts)
{
};

using Request = std::variant<Transaction, UndoRequest, FingerprintRequest, JournalRequest, FootprintsRequest,
                             PlacementRequest, RouteRequest, DrcRequest>;

struct ParsedRequest
{
    std::optional<Request> request;
    std::string error; // set when `request` is not
};

[[nodiscard]] ParsedRequest ParseRequestLine(std::string_view line);

// Output lines: one JSON object each, without the newline.
// "apply" / "undo". M5-T9: with "pours" (the pours' age) always, and "check" when the call asked for
// scoped_drc and committed: the edit's findings now by type, the types not checked with why, and the kept
// findings' new, changed and resolved ones in full ("has_base" false: none known). M5-T10: "refill" when the
// call refilled the pours (JsonChecks.hpp's RefillToJson), its time as "refill_ms" in "timing".
[[nodiscard]] std::string ApplyResultLine(std::string_view kind, const ApplyResult& result);
// M5-T9: {"drc": {"errors", "warnings", "count_by_type", "excluded_by_type", "failure"}, "timing": {...}}: a
// full DRC's counts (the findings themselves are the API's RunDrc).
[[nodiscard]] std::string DrcLine(const kicad::BoardInspector::DrcResult& result);
// {"optimize_placement": {<the ApplyResult, as ApplyResultLine's>, "report": {...}}, "timing": {...}}: the
// report without times (none if the job was refused before its search), the times apart.
[[nodiscard]] std::string OptimizeResultLine(const OptimizeResult& result);
// {"route": {<the ApplyResult, as ApplyResultLine's>, "report": {...}}, "timing": {...}}: the report without
// times (none if the job was refused before Freerouting gave a session), the times apart.
[[nodiscard]] std::string RouteResultLine(const RouteResult& result);
// A Loom route's track list as the journal writes it (JsonRoute.hpp), one line: the text its RouterRun's
// outputSha256 hashes (M7-T5).
[[nodiscard]] std::string TracksText(const std::vector<kicad::TrackData>& tracks);
[[nodiscard]] std::string FingerprintLine(const kicad::BoardFingerprint& fingerprint);
[[nodiscard]] std::string FootprintsLine(const std::vector<kicad::FootprintInfo>& footprints);
[[nodiscard]] std::string ErrorLine(std::string_view code, std::string_view message);
[[nodiscard]] std::string JournalLine(const JournalHeader& header, const Journal& journal,
                                      const kicad::BoardFingerprint& atHead);
// `expected` is the fingerprint the journal line recorded at its head.
[[nodiscard]] std::string ReplayLine(const ReplayResult& replay, const kicad::BoardFingerprint& expected);
// {"placement": {...}}: a placement's score (PlacementScore, D1-T17), as `replay --score` prints it.
[[nodiscard]] std::string PlacementScoreLine(const PlacementScore& score);

struct LoadedJournal
{
    JournalHeader header;
    Journal journal;
    kicad::BoardFingerprint atHead; // the fingerprint the journal line recorded at its head
};

struct ParsedJournal
{
    std::optional<LoadedJournal> loaded;
    std::string error;          // set when `loaded` is not
    bool isJournalLine = false; // the line is meant as a journal (top key "journal"), parsed or not
};

// Reads a line printed by JournalLine. Other lines (e.g. results) come back with isJournalLine false; a
// line that starts like a journal ({"journal") is a journal line even if it is broken or too long, so
// replay reports it instead of falling back to an older journal.
[[nodiscard]] ParsedJournal ParseJournalLine(std::string_view line);

// A replay matches when it ran without error and ended at the fingerprint the journal recorded.
[[nodiscard]] bool IsReplayMatch(const ReplayResult& replay, const kicad::BoardFingerprint& expected);

} // namespace perfboard::kernel
