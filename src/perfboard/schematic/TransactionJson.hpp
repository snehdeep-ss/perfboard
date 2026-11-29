// TransactionJson: schematic transactions as JSON lines, in and out, for the worker's transaction path
// (`perfboard-schematic run`; M8b-T6's `apply`) and its tests. A small, plain form of the planner's own
// types (SchematicTransaction.hpp); M8b-T8 maps the proto to the same types.
//
// One transaction a line (blank lines and lines starting with '#' are skipped by the caller):
//   {"intent": "...", "branch": "main", "expect_revision": 3, "allow_partial": false,
//    "ops": [{"op_id": "r1", "rationale": "...", "sources": [{"kind","title","locator","quote"}],
//             <exactly one of the op keys below>}, ...]}
// Every key but "ops" and an op's "op_id" and kind is optional. The op keys, with the proto's field names:
//   "add_sheet": {"name", "parent"}
//   "add_symbol": {"refdes_prefix", "symbol_text" | "symbol_lib_id", "sheet", "fields": {"Value": "10k"},
//                  "shown": {"Value": false, "Val": true}}
//   "set_fields": {"symbol": "R3" | "@<op_id>", "fields": {...}, "shown": {...}}
//     ("shown", M8b2-T6a-1b D3: which fields are drawn; left out, each field keeps its mark; see
//     SchematicTransaction.hpp)
//   "connect": {"net", "pins": [{"ref": "R3" | "@<op_id>", "pin": "2"}, ...]}
//   "disconnect": {"pins": [...]}
//   "name_net": {"old_name", "new_name"}
//   "mark_no_connect": {"pin": {"ref", "pin"}}
//   "remove_symbol": {"symbol"}
//   "add_block": {...}, "add_sch_test_point": {...} (read only to be refused: UNSUPPORTED_OP)
// A key it does not know, a value of the wrong type, or no ops key is refused with a plain-English reason, so
// a typing slip is never taken silently.
//
// Out: one JSON object a transaction (keys sorted, one line):
//   {"transaction": n, "accepted": true|false, "revision": r,
//    "ops": [{"op_id", "status": "ok"|"rejected"|"skipped", "reference"?,
//             "error"?: {"code", "message", "hint"}, "notes"?: [...], "nets_left_short"?: [...]}, ...],
//    "refusal"?: {"code", "message", "hint"}, "findings"?: [{"kind": "split_net", "text": "..."}, ...],
//    "pwr_flags"?: [{"net", "pin": "J1.1", "reference": "#FLG01", "why"}],
//    "page_notes"?: [{"kind": "grown"|"shrunk"|"labels_redrawn", "text": "sheet power is drawn on A2: it did
//                   not fit A3"}], (Q103 a; the kind since B904, the API's finding type; "labels_redrawn"
//                   since M8b2-T8c: a part's side whose labels the step drew again, T2.11 rule 5c)
//    "overlaps"?: n}   (M8b2-T6b: `run --check-overlaps`' H1 pairs by KiCad's boxes on the pages changed)
//
// The worker's `run` (M8b-T7) reads request lines: a transaction (the form above), or an undo
//   {"undo_to": N}
// and answers an undo with one line (keys sorted):
//   {"done": true|false, "refusal"?: {"code", "hint", "message"}, "request": n, "revision": r, "undo_to": N}
// or, since M8b2-T8, a re-layout (the tidy op, T2.11 T8: the named sheets laid out again at once; "/" is the
// root page; no sheets, or an empty list: every page)
//   {"layout": {"sheets": ["/", "power"]}}
// answered as a transaction is, with one op result "layout" whose note says which sheets were laid out anew,
// how many parts they hold, and that every part on them may have moved; "page_notes" says each page that grew
// or shrank.

#pragma once

#include "perfboard/schematic/SchematicTransaction.hpp"
#include "perfboard/schematic/TransactionReport.hpp"

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace perfboard::schematic {

// One line's transaction, or a plain-English reason it is not one.
[[nodiscard]] std::variant<SchematicTransaction, std::string> ReadTransactionJson(std::string_view line);

// An undo request: back to revision `revision`'s state, as a new revision.
struct UndoToRequest
{
    std::uint64_t revision = 0;

    bool operator==(const UndoToRequest&) const = default;
};

// M8b2-T8: a re-layout of the named sheets (each a sheet's name, "/" the root page; empty: every page).
struct LayoutRequest
{
    std::vector<std::string> sheets;

    bool operator==(const LayoutRequest&) const = default;
};

// One request line of `run`: a transaction, an undo or a re-layout.
using SchematicRequest = std::variant<SchematicTransaction, UndoToRequest, LayoutRequest>;

// One line's request (a line with an "undo_to" key is an undo, one with a "layout" key a re-layout, and each
// holds nothing else; any other line is a transaction), or a plain-English reason it is not one.
[[nodiscard]] std::variant<SchematicRequest, std::string> ReadRequestJson(std::string_view line);

// The report of the `number`-th transaction (from 1) as one JSON line, with no newline at its end.
[[nodiscard]] std::string ToJsonLine(std::size_t number, const TransactionReport& report);

// The report of the `number`-th request (from 1), an undo, as one JSON line, with no newline at its end.
[[nodiscard]] std::string ToJsonLine(std::size_t number, const UndoReport& report);

} // namespace perfboard::schematic
