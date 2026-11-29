// SchematicPlanner: checks a schematic transaction against the design as it stands and works out the design
// after it (M8b-T5). The rules are the lead's, written before the code: "M8b-T5: the op rules" in
// docs/plan/milestones/M8b-schematic-engine.md. A pure function of (transaction, design, head revision, the
// symbols it may use): it changes nothing, reads no file and has no clock.
//
// It works like the board's planner (kernel/TransactionPlanner.hpp), whose transaction codes and limits it
// reuses with the same strings:
// - Each op is checked against the state left by the valid ops before it ("add a part, then connect it").
// - A transaction error (unknown branch, stale revision, no ops, ...) refuses the whole transaction: every
//   op is reported as skipped, and nothing changes.
// - All or nothing (the default): if any op is refused, the valid ones are reported as skipped and nothing
//   changes. All ops are still checked, so the caller sees every problem at once.
// - allow_partial: the valid ops apply, the refused ones are listed.
// Ops name a part by its reference ("R3"), or by "@<op_id>" for the part an earlier AddSymbol op of the same
// transaction added (the caller can't know the reference the engine will give it).
//
// The design after the transaction always passes Validate when the design before did: the rules are at least
// as strict as Validate's.

#pragma once

#include "perfboard/schematic/Design.hpp"
#include "perfboard/schematic/PowerNets.hpp"
#include "perfboard/schematic/SchematicTransaction.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::schematic {

// Limits. The first five are the board planner's (kernel/TransactionPlanner.hpp), with the same values.
inline constexpr std::size_t k_maxSchOps = 10'000;
inline constexpr std::size_t k_maxSchOpIdBytes = 128;
inline constexpr std::size_t k_maxSchTextBytes = 4'000;        // intent, rationale
inline constexpr std::size_t k_maxSchSources = 32;             // per op
inline constexpr std::size_t k_maxSchSourceFieldBytes = 2'000; // each field of a source
inline constexpr std::size_t k_maxSchNameBytes = 256;          // a branch, sheet, net or field name
inline constexpr std::size_t k_maxFieldValueBytes = 4'000;
inline constexpr std::size_t k_maxRefdesPrefixBytes = 8;
inline constexpr std::size_t k_maxParts = 5'000;    // in a design
inline constexpr std::size_t k_maxPartPins = 2'000; // in one symbol
inline constexpr std::size_t k_maxSymbolTextBytes =
    1'048'576; // one symbol's text (1 MB), refused before reading
inline constexpr std::string_view k_schMainBranch = "main";

// The stable codes (SchErrorInfo::code). Part of the API: never change one, only add.
namespace sch_error_code {
// The transaction's, the same strings as the board planner's.
inline constexpr std::string_view k_unknownBranch = "UNKNOWN_BRANCH";
inline constexpr std::string_view k_staleRevision = "STALE_REVISION";
inline constexpr std::string_view k_noOps = "NO_OPS";
inline constexpr std::string_view k_tooManyOps = "TOO_MANY_OPS";
inline constexpr std::string_view k_textTooLong = "TEXT_TOO_LONG"; // also an op's
inline constexpr std::string_view k_emptyOpId = "EMPTY_OP_ID";
inline constexpr std::string_view k_duplicateOpId = "DUPLICATE_OP_ID";
inline constexpr std::string_view k_unsupportedOp = "UNSUPPORTED_OP"; // AddBlock, AddSchTestPoint (M8b-1)
inline constexpr std::string_view k_unknownRef = "UNKNOWN_REF";
// The ops'.
inline constexpr std::string_view k_badName = "BAD_NAME";
inline constexpr std::string_view k_nameTaken = "NAME_TAKEN";
inline constexpr std::string_view k_unknownSheet = "UNKNOWN_SHEET";
inline constexpr std::string_view k_sheetTooDeep = "SHEET_TOO_DEEP";
inline constexpr std::string_view k_badRefdesPrefix = "BAD_REFDES_PREFIX";
inline constexpr std::string_view k_badSymbol = "BAD_SYMBOL";
inline constexpr std::string_view k_powerSymbolNotAPart = "POWER_SYMBOL_NOT_A_PART";
inline constexpr std::string_view k_unknownSymbol = "UNKNOWN_SYMBOL";
inline constexpr std::string_view k_tooManyParts = "TOO_MANY_PARTS";
inline constexpr std::string_view k_referenceIsEngines = "REFERENCE_IS_ENGINES";
inline constexpr std::string_view k_badField = "BAD_FIELD";
inline constexpr std::string_view k_badFootprintId = "BAD_FOOTPRINT_ID";
inline constexpr std::string_view k_busNotSupported = "BUS_NOT_SUPPORTED";
inline constexpr std::string_view k_reservedNetName = "RESERVED_NET_NAME";
inline constexpr std::string_view k_unknownPin = "UNKNOWN_PIN";
inline constexpr std::string_view k_pinOnOtherNet = "PIN_ON_OTHER_NET";
inline constexpr std::string_view k_pinIsNoConnect = "PIN_IS_NO_CONNECT";
inline constexpr std::string_view k_unknownNet = "UNKNOWN_NET";
inline constexpr std::string_view k_pinOnNet = "PIN_ON_NET";
inline constexpr std::string_view k_noConnectOnPowerPin = "NO_CONNECT_ON_POWER_PIN";
// Added by the code, not in the lead's table: a Connect with no pin (it would make a net with no pin).
inline constexpr std::string_view k_noPins = "NO_PINS";
// Added with M8b-T6's review: a symbol with a hidden power_in pin (KiCad joins it by its name, out of sight).
inline constexpr std::string_view k_hiddenPowerPin = "HIDDEN_POWER_PIN";
// M8b2-T4 (Q99, T2.7b): a Connect with no name that needs one: one pin alone, a pin on a named net, a power
// pin, or pins on two sheets.
inline constexpr std::string_view k_nameNeeded = "NAME_NEEDED";
// M8b2-T6a-1b D3: a "shown" mark that hides the Reference; a mark on a user field the part does not have.
inline constexpr std::string_view k_referenceAlwaysShown = "REFERENCE_ALWAYS_SHOWN";
inline constexpr std::string_view k_unknownField = "UNKNOWN_FIELD";
} // namespace sch_error_code

// proto ErrorInfo: a problem the AI harness can act on.
struct SchErrorInfo
{
    std::string code;    // one of sch_error_code
    std::string message; // what is wrong, for people; caller text in it is cut short
    std::string hint;    // what to do about it

    bool operator==(const SchErrorInfo&) const = default;
};

// proto OpResult, with what an accepted op gave.
struct SchOpResult
{
    enum class Status : std::uint8_t {
        k_Ok,       // valid (and applied, unless the transaction is a dry run)
        k_Rejected, // invalid: `error` says why
        k_Skipped,  // not applied because something else failed (all or nothing, or a transaction error)
    };
    std::string opId; // cut to k_maxSchOpIdBytes
    Status status = Status::k_Ok;
    std::optional<SchErrorInfo> error; // set when k_Rejected
    std::string reference;             // an accepted AddSymbol: the reference it got ("R4")
    // An accepted op: what it left as it was, in plain English ("R1.1 is on GND already: nothing changed").
    std::vector<std::string> notes;
    // An accepted RemoveSymbol: every net it left with fewer than 2 pins, by name ("a net left with no pin is
    // gone" is in `notes`). A net with no name (an engine name, Q99) left with 1 pin is listed too, although
    // it is gone already: its last pin is on no net (its note says so).
    std::vector<std::string> netsLeftShort;

    bool operator==(const SchOpResult&) const = default;
};

// One accepted op, as the drawing (M8b-T6) applies it, in op order.
struct SchChange
{
    std::size_t opIndex = 0; // the op's place in the transaction
    // The op with every "@<op_id>" replaced by the reference that op's part got. An AddSymbol's symbolText is
    // the text used (as given, or as the library gave it) and its symbolLibId the part's libId.
    SchOpKind op;
    std::string reference; // AddSymbol: the reference it got

    bool operator==(const SchChange&) const = default;
};

struct SchematicPlan
{
    std::optional<SchErrorInfo> transactionError; // set: the whole transaction is refused
    std::vector<SchOpResult> results;             // one per op, in op order
    std::vector<SchChange> changes;               // empty when nothing may be applied
    // The design the transaction was planned on, as given (M8b2-T7: the step-by-step drawing finds the nets
    // whose name or pins changed by it, T2.11 T7 rule 5).
    Design designBefore;
    // The design after the transaction (the design before when nothing may be applied), in canonical order
    // (SortDesign).
    Design designAfter;
    // The power nets of designAfter, with where a PWR_FLAG is needed and why (FindPowerNets).
    std::vector<PowerNet> powerNets;

    [[nodiscard]] bool HasChanges() const noexcept { return !changes.empty(); }
};

// Looks up a symbol of the project's library by its name ("Device:R") and gives its text, as KiCad writes it
// ("(symbol \"R\" ...)"); nullopt when the library has no such symbol. Must give the same answer for the same
// name every time (the plan must be repeatable).
using SymbolSource = std::function<std::optional<std::string>(const std::string& libId)>;

// `headRevision` is the design's current revision (for expect_revision). `symbolSource` may be empty: then
// every library name is UNKNOWN_SYMBOL.
[[nodiscard]] SchematicPlan PlanSchematicTransaction(const SchematicTransaction& transaction,
                                                     const Design& design, std::uint64_t headRevision,
                                                     const SymbolSource& symbolSource);

// The reference the next part with this prefix gets in the design: the prefix and one more than the highest
// number that prefix has ("R" with R1, R7 -> "R8"; none -> "R1"). A reference counts when it is the prefix
// followed by digits only ("R07" counts as 7; "RV1" and "R1A" do not count for "R"). If that reference is
// somehow taken, the next free number.
[[nodiscard]] std::string NextReference(const Design& design, std::string_view prefix);

} // namespace perfboard::schematic
