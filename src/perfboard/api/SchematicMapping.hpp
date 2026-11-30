// SchematicMapping: the proto's schematic messages ↔ the schematic worker's JSON forms (M8b-T8, ADR-0030
// point 1; the rules: "M8b-T8: the API rules" in docs/plan/milestones/M8b-schematic-engine.md). The worker
// links no protobuf: the engine sends it JSON lines (kernel/SchematicWorker.hpp) in the forms it already has,
// and this file is the only place that knows both sides. Pure functions: no KiCad, no worker, no gRPC calls.
//
// Into the worker, a message is checked for what the worker's form can't take; each problem is a
// kernel::ErrorInfo with a stable code and a hint (INVALID_ARGUMENT at the call). Everything else (op rules,
// references, symbols, revisions) is the worker's planner's, answered in the ApplyResult as for the board.
//
// Out of the worker, a form that is not what the worker writes is a bug of ours: core::EngineException
// (k_Internal), which the service answers as INTERNAL.

#pragma once

#include "perfboard/engine/v2/perfboard_engine.pb.h"
#include "perfboard/kernel/Transaction.hpp"

#include <cstddef>
#include <cstdint>
#include <grpcpp/support/status_code_enum.h>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace perfboard::api {

namespace error_code {
// A schematic RPC on a board session, or a board RPC on a schematic session (FAILED_PRECONDITION).
inline constexpr std::string_view k_wrongSessionKind = "WRONG_SESSION_KIND";
// The schematic worker program could not be started (FAILED_PRECONDITION).
inline constexpr std::string_view k_schematicWorkerUnavailable = "SCHEMATIC_WORKER_UNAVAILABLE";
inline constexpr std::string_view k_schematicNotFound = "SCHEMATIC_NOT_FOUND";       // NOT_FOUND
inline constexpr std::string_view k_schematicOutsideRoot = "SCHEMATIC_OUTSIDE_ROOT"; // PERMISSION_DENIED
inline constexpr std::string_view k_badSchematicPath = "BAD_SCHEMATIC_PATH";         // INVALID_ARGUMENT
inline constexpr std::string_view k_schematicLoadFailed = "SCHEMATIC_LOAD_FAILED";   // INVALID_ARGUMENT
inline constexpr std::string_view k_badSchematicName = "BAD_SCHEMATIC_NAME";         // INVALID_ARGUMENT
inline constexpr std::string_view k_unknownSheet = "UNKNOWN_SHEET"; // NOT_FOUND (the worker's)
} // namespace error_code

// The name a new schematic's files get when no name is given.
inline constexpr std::string_view k_defaultSchematicName = "perfboard";

// --- Into the worker ---

// The transaction in the worker's form (schematic/TransactionJson.hpp), one JSON object's text; or why not:
// dry_run and run_erc (UNSUPPORTED_FIELD: not built in M8b-1), an op with no kind (EMPTY_OP_KIND), a part
// named by anything but its refdes (REF_KIND_NOT_ALLOWED; "@<op_id>" names a part an earlier op added).
[[nodiscard]] std::variant<std::string, kernel::ErrorInfo>
ToWorkerTransaction(const engine::v2::SchematicTransaction& transaction);

// The params of the worker's methods, each one JSON object's text.
[[nodiscard]] std::string OpenNewParams();
[[nodiscard]] std::string OpenProjectParams(std::string_view projectPath);
[[nodiscard]] std::string ApplyParams(std::string_view transactionJson);
[[nodiscard]] std::string UndoParams(std::uint64_t revision);
[[nodiscard]] std::string SheetParams(std::string_view sheet, std::size_t maxItems);
[[nodiscard]] std::string RenderParams(std::string_view sheet, bool isSvg, std::int32_t widthPx);
// M8b2-T8: the re-layout's sheets as the caller named them ("/" the root page; none: every page), checked by
// the worker (UNKNOWN_SHEET, in the answer's transaction_error).
[[nodiscard]] std::string LayoutParams(const google::protobuf::RepeatedPtrField<std::string>& sheets);
// M8b3-T6: save_copy's params: {} with no target, else the release and whether the loss is accepted.
[[nodiscard]] std::string SaveCopyParams(std::string_view kicadTarget, bool shouldAcceptLoss);

// A new schematic's name (NewSchematic.name), or why it can't be one (BAD_SCHEMATIC_NAME).
[[nodiscard]] std::optional<kernel::ErrorInfo> CheckSchematicName(std::string_view name);

// --- Out of the worker ---

// What the worker's `open` gave.
struct OpenedSchematic
{
    std::uint64_t revision = 0;
    bool isReadOnly = false;
};
[[nodiscard]] OpenedSchematic ToOpenedSchematic(std::string_view resultJson);

// The worker's `apply` answer (an accepted or refused transaction's report) as an ApplyResult: the ops'
// results (with each new part's reference, notes and nets left with one pin), the transaction's refusal,
// the proof's findings (new_findings, checker "netlist_proof"), the PWR_FLAGs added, and each sheet drawn on
// a page bigger than A3 (Q103 a: new_findings, checker "schematic_layout", type "page_grown", severity INFO,
// the sentence as its message). M8b2-T8: the worker's `layout` answer is the same form (one result, op_id
// "layout"); a page the re-layout shrank is type "page_shrunk". M8b2-T8c: a part's side whose labels the step
// drew again (T2.11 rule 5c) is type "labels_redrawn", as is a label the step teed off its own lane
// (M8b2-T8f, T2.11 rule 5e: the same kind of note, its own words). The type comes from each note's kind in
// the worker's report (B904), never from its words; an unknown kind is refused (k_Internal).
[[nodiscard]] engine::v2::ApplyResult ToApplyResult(std::string_view reportJson,
                                                    const std::string& sessionId);

// The worker's `undo_to` answer as an ApplyResult: new_revision, committed (done), transaction_error (why
// not: READ_ONLY_PROJECT, UNKNOWN_REVISION, NOTHING_TO_UNDO, REPLAY_DIFFERS).
[[nodiscard]] engine::v2::ApplyResult ToUndoResult(std::string_view undoJson, const std::string& sessionId);

// The worker's `erc` answer (schematic/ErcJson.hpp's form) as the CheckReport RunErc answers (the proto's
// RunErcRequest comment says what each field holds).
[[nodiscard]] engine::v2::CheckReport ToCheckReport(std::string_view ercJson);

// The worker's `sheet` answer: the view's JSON (QueryResponse.items_json) and its summary.
struct SheetAnswer
{
    std::string itemsJson;
    std::string summary;
};
[[nodiscard]] SheetAnswer ToSheetAnswer(std::string_view resultJson);

// The worker's `render` answer as a RenderResponse: the image, its size, dpi, region (the page, nm) and a
// one-line summary.
[[nodiscard]] engine::v2::RenderResponse ToRenderResponse(std::string_view resultJson);

// The worker's `save_copy` answer as Export's files, a new schematic's two root files ("perfboard.kicad_sch",
// "perfboard.kicad_pro") renamed after `name` (unless a sheet of the copy has that file name already: then
// they keep theirs, and a warning says so); the project file's own name and its root sheet's file name in it
// ("meta.filename", "schematic.top_level_sheets[].filename") follow the new name; the worker's notes are
// added to `warnings`.
[[nodiscard]] std::map<std::string, std::string> ToExportFiles(std::string_view resultJson,
                                                               std::string_view name, bool isNewSchematic,
                                                               std::vector<std::string>& warnings);
// M8b3-T6: the worker's copy for an older KiCad in its `save_copy` answer, as Export's KicadDowngrade (the
// target, its schematic file version, the outcome, the files renamed as ToExportFiles renames them, KiCad's
// report and reason); nothing when the answer has none (no kicad_target was asked).
[[nodiscard]] std::optional<engine::v2::KicadDowngrade>
ToKicadDowngrade(std::string_view resultJson, std::string_view name, bool isNewSchematic);

// The worker's `journal` answer: the journal's text (every line, as `perfboard-schematic run --journal`
// writes it).
[[nodiscard]] std::string ToJournalText(std::string_view resultJson);

// The gRPC status for a refusal of the worker's (a call-level one: not a refused transaction or undo).
[[nodiscard]] grpc::StatusCode StatusOfWorkerError(std::string_view code);

} // namespace perfboard::api
