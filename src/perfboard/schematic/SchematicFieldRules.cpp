// The op rules for a part's fields, shared by AddSymbol and SetFields: the fields' names and values (the
// lead's table in docs/plan/milestones/M8b-schematic-engine.md, "M8b-T5: the op rules") and which fields are
// shown (M8b2-T6a-1b D3, docs/plan/milestones/M8b2-readable-drawing.md).

#include "perfboard/schematic/SchematicPlanState.hpp"

#include <algorithm>
#include <array>
#include <format>
#include <map>
#include <optional>
#include <string>
#include <string_view>

namespace perfboard::schematic::plan_detail {

namespace {

namespace code = sch_error_code;

std::string ToLower(const std::string_view text)
{
    std::string lower(text);
    for (char& c : lower) {
        if (c >= 'A' && c <= 'Z') {
            c = static_cast<char>(c - 'A' + 'a');
        }
    }
    return lower;
}

// KiCad's own field whose name this is when case is ignored ("value" -> "Value"); empty for any other name.
std::string_view OwnFieldSpelling(const std::string_view name)
{
    static constexpr std::array<std::string_view, 5> k_ownFields = {"Reference", "Value", "Footprint",
                                                                    "Datasheet", "Description"};
    const std::string lower = ToLower(name);
    for (const std::string_view own : k_ownFields) {
        if (ToLower(own) == lower) {
            return own;
        }
    }
    return {};
}

std::optional<SchErrorInfo> CheckField(const std::string& name, const std::string& value)
{
    const std::string shown = ShortenText(name);
    const std::string_view own = OwnFieldSpelling(name); // KiCad's own fields, matched ignoring case
    if (own == "Reference") {
        return MakeError(code::k_referenceIsEngines, std::format("the {} field is the engine's", shown),
                         "leave it out: AddSymbol gives each part its reference");
    }
    if (!own.empty() && own != name) {
        return MakeError(code::k_badField,
                         std::format(R"(the field name "{}" is KiCad's {} spelled otherwise)", shown, own),
                         std::format(R"(spell it "{}", as KiCad does)", own));
    }
    if (name.empty() || name.size() > k_maxSchNameBytes || HasControlCharacter(name)) {
        return MakeError(code::k_badField,
                         std::format(R"(the field name "{}" is empty, longer than {} bytes or has a control )"
                                     "character",
                                     shown, k_maxSchNameBytes),
                         R"(use a short plain name such as "MPN")");
    }
    // Not in the lead's table, read from Design.hpp: these names are KiCad's (hidden ki_* fields, a sheet's
    // fields) and never a part's user field.
    if (name.starts_with("ki_") || name == "Sheetname" || name == "Sheetfile") {
        return MakeError(code::k_badField, std::format(R"(the field name "{}" is KiCad's own)", shown),
                         "choose another name");
    }
    if (value.size() > k_maxFieldValueBytes) {
        return MakeError(
            code::k_badField,
            std::format("the value of field {} is longer than {} bytes", shown, k_maxFieldValueBytes),
            "shorten the value; put a long text in a document and give its name");
    }
    if (name == "Footprint" && !value.empty() && !IsLibId(value)) {
        return MakeError(code::k_badFootprintId,
                         std::format(R"(the footprint "{}" is not "lib:name")", ShortenText(value)),
                         R"(name it with its library, e.g. "Resistor_SMD:R_0402_1005Metric")");
    }
    return std::nullopt;
}

// One mark of `shown` against the part as it is once the op's fields are in. `isNew`: the part an AddSymbol
// op adds, whose reference the caller has not got yet.
std::optional<SchErrorInfo> CheckOneMark(const Part& part, const std::string& name, const bool isShown,
                                         const bool isNew)
{
    const std::string shown = ShortenText(name);
    const std::string_view own = OwnFieldSpelling(name);
    if (!own.empty() && own != name) {
        return MakeError(code::k_badField,
                         std::format(R"(the field name "{}" is KiCad's {} spelled otherwise)", shown, own),
                         std::format(R"(spell it "{}", as KiCad does)", own));
    }
    if (own == "Reference") {
        if (isShown) {
            return std::nullopt;
        }
        return MakeError(code::k_referenceAlwaysShown,
                         std::format("{} can't be hidden: a part is always drawn with it",
                                     isNew ? std::string("the new part's Reference")
                                           : std::format("the Reference of {}", part.refdes)),
                         R"(leave "Reference" out of "shown", or mark it true)");
    }
    if (own == "Value") {
        return std::nullopt;
    }
    if (!own.empty()) {
        return MakeError(code::k_badField,
                         std::format("the {} field is never drawn: the drawing shows only the Reference, the "
                                     "Value and the user's own fields",
                                     own),
                         std::format(R"(leave "{}" out of "shown")", own));
    }
    if (std::ranges::find(part.fields, name, &Field::name) == part.fields.end()) {
        return MakeError(code::k_unknownField,
                         std::format("{} has no field {} to show or hide",
                                     isNew ? std::string("the new part") : part.refdes, shown),
                         "give the field a value in \"fields\" first (in this op or an earlier one); a field "
                         "set to an empty value is gone");
    }
    return std::nullopt;
}

} // namespace

bool IsLibId(const std::string_view text) noexcept
{
    const std::size_t colon = text.find(':');
    return colon != std::string_view::npos && colon > 0 && colon <= k_maxSchNameBytes &&
           colon + 1 < text.size() && text.size() - colon - 1 <= k_maxSchNameBytes &&
           text.find(':', colon + 1) == std::string_view::npos && !HasControlCharacter(text);
}

std::optional<SchErrorInfo> CheckFields(const std::map<std::string, std::string>& fields)
{
    for (const auto& [name, value] : fields) {
        if (auto error = CheckField(name, value)) {
            return error;
        }
    }
    return std::nullopt;
}

void ApplyFields(Part& part, const std::map<std::string, std::string>& fields)
{
    for (const auto& [name, value] : fields) {
        if (name == "Value") {
            part.value = value;
        } else if (name == "Footprint") {
            part.footprint = value;
        } else if (name == "Datasheet") {
            part.datasheet = value;
        } else if (name == "Description") {
            part.description = value;
        } else if (value.empty()) {
            std::erase_if(part.fields, [&name](const Field& field) { return field.name == name; });
        } else if (const auto found = std::ranges::find(part.fields, name, &Field::name);
                   found != part.fields.end()) {
            found->value = value; // D3: a new value keeps the field's shown mark
        } else {
            part.fields.push_back({name, value});
        }
    }
    std::ranges::sort(part.fields);
}

std::optional<SchErrorInfo> CheckShown(const Part& part, const std::map<std::string, bool>& shown,
                                       const bool isNew)
{
    for (const auto& [name, isShown] : shown) {
        if (auto error = CheckOneMark(part, name, isShown, isNew)) {
            return error;
        }
    }
    return std::nullopt;
}

void ApplyShown(Part& part, const std::map<std::string, bool>& shown)
{
    if (!shown.empty() && !part.hasShownMarks) {
        // The first mark: from now on the marks decide, from their default (the Value shown), not from the
        // library's flags (D3).
        part.hasShownMarks = true;
        part.isValueShown = true;
    }
    for (const auto& [name, isShown] : shown) {
        if (name == "Value") {
            part.isValueShown = isShown;
            continue;
        }
        if (const auto found = std::ranges::find(part.fields, name, &Field::name);
            found != part.fields.end()) {
            found->isShown = isShown;
        }
    }
}

} // namespace perfboard::schematic::plan_detail
