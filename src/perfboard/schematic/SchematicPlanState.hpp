// SchematicPlanState: the planner's working state and its op rules, shared by the planner's own files
// (SchematicPlanner.cpp, SchematicPartRules.cpp, SchematicFieldRules.cpp, SchematicNetRules.cpp). Not for
// other users: the planner's API is SchematicPlanner.hpp.
//
// Each Plan* function first checks its op against the state, and changes the state only when the op is
// accepted. So a refused op never changes what later ops see.

#pragma once

#include "perfboard/schematic/SchematicPlanner.hpp"

#include <cstddef>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace perfboard::schematic::plan_detail {

// The design after the valid ops so far, with lookups the rules need.
struct PlanState
{
    Design design; // its noConnectPins are not kept up to date here: `noConnect` is (the planner copies it)
    std::map<PinRef, std::string> netOfPin; // every pin on a net, and that net's name
    std::set<PinRef> noConnect;
    std::map<std::string, std::string> referenceOfOp; // an accepted AddSymbol's op id, and its reference
    std::set<std::string> refusedAddOps;              // op ids of refused AddSymbol ops (for a better hint)
    // An accepted AddSymbol's op id whose part a RemoveSymbol removed, and that op's id: its "@" name is
    // gone.
    std::map<std::string, std::string> removedBy;
};

// What an accepted op gives; it has already changed the state.
struct Accepted
{
    SchOpKind op;          // with every "@<op_id>" resolved
    std::string reference; // AddSymbol
    std::vector<std::string> notes;
    std::vector<std::string> netsLeftShort;
};

using Planned = std::variant<Accepted, SchErrorInfo>;

[[nodiscard]] PlanState MakeState(const Design& design);

[[nodiscard]] SchErrorInfo MakeError(std::string_view code, std::string message, std::string hint);

// Caller text echoed back in a message, cut to `maxBytes` (never inside a UTF-8 character) with "..." after.
[[nodiscard]] std::string ShortenText(std::string_view text, std::size_t maxBytes = k_maxSchNameBytes);

[[nodiscard]] bool HasControlCharacter(std::string_view text) noexcept;

// The part a name points to ("R3", or "@<op_id>"), or UNKNOWN_REF. Returns its index in state.design.parts.
[[nodiscard]] std::variant<std::size_t, SchErrorInfo> ResolvePart(const PlanState& state,
                                                                  const std::string& name);

// The pin, with its part's name resolved: its reference, its type; or UNKNOWN_REF, UNKNOWN_PIN.
struct ResolvedPin
{
    PinRef ref; // the part's reference, not "@<op_id>"
    PinType type = PinType::k_Passive;
};
[[nodiscard]] std::variant<ResolvedPin, SchErrorInfo> ResolvePin(const PlanState& state, const PinRef& pin);

// Connect's name rules (BAD_NAME, BUS_NOT_SUPPORTED, RESERVED_NET_NAME), for NameNet too.
[[nodiscard]] std::optional<SchErrorInfo> CheckNetName(std::string_view name);

// The net with this name in state.design.nets, or nullptr.
[[nodiscard]] Net* FindNetPtr(PlanState& state, std::string_view name) noexcept;

// Takes the pin off its net in the state; a net left with no pin is erased. Returns the net's name, or empty
// when the pin was on no net.
std::string RemovePinFromNet(PlanState& state, const PinRef& pin);

// A net with no name (an engine name, Q99) left with fewer than 2 pins is gone (T2.7b rule 5): its last pin,
// if any, is then on no net. Returns the note for the op's result, or nothing when the net is not such a net.
[[nodiscard]] std::optional<std::string> DropShortUnnamedNet(PlanState& state, const std::string& name);

// The op rules, one function per op kind (the lead's table).
// "lib:name": one colon, 1 to 256 bytes on each side, no control character. Names are taken as written:
// KiCad's "{slash}" escape is not undone.
[[nodiscard]] bool IsLibId(std::string_view text) noexcept;

// The fields of an AddSymbol or SetFields op (SchematicFieldRules.cpp): their names and values checked, then
// put on the part (an empty value removes a user field and empties one of KiCad's own; a new value keeps the
// field's shown mark).
[[nodiscard]] std::optional<SchErrorInfo> CheckFields(const std::map<std::string, std::string>& fields);
void ApplyFields(Part& part, const std::map<std::string, std::string>& fields);

// D3 (M8b2-T6a-1b): the op's shown marks, checked against the part once the op's fields are in (refused:
// REFERENCE_ALWAYS_SHOWN, BAD_FIELD for KiCad's other own fields or a name spelled otherwise, UNKNOWN_FIELD
// for a user field the part does not have), then put on it. A field the marks do not name keeps its mark; a
// mark given sets `hasShownMarks`; the first one also puts the Value's mark at its default, shown, before the
// marks are put on (until then a Value its library hides stays hidden, D3). `isNew`: an AddSymbol's part (its
// messages say "the new part").
[[nodiscard]] std::optional<SchErrorInfo> CheckShown(const Part& part,
                                                     const std::map<std::string, bool>& shown, bool isNew);
void ApplyShown(Part& part, const std::map<std::string, bool>& shown);

[[nodiscard]] Planned PlanAddSheet(const AddSheet& op, PlanState& state);
[[nodiscard]] Planned PlanAddSymbol(const AddSymbol& op, const std::string& opId, PlanState& state,
                                    const SymbolSource& symbolSource);
[[nodiscard]] Planned PlanSetFields(const SetFields& op, PlanState& state);
[[nodiscard]] Planned PlanRemoveSymbol(const RemoveSymbol& op, const std::string& opId, PlanState& state);
[[nodiscard]] Planned PlanConnect(const Connect& op, PlanState& state);
[[nodiscard]] Planned PlanDisconnect(const Disconnect& op, PlanState& state);
[[nodiscard]] Planned PlanNameNet(const NameNet& op, PlanState& state);
[[nodiscard]] Planned PlanMarkNoConnect(const MarkNoConnect& op, PlanState& state);

} // namespace perfboard::schematic::plan_detail
