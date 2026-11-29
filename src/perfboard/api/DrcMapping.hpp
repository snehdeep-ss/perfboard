// DrcMapping (M5-T8b): RunDrc's scope into the kernel's, and what a DRC covered into its CheckReport: the
// types checked and not checked (with the reason in plain words), the parts of a scoped check, and the
// estimated courtyard overlaps (analysis::FindEstimatedOverlaps). Pure functions: no KiCad, no gRPC call.
//
// The "not checked" fields are how a client tells "no findings" from "nothing looked for": a scoped report
// always lists types not checked, and always says findings with copper pours weren't looked at.

#pragma once

#include "perfboard/engine/v2/perfboard_engine.pb.h"
#include "perfboard/kernel/SessionTypes.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/ScopedDrc.hpp"
#include "perfboard/model/Board.hpp"

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace perfboard::api {

// The kernel's scope for a RunDrc request: nothing for a full DRC (no scope, or `full`). Or the first problem
// found without the board: EMPTY_QUERY (an items scope that names no item), EMPTY_REF (an item with no
// reference), BAD_REGION (a region whose min is above its max).
[[nodiscard]] std::variant<std::optional<kernel::DrcScope>, kernel::ErrorInfo>
ToDrcScope(const engine::v2::RunDrcRequest& in);

// Why a type wasn't checked, in plain words with what to do (TypeNotChecked.why).
[[nodiscard]] std::string_view NotCheckedWhy(kicad::NotCheckedReason reason);

// The DRC types KiCad has (Session::GetDrcTypesConst), and of them the schematic parity check's, which no DRC
// of ours looks for (Session::GetSchematicDrcTypesConst).
struct DrcTypes
{
    std::span<const std::string> allTypes;
    std::span<const std::string> schematicTypes;
};

// A full DRC's report: ToProto(DrcResult) (ProtoMapping.hpp), with scope CHECK_SCOPE_FULL; every type of
// `types` in exactly one place: the schematic parity types in types_not_checked (NEEDS_SCHEMATIC), the
// disabled rules in disabled_rules (the board's ignored types; the library checks when some part wasn't
// checked), every other one in checked_types; and the estimated overlaps of every part of `model` (the board
// at the head). `areFillsStale`: the pours' fills at the head wait for a refill (B723: each pour a finding
// names says fill_pending).
[[nodiscard]] engine::v2::CheckReport ToFullReport(const kicad::BoardInspector::DrcResult& in,
                                                   const DrcTypes& types, const model::Board& model,
                                                   std::int32_t maxFindingsPerType, bool areFillsStale);

// A scoped DRC's report (Session::RunScopedDrc(const DrcScope&), no error): ToProto(DrcResult) of its
// findings, with `scope`, the types it checked (less the disabled rules) and those it didn't, each with its
// reason and NotCheckedWhy; scope_parts by the parts' unique names; pour_findings_not_checked;
// place_view_items; near_findings_not_shown; and the estimated overlaps of the scope's parts. `areFillsStale`
// as for ToFullReport (a scoped DRC leaves findings with pours out, so none says fill_pending).
[[nodiscard]] engine::v2::CheckReport ToScopedReport(const kernel::ScopedDrcAnswer& in,
                                                     engine::v2::CheckScope scope, const model::Board& model,
                                                     std::int32_t maxFindingsPerType, bool areFillsStale);

// M5-T9: an Apply's or Undo's check of its edit into `out`: new_findings, changed_findings and
// resolved_findings (none excluded, no unconnected_items; ids "drc-new-1", "drc-changed-1",
// "drc-resolved-1", ...), and `check`: the scoped DRC's report of the edit (ToScopedReport's, with
// CHECK_SCOPE_EDIT, scope_parts the parts moved, `pours` of the checked revision), the excluded new, changed
// and resolved findings apart (their comment kept), the per-net unconnected changes, the counts and (M5-T10)
// the revision checked. `wasAsked`: the call asked for scoped_drc; a committed call that asked and has no
// check says why not (ApplyResult::whyNotChecked).
void AddEditCheck(const kernel::ApplyResult& in, bool wasAsked, const model::Board& model,
                  engine::v2::ApplyResult& out);

} // namespace perfboard::api
