// SchematicTransaction: a change to the schematic by meaning, as plain C++ types that mirror the proto's
// SchematicTransaction and SchOp messages (proto/perfboard/engine/v2/perfboard_engine.proto, "Schematic").
// The API mapping fills them (M8b-T8); the planner (SchematicPlanner.hpp) checks them.
//
// Two ways this differs from the proto, on purpose:
// - AddSymbol carries the symbol's text (a KiCad `(symbol ...)`, the user's Q62 a) beside the library name;
//   exactly one of the two is set. The proto gets the text field in M8b-T8.
// - SetFields and RemoveSymbol name their part with one string (a reference "R3", or "@<op_id>" for a part
//   an earlier op of the same transaction added), not an ItemRef: a schematic part has no other name here.
//   A pin names its part the same way (PinRef::refdes).

#pragma once

#include "perfboard/schematic/Design.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <variant>
#include <vector>

namespace perfboard::schematic {

// proto Source: where a decision came from (feeds the Evidence Pack). The planner only checks its size.
struct SchSource
{
    std::string kind; // "datasheet", "app_note", "calc", "user", ...
    std::string title;
    std::string locator; // "p.12, §2.2.1" or a URL
    std::string quote;

    bool operator==(const SchSource&) const = default;
};

// A new sheet under `parent` (empty: the root).
struct AddSheet
{
    std::string name;
    std::string parent;

    bool operator==(const AddSheet&) const = default;
};

// A new part. The engine gives it its reference: the prefix and a number (SchematicPlanner.hpp).
struct AddSymbol
{
    std::string refdesPrefix; // "C": the part becomes C1, C2, ...
    std::string symbolLibId;  // a name in the project's library, "lib:name"; or empty
    std::string symbolText;   // the symbol as KiCad writes it, "(symbol \"Device:R\" ...)"; or empty
    std::string sheet;        // the sheet's name; empty: the root
    std::map<std::string, std::string> fields; // as SetFields: "Value", "Footprint", "MPN", ...
    // M8b2-T6a-1b D3: as SetFields' `shown`, after `fields`; a field it does not name has its default mark.
    // "{}": GCC's missing-initializer warning then accepts the older ops written without it.
    std::map<std::string, bool> shown{}; // NOLINT(readability-redundant-member-init): "{}" for GCC

    bool operator==(const AddSymbol&) const = default;
};

// Sets fields of a part. An empty value removes a user field and empties one of KiCad's own.
struct SetFields
{
    std::string symbol; // "R3" or "@<op_id>"
    std::map<std::string, std::string> fields;
    // M8b2-T6a-1b D3: whether a field is drawn on the sheet, by name ("Value": false, "Val": true), applied
    // after `fields`. It names "Reference" (only true: it is always shown), "Value" or a user field the part
    // has once `fields` is applied. A field it does not name keeps its mark; a user field that is removed
    // loses it (added again, it is hidden). With no mark at all: Reference and Value shown, user fields
    // hidden.
    std::map<std::string, bool> shown{}; // NOLINT(readability-redundant-member-init): "{}" for GCC

    bool operator==(const SetFields&) const = default;
};

// Puts pins on the net `net` (a new name makes a new net). An empty `net` (M8b2-T4, Q99) makes a net with no
// name, kept under an engine name "N$<n>", or adds the pins to the one net with no name some of them are on.
struct Connect
{
    std::vector<PinRef> pins;
    std::string net;

    bool operator==(const Connect&) const = default;
};

// Takes pins off their nets; a pin marked no-connect loses its mark (the lead, 2026-11-19).
struct Disconnect
{
    std::vector<PinRef> pins;

    bool operator==(const Disconnect&) const = default;
};

// Renames a net. Never joins two nets.
struct NameNet
{
    std::string oldName;
    std::string newName;

    bool operator==(const NameNet&) const = default;
};

// Marks a pin as left open on purpose.
struct MarkNoConnect
{
    PinRef pin;

    bool operator==(const MarkNoConnect&) const = default;
};

// Removes a part, its pins from their nets and its no-connect marks.
struct RemoveSymbol
{
    std::string symbol; // "R3" or "@<op_id>"

    bool operator==(const RemoveSymbol&) const = default;
};

// Mirrored only to be refused (UNSUPPORTED_OP in M8b-1, BACKLOG B502).
struct AddBlock
{
    std::string instanceName;
    std::string sheet;
    std::string blockId;
    std::string kicadSchFragment;
    std::map<std::string, std::string> params;
    std::map<std::string, std::string> portNets;

    bool operator==(const AddBlock&) const = default;
};

// Mirrored only to be refused (UNSUPPORTED_OP in M8b-1, BACKLOG B506).
struct AddSchTestPoint
{
    std::string net;
    std::string label;

    bool operator==(const AddSchTestPoint&) const = default;
};

using SchOpKind = std::variant<AddSheet, AddSymbol, SetFields, Connect, Disconnect, NameNet, MarkNoConnect,
                               RemoveSymbol, AddBlock, AddSchTestPoint>;

// proto SchOp.
struct SchOp
{
    std::string opId; // unique in the transaction; "@<op_id>" names the part an AddSymbol op added
    std::string rationale;
    std::vector<SchSource> sources;
    SchOpKind kind;

    bool operator==(const SchOp&) const = default;
};

// proto SchematicTransaction.
struct SchematicTransaction
{
    std::string branchId; // empty or "main"
    // The revision the caller expects the design to be at; nullopt: don't check (proto: `optional`).
    std::optional<std::uint64_t> expectRevision;
    bool isDryRun = false;
    bool shouldRunErc = false;
    bool isPartialAllowed = false; // proto allow_partial; false: all or nothing
    std::vector<SchOp> ops;
    std::string intent;

    bool operator==(const SchematicTransaction&) const = default;
};

} // namespace perfboard::schematic
