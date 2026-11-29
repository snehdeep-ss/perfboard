// ProtoMapping: the API's protobuf messages ↔ the kernel's plain types (M3-T4). Pure functions: no KiCad,
// no gRPC. The service (M3-T5) calls them at the edge, on the gRPC thread, before handing work to the
// board thread.
//
// Into the kernel, a message is checked for what proto3 allows but the kernel can't take. Each problem
// becomes a kernel::ErrorInfo with a stable code (below) and a hint. Everything else (text lengths, counts,
// coordinates out of reach, unknown parts, locks) is left to the planner, exactly as the command line's
// JSON reader (kernel::JsonCodec) does, so both readers turn the same well-formed request into the same
// kernel::Transaction (tests/unit/api/ProtoMappingTest.cpp checks every request file, every field and every
// op kind). Where they differ, by design: an op with no kind, an empty item or an undefined side is a line
// parse error in JsonCodec but an ErrorInfo here (EMPTY_OP_KIND, EMPTY_REF, BAD_ENUM); JsonCodec doesn't
// read the body of an unsupported op kind, while protobuf's parser checks it; and protobuf's JSON parser also
// accepts lowerCamel names, 64-bit numbers as strings and enum numbers, which JsonCodec doesn't.
//
// No range check is needed for numbers: every proto number field has the same type as its kernel field
// (int64 nanometres, int32 tenths of a degree, uint64 revisions), so no conversion can overflow.

#pragma once

#include "perfboard/engine/v2/perfboard_engine.pb.h"
#include "perfboard/kernel/SessionTypes.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardFingerprint.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/OpenFacts.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/model/Geometry.hpp"

#include <array>
#include <cstdint>
#include <exception>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace perfboard::api {

namespace error_code {
// A proto3 enum field holding a number the enum doesn't define (proto3 keeps unknown values).
inline constexpr std::string_view k_badEnum = "BAD_ENUM";
// An Op with none of its kinds set.
inline constexpr std::string_view k_emptyOpKind = "EMPTY_OP_KIND";
// An ItemRef with none of its kinds set.
inline constexpr std::string_view k_emptyRef = "EMPTY_REF";
// L1-T4: the facts of the board at open could not be read; the board opened anyway (OpenFacts.read_error).
inline constexpr std::string_view k_openFactsFailed = "OPEN_FACTS_FAILED";
} // namespace error_code

// An ErrorInfo with no items involved (for this mapping, PlacementMapping and the service).
[[nodiscard]] kernel::ErrorInfo MakeErrorInfo(std::string_view code, std::string message, std::string hint);

// L1-F3: why OpenSession refused a board the Session would not load. `caught` holds the core::EngineException
// the load threw (std::current_exception() in its catch). Parts that share an ID (kicad::SharedPartIdsError)
// are SHARED_ITEM_IDS with the fix (FAILED_PRECONDITION); any other refusal, another k_Conflict too, is
// BOARD_LOAD_FAILED (INVALID_ARGUMENT). Anything that is no EngineException is thrown on.
struct LoadRefusal
{
    bool isSharedPartIds = false;
    kernel::ErrorInfo error;
};
[[nodiscard]] LoadRefusal ToLoadRefusal(const std::exception_ptr& caught);

// An undo, as the kernel's Session::Undo takes it.
struct UndoCall
{
    std::uint64_t toRevision = 0;
    std::string intent;
    kernel::CheckPolicy checks; // M5-T9; `ratsnest` always true, as for a transaction

    bool operator==(const UndoCall&) const = default;
};

// The transaction, or the first problem found (in field order).
[[nodiscard]] std::variant<kernel::Transaction, kernel::ErrorInfo>
ToKernel(const engine::v2::Transaction& in);

[[nodiscard]] UndoCall ToKernel(const engine::v2::UndoRequest& in);

// The kernel's ItemRef, or nothing if none of its kinds is set (the caller names the field: EMPTY_REF).
[[nodiscard]] std::optional<kernel::ItemRef> ToKernel(const engine::v2::ItemRef& in);

// M5-T9: with `pours`; an edit's check (new, changed and resolved findings, EditCheckReport) is
// DrcMapping's AddEditCheck, which needs the model. M5-T10: with `refill` when the call refilled the pours.
[[nodiscard]] engine::v2::ApplyResult ToProto(const kernel::ApplyResult& in);
[[nodiscard]] engine::v2::PourAge ToProto(const kernel::PourAge& in);
// One DRC finding (checker "drc") with `id`, as every report gives it: items as refdes when (part of) a part,
// else as uuid, their nets beside them, the place, the layer, the exclusion's comment; B723: each item's
// kind, KiCad's words for it and its lock in drc_items, and fill_pending for a pour when `areFillsStale` (the
// pours' fills where the finding was found were made before a part moved: kernel::PourAge::IsStale).
[[nodiscard]] engine::v2::Finding ToProto(const kicad::BoardInspector::DrcViolation& in, std::string id,
                                          bool areFillsStale);
[[nodiscard]] engine::v2::DesignMetrics ToProto(const kicad::BoardMetrics& in);
[[nodiscard]] engine::v2::ErrorInfo ToProto(const kernel::ErrorInfo& in);
[[nodiscard]] engine::v2::ItemRef ToProto(const kernel::ItemRef& in);
// D1-T17d: the board's facts for SessionInfo.
[[nodiscard]] engine::v2::BoardLayer ToProto(const kicad::BoardInspector::BoardLayer& in);
[[nodiscard]] engine::v2::Box2 ToProto(const model::Box& in);
[[nodiscard]] engine::v2::BoardHashes ToProto(const kicad::BoardHashes& in);
// L1-T4: the facts of the board as opened. `board` (our model of the same board) names each grid part by its
// unique name, as the views do; they come sorted by those names (natural order).
[[nodiscard]] engine::v2::OpenFacts ToProto(const kicad::OpenFacts& in, const model::Board& board);
// L1-T4: the facts of a board whose read failed (`why`, the error's text): read_error only, code
// OPEN_FACTS_FAILED, so the open still succeeds and the client warns.
[[nodiscard]] engine::v2::OpenFacts OpenFactsNotRead(const std::string& why);

// KiCad's two footprint library checks. Since M5-T6 (B1) they run against the project's own library table;
// when some parts couldn't be checked (their library can't be used), the report lists both types in
// engine_skipped_rules and disabled_rules, and the libraries in libraries_not_checked (D1-T17d, M5-T6).
inline constexpr std::array<std::string_view, 2> k_libraryDrcTypes{"lib_footprint_issues",
                                                                   "lib_footprint_mismatch"};

// A full DRC as the API reports it (M3-T7): every finding but the parts not checked (M5-T6), sorted by (type,
// x, y, layer, all item IDs, message) because KiCad's DRC threads report in no fixed order; ids "drc-1",
// "drc-2", ... in that order; every item (M5-T5: all KiCad names, in their IDs' order) as refdes when the
// item is (part of) a footprint, else as uuid, with its net in `nets`. errors / warnings count the findings
// reported. Excluded findings (M5-T5, B2) go apart, into excluded_findings ("drc-excluded-1", ..., with the
// exclusion's comment) and excluded_counts, sorted the same way, and aren't counted in errors, warnings or
// counts. Parts the library checks couldn't compare go into libraries_not_checked, never into findings
// (M5-T6). board_disabled_rules: the board's ignored rules; engine_skipped_rules: k_libraryDrcTypes when some
// part wasn't checked, else none; disabled_rules: both together, sorted, once each (D1-T17d). capped_types:
// types at KiCad's per-type cut-off (their counts mean "at least"); empty in the engine, which lifts it.
// `maxFindingsPerType` (0 = all): the report keeps that many findings of each type, the first in the sorted
// order, excluded ones the same; errors, warnings, both counts and each finding's id are as if all were kept
// (M5-T4). Each finding as ToProto(DrcViolation) gives it, with `areFillsStale` (B723).
[[nodiscard]] engine::v2::CheckReport ToProto(const kicad::BoardInspector::DrcResult& in,
                                              std::int32_t maxFindingsPerType, bool areFillsStale);

} // namespace perfboard::api
