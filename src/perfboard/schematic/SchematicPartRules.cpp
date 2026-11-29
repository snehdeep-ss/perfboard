// The op rules for sheets and parts: AddSheet, AddSymbol, SetFields, RemoveSymbol (the lead's table in
// docs/plan/milestones/M8b-schematic-engine.md, "M8b-T5: the op rules"). The fields' own rules are in
// SchematicFieldRules.cpp.

#include "perfboard/schematic/SchematicPlanState.hpp"
#include "perfboard/schematic/SymbolText.hpp"

#include <algorithm>
#include <format>
#include <map>
#include <set>
#include <utility>

namespace perfboard::schematic::plan_detail {

namespace {

namespace code = sch_error_code;

bool HasSheet(const PlanState& state, const std::string& name)
{
    return std::ranges::find(state.design.sheets, name, &Sheet::name) != state.design.sheets.end();
}

std::optional<SchErrorInfo> CheckSheetExists(const PlanState& state, const std::string& sheet)
{
    if (sheet.empty() || HasSheet(state, sheet)) {
        return std::nullopt;
    }
    return MakeError(code::k_unknownSheet, std::format("no sheet {}", ShortenText(sheet)),
                     "leave the sheet empty for the root sheet, or add the sheet first with AddSheet");
}

bool IsRefdesPrefix(const std::string_view prefix) noexcept
{
    return !prefix.empty() && prefix.size() <= k_maxRefdesPrefixBytes &&
           std::ranges::all_of(prefix, [](const char c) { return c >= 'A' && c <= 'Z'; });
}

// The symbol's text (as given, or from the library), or why there is none.
std::variant<std::string, SchErrorInfo> SymbolTextOf(const AddSymbol& op, const SymbolSource& symbolSource)
{
    if (op.symbolText.empty() == op.symbolLibId.empty()) {
        return MakeError(code::k_badSymbol,
                         "AddSymbol needs exactly one of the symbol's text or a library name",
                         R"(send the symbol as KiCad writes it, (symbol "lib:name" ...), or name one the )"
                         "project's library has");
    }
    if (!op.symbolText.empty()) {
        if (op.symbolText.size() > k_maxSymbolTextBytes) {
            return MakeError(code::k_badSymbol,
                             std::format("the symbol's text is {} bytes; the limit is {}",
                                         op.symbolText.size(), k_maxSymbolTextBytes),
                             "send one symbol, not a library");
        }
        return op.symbolText;
    }
    if (!IsLibId(op.symbolLibId)) {
        return MakeError(
            code::k_badSymbol,
            std::format(R"(the library name "{}" is not "lib:name")", ShortenText(op.symbolLibId)),
            R"(name the symbol with its library, e.g. "Device:R")");
    }
    std::optional<std::string> text = symbolSource ? symbolSource(op.symbolLibId) : std::nullopt;
    if (text && text->size() > k_maxSymbolTextBytes) {
        return MakeError(code::k_badSymbol,
                         std::format("the library's text of {} is over {} bytes", ShortenText(op.symbolLibId),
                                     k_maxSymbolTextBytes),
                         "send the symbol's text with the op instead");
    }
    if (!text) {
        return MakeError(code::k_unknownSymbol,
                         std::format("the project's library has no symbol {}", ShortenText(op.symbolLibId)),
                         "send the symbol's text with the op instead, or name a symbol the library has");
    }
    return *std::move(text);
}

// The symbol read from its text, checked as a part's symbol.
std::variant<SymbolInfo, SchErrorInfo> ReadPartSymbol(const std::string& text)
{
    auto read = ReadSymbolText(text);
    if (auto* problem = std::get_if<std::string>(&read)) {
        return MakeError(code::k_badSymbol, std::format("the symbol does not read: {}", *problem),
                         "send one symbol exactly as KiCad writes it in a schematic's lib_symbols");
    }
    SymbolInfo symbol = std::get<SymbolInfo>(std::move(read));
    const std::string name = ShortenText(symbol.name);
    if (!IsLibId(symbol.name)) {
        return MakeError(
            code::k_badSymbol, std::format(R"(the symbol is named "{}", not "lib:name")", name),
            R"(name the symbol with its library, (symbol "Device:R" ...), each part 1 to 256 bytes)");
    }
    if (symbol.isPower) {
        return MakeError(code::k_powerSymbolNotAPart, std::format("{} is a power symbol", name),
                         R"(power comes from net names: connect the pins to a net such as "GND" or "+3V3", )"
                         "and the engine draws the power symbols");
    }
    if (symbol.name.starts_with("power:")) {
        return MakeError(
            code::k_badSymbol, std::format(R"(the symbol "{}" is in the library "power")", name),
            R"(the library name "power" is the engine's own, for the power symbols it draws: put )"
            "the part's symbol in a library of another name");
    }
    for (std::size_t index = 0; index < symbol.pins.size(); ++index) {
        if (symbol.pins[index].type == PinType::k_PowerIn && symbol.pinEnds.at(index).isHidden) {
            return MakeError(
                code::k_hiddenPowerPin,
                std::format("{} has a hidden power_in pin {}", name, ShortenText(symbol.pins[index].number)),
                "KiCad joins hidden power pins to a net of their name, out of sight: use a symbol "
                "with visible power pins and connect them");
        }
    }
    if (symbol.pins.empty() || symbol.pins.size() > k_maxPartPins) {
        return MakeError(
            code::k_badSymbol,
            std::format("{} has {} pins; a part needs 1 to {}", name, symbol.pins.size(), k_maxPartPins),
            "send a symbol with its pins");
    }
    std::set<std::string> numbers;
    for (const Pin& pin : symbol.pins) {
        if (!numbers.insert(pin.number).second) {
            return MakeError(
                code::k_badSymbol,
                std::format("{} has more than one pin numbered {}", name, ShortenText(pin.number)),
                "stacked pins are not supported yet (B521): send a symbol with one pin per "
                "number");
        }
    }
    return symbol;
}

Planned CheckAndAddSymbol(const AddSymbol& op, const std::string& opId, PlanState& state,
                          const SymbolSource& symbolSource)
{
    if (!IsRefdesPrefix(op.refdesPrefix)) {
        return MakeError(code::k_badRefdesPrefix,
                         std::format(R"(the reference prefix "{}" is not 1 to {} capital letters)",
                                     ShortenText(op.refdesPrefix), k_maxRefdesPrefixBytes),
                         "use the usual letters: R, C, U, J, ...");
    }
    if (auto error = CheckSheetExists(state, op.sheet)) {
        return *std::move(error);
    }
    if (auto error = CheckFields(op.fields)) {
        return *std::move(error);
    }
    if (state.design.parts.size() >= k_maxParts) {
        return MakeError(code::k_tooManyParts, std::format("the design has {} parts already", k_maxParts),
                         "a design holds at most 5,000 parts");
    }
    auto text = SymbolTextOf(op, symbolSource);
    if (auto* error = std::get_if<SchErrorInfo>(&text)) {
        return std::move(*error);
    }
    auto symbol = ReadPartSymbol(std::get<std::string>(text));
    if (auto* error = std::get_if<SchErrorInfo>(&symbol)) {
        return std::move(*error);
    }
    auto& info = std::get<SymbolInfo>(symbol);
    Accepted accepted;
    accepted.reference = NextReference(state.design, op.refdesPrefix);
    Part part{accepted.reference,
              op.symbolLibId.empty() ? info.name : op.symbolLibId, // a text's own name: lib:name
              info.value,
              info.footprint,
              info.datasheet,
              info.description,
              op.sheet,
              {},
              std::move(info.pins)};
    // D3: a part never marked keeps its library's flags: a Value its library hides is not drawn (ApplyShown
    // puts the marks' default back once a mark is given).
    part.isValueShown = !info.isValueHidden;
    ApplyFields(part, op.fields);
    if (auto error = CheckShown(part, op.shown, true)) {
        return *std::move(error);
    }
    ApplyShown(part, op.shown);
    std::ranges::sort(part.pins);
    AddSymbol resolved = op;
    resolved.symbolText = std::get<std::string>(std::move(text));
    resolved.symbolLibId = part.libId;
    accepted.op = std::move(resolved);
    state.design.parts.push_back(std::move(part));
    state.referenceOfOp[opId] = accepted.reference;
    return accepted;
}

} // namespace

Planned PlanAddSheet(const AddSheet& op, PlanState& state)
{
    const std::string shown = ShortenText(op.name);
    if (op.name.empty() || op.name.size() > k_maxSchNameBytes || op.name.find('/') != std::string::npos ||
        HasControlCharacter(op.name)) {
        return MakeError(
            code::k_badName,
            std::format(R"(the sheet name "{}" is empty, longer than {} bytes, or has a "/" or a )"
                        "control character",
                        shown, k_maxSchNameBytes),
            R"(use a short plain name such as "power")");
    }
    if (HasSheet(state, op.name)) {
        return MakeError(code::k_nameTaken, std::format("a sheet is named {} already", shown),
                         "choose another name");
    }
    if (!op.parent.empty()) {
        if (auto error = CheckSheetExists(state, op.parent)) {
            return *std::move(error);
        }
        return MakeError(code::k_sheetTooDeep,
                         std::format("sheet {} would sit under sheet {}", shown, ShortenText(op.parent)),
                         "one level of sheets only for now (B503): leave the parent empty (the root)");
    }
    state.design.sheets.push_back({op.name, op.parent});
    return Accepted{op, {}, {}, {}};
}

Planned PlanAddSymbol(const AddSymbol& op, const std::string& opId, PlanState& state,
                      const SymbolSource& symbolSource)
{
    return CheckAndAddSymbol(op, opId, state,
                             symbolSource); // the planner notes a refused one (refusedAddOps)
}

Planned PlanSetFields(const SetFields& op, PlanState& state)
{
    auto part = ResolvePart(state, op.symbol);
    if (auto* error = std::get_if<SchErrorInfo>(&part)) {
        return std::move(*error);
    }
    if (auto error = CheckFields(op.fields)) {
        return *std::move(error);
    }
    Part& found = state.design.parts[std::get<std::size_t>(part)];
    Part changed = found; // the marks are checked against the fields after this op, before any change
    ApplyFields(changed, op.fields);
    if (auto error = CheckShown(changed, op.shown, false)) {
        return *std::move(error);
    }
    ApplyShown(changed, op.shown);
    found = std::move(changed);
    Accepted accepted{SetFields{found.refdes, op.fields, op.shown}, {}, {}, {}};
    if (op.fields.empty() && op.shown.empty()) {
        accepted.notes.push_back(std::format("no field given: {} is as it was", found.refdes));
    }
    return accepted;
}

Planned PlanRemoveSymbol(const RemoveSymbol& op, const std::string& opId, PlanState& state)
{
    auto part = ResolvePart(state, op.symbol);
    if (auto* error = std::get_if<SchErrorInfo>(&part)) {
        return std::move(*error);
    }
    const std::size_t index = std::get<std::size_t>(part);
    const Part removed = state.design.parts[index];
    std::set<std::string> leftNets; // name order: the result's order
    for (const Pin& pin : removed.pins) {
        const PinRef ref{removed.refdes, pin.number};
        if (std::string net = RemovePinFromNet(state, ref); !net.empty()) {
            leftNets.insert(std::move(net));
        }
        state.noConnect.erase(ref);
    }
    state.design.parts.erase(state.design.parts.begin() + static_cast<std::ptrdiff_t>(index));
    // An "@<op_id>" of this part now names nothing, even if a later part gets the same reference.
    for (const auto& [addedBy, reference] : state.referenceOfOp) {
        if (reference == removed.refdes) {
            state.removedBy.try_emplace(addedBy, opId);
        }
    }
    Accepted accepted{RemoveSymbol{removed.refdes}, {}, {}, {}};
    for (const std::string& name : leftNets) {
        const Net* net = FindNetPtr(state, name);
        const std::size_t count = net == nullptr ? 0 : net->pins.size();
        if (count >= 2) {
            continue;
        }
        accepted.netsLeftShort.push_back(name);
        if (auto note = DropShortUnnamedNet(state, name)) { // a net with no name and 1 pin goes (Q99)
            accepted.notes.push_back(*std::move(note));
        } else {
            accepted.notes.push_back(count == 0 ? std::format("net {} has no pin left and is gone", name)
                                                : std::format("net {} has 1 pin left", name));
        }
    }
    return accepted;
}

} // namespace perfboard::schematic::plan_detail
