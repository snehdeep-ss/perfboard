// ErcReport: the findings of KiCad's ERC (electrical rule check) as plain data with no KiCad (M8b-T4). The
// schematic worker fills it (kicad_sch/SchematicErc.hpp); M8b-T8 maps it to the proto's CheckReport, the same
// form the board's DRC answers in: the findings, the project's exclusions kept apart (never hidden), the
// checks the project switches off, and the checks the engine can't run as `kicad-cli` runs them (never just
// missing).
//
// MakeErcReport puts every list in one fixed order, so two runs on the same project give the same report.

#pragma once

#include <compare>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::schematic {

// A finding's severity, the project's for its check (KiCad's ERC knows only these two for a finding).
enum class ErcSeverity : std::uint8_t {
    k_Error,
    k_Warning,
};

// "error" or "warning", as kicad-cli's JSON report writes them. Part of the API: never change one.
[[nodiscard]] std::string_view ToString(ErcSeverity severity) noexcept;

// What kind of thing a finding names, which says which of ErcItem's fields are filled.
enum class ErcItemKind : std::uint8_t {
    k_Pin,      // ref and pin
    k_Symbol,   // ref
    k_Field,    // ref (its symbol's, empty for a field of something else) and text (the field's name)
    k_Label,    // text: a local, global, hierarchical or directive label's text
    k_SheetPin, // text (the pin's name) and sheetName (the sheet it sits on)
    k_Sheet,    // sheetName
    k_Other,    // only the place: a wire, a junction, a no-connect mark, a bus entry, a text, ...
};

// "pin", "symbol", "field", "label", "sheet_pin", "sheet", "other". Part of the API: never change one.
[[nodiscard]] std::string_view ToString(ErcItemKind kind) noexcept;

// One item a finding names.
struct ErcItem
{
    ErcItemKind kind = ErcItemKind::k_Other;
    std::string ref;       // k_Pin, k_Symbol, k_Field: the symbol's reference on the finding's sheet ("R1")
    std::string pin;       // k_Pin: the pin's number ("2")
    std::string text;      // k_Label, k_SheetPin: the text; k_Field: the field's name
    std::string sheetName; // k_SheetPin, k_Sheet: the sheet's name
    std::int64_t xNm = 0;  // where the item is, on its sheet (KiCad's item position)
    std::int64_t yNm = 0;
    std::string description; // KiCad's own words for the item, as kicad-cli's report gives them
    std::string uuid;        // KiCad's ID of the item

    auto operator<=>(const ErcItem&) const = default;
};

// One finding of KiCad's ERC.
struct ErcFinding
{
    std::string type; // KiCad's key for the check, as kicad-cli's JSON names it ("pin_not_connected")
    ErcSeverity severity = ErcSeverity::k_Error; // the project's for KiCad's check code, excluded ones too
    std::string message;                         // KiCad's text, untranslated
    std::string sheetPath;     // the sheet KiCad files it under, by sheet names ("/", "/power/")
    std::string sheetUuidPath; // the same sheet by KiCad's IDs (kicad-cli's report's uuid_path)
    std::int64_t xNm = 0;      // where KiCad puts its marker, on that sheet
    std::int64_t yNm = 0;
    std::vector<ErcItem>
        items;               // in KiCad's order: the main item, then the other (kicad-cli's report names 2)
    bool isExcluded = false; // the project excludes it (KiCad's "exclude this violation", in the .kicad_pro)
    std::string exclusionComment; // the designer's note on that exclusion; may be empty

    auto operator<=>(const ErcFinding&) const = default;
};

// How many findings of one check, errors and warnings apart: one key can hold both (KiCad's pin_to_pin has a
// warning code and an error code). The proto's FindingCount shape.
struct ErcCount
{
    std::string type;
    std::int64_t errors = 0;
    std::int64_t warnings = 0;

    auto operator<=>(const ErcCount&) const = default;
};

// A check the engine can't run as `kicad-cli` runs it, and why.
// Why the engine can't run a check, as a stable key (M8b-T8): the API maps each to its own reason value.
inline constexpr std::string_view k_needsFootprintsKey = "needs_footprints";

struct ErcSkippedCheck
{
    std::string type; // KiCad's key, e.g. "footprint_link_issues"
    std::string reason;
    std::string reasonKey; // k_needsFootprintsKey; part of the API: never change one

    auto operator<=>(const ErcSkippedCheck&) const = default;
};

struct ErcReport
{
    std::vector<ErcFinding> findings;         // not excluded; sorted (MakeErcReport)
    std::vector<ErcFinding> excludedFindings; // the project's exclusions, kept apart; sorted the same way
    std::int64_t errors = 0;                  // in `findings` only
    std::int64_t warnings = 0;
    std::vector<ErcCount> counts;           // of `findings`, one per type, sorted by type
    std::vector<ErcCount> excludedCounts;   // of `excludedFindings`, the same way
    std::vector<std::string> disabledRules; // the checks the project switches off ("ignore"), sorted
    // The checks the project has on that the engine can't run as `kicad-cli` runs them, sorted by type. A
    // finding of such a check may be missing from `findings`.
    std::vector<ErcSkippedCheck> engineSkippedRules;

    bool operator==(const ErcReport&) const = default;
};

// The report from every finding, excluded ones marked: they are split by isExcluded, each list is sorted (by
// sheet, type, place, items, message, severity, comment), counted and the two lists of rules sorted.
[[nodiscard]] ErcReport MakeErcReport(std::vector<ErcFinding> allFindings,
                                      std::vector<std::string> disabledRules,
                                      std::vector<ErcSkippedCheck> engineSkippedRules);

} // namespace perfboard::schematic
