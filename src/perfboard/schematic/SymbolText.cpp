#include "perfboard/schematic/SymbolText.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/schematic/PinType.hpp"
#include "perfboard/schematic/SExpression.hpp"

#include <charconv>
#include <cstdint>
#include <format>
#include <optional>
#include <utility>

namespace perfboard::schematic {

namespace {

using Reading = std::variant<SymbolInfo, std::string>;

// The highest unit number read (KiCad has no such limit; a symbol with more units than this is not one a
// person draws, and the number must fit an int32).
constexpr std::int64_t k_maxUnit = 10'000;

bool IsWord(const SNode& node) noexcept
{
    return node.kind == SNode::Kind::k_Atom || node.kind == SNode::Kind::k_String;
}

// The text of a list's item `index` when it is a word (atom or string); nullopt otherwise.
std::optional<std::string> WordAt(const SNode& list, const std::size_t index)
{
    if (index >= list.children.size() || !IsWord(list.children[index])) {
        return std::nullopt;
    }
    return list.children[index].text;
}

// "12" -> 12; nullopt for anything that is not a plain decimal number.
std::optional<std::int64_t> ToNumber(const std::string_view text) noexcept
{
    std::int64_t value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (text.empty() || error != std::errc() || end != text.data() + text.size()) {
        return std::nullopt;
    }
    return value;
}

struct UnitAndStyle
{
    std::int64_t unit = 0;
    std::int64_t bodyStyle = 0;
};

// The unit and body style from what follows "<item>_" in a sub-symbol's name, "<unit>_<body style>" (KiCad:
// two numbers joined by "_"); nullopt when it is not that.
std::optional<UnitAndStyle> UnitAndStyleOf(const std::string_view suffix) noexcept
{
    const std::size_t split = suffix.find('_');
    if (split == std::string_view::npos) {
        return std::nullopt;
    }
    const std::optional<std::int64_t> unit = ToNumber(suffix.substr(0, split));
    const std::optional<std::int64_t> style = ToNumber(suffix.substr(split + 1));
    if (!unit || !style) {
        return std::nullopt;
    }
    return UnitAndStyle{*unit, *style};
}

// The way a wire leaves a pin whose (at ...) angle is `angle`: against the pin's body. KiCad's angle names
// the way the body runs from the connection end (parser.cpp:2107-2114 and sch_pin.cpp:920-927: 0 is
// PIN_RIGHT, the body to the right; 90 PIN_UP, the body up the page).
std::optional<Direction> OutwardOf(const std::string_view angle) noexcept
{
    if (angle == "0") {
        return Direction::k_Left;
    }
    if (angle == "90") {
        return Direction::k_Down;
    }
    if (angle == "180") {
        return Direction::k_Right;
    }
    if (angle == "270") {
        return Direction::k_Up;
    }
    return std::nullopt;
}

// A pin's (at x y angle) into `end`: x as written, y turned over (the library's y is up).
std::optional<std::string> ReadPinAt(const SNode& at, PinEnd& end)
{
    const std::optional<std::int64_t> xNm = ParseMmAsNm(WordAt(at, 1).value_or(""));
    const std::optional<std::int64_t> yNm = ParseMmAsNm(WordAt(at, 2).value_or(""));
    if (!xNm || !yNm) {
        return std::format("line {}: a pin's (at x y angle) is not two numbers in plain decimal mm", at.line);
    }
    const std::string angle = WordAt(at, 3).value_or("0");
    const std::optional<Direction> outward = OutwardOf(angle);
    if (!outward) {
        return std::format(R"(line {}: a pin's angle is "{}", not 0, 90, 180 or 270)", at.line, angle);
    }
    end.endNm = PointNm{*xNm, -*yNm};
    end.outward = *outward;
    return std::nullopt;
}

struct ReadPinResult
{
    Pin pin;
    PinEnd end;
};

// One (pin <type> <shape> (at x y angle) (length L) ... (name "G" ...) (number "7" ...)).
std::variant<ReadPinResult, std::string> ReadPin(const SNode& node, const std::int32_t unit)
{
    const std::optional<std::string> typeWord = WordAt(node, 1);
    if (!typeWord) {
        return std::format("line {}: a pin has no electrical type", node.line);
    }
    Pin pin;
    // KiCad also reads "unconnected" as no_connect (parseSymbolPin).
    const core::Result<PinType> type = ParsePinType(*typeWord == "unconnected" ? "no_connect" : *typeWord);
    if (!type.IsOk()) {
        return std::format(R"(line {}: a pin has the unknown electrical type "{}")", node.line, *typeWord);
    }
    pin.type = type.GetValueConst();
    PinEnd end;
    end.unit = unit;
    bool hasNumber = false;
    for (const SNode& child : node.children) {
        const std::string_view head = child.GetHead();
        if (child.kind == SNode::Kind::k_Atom && child.text == "hide") {
            end.isHidden = true;
        } else if (head == "hide") {
            end.isHidden = WordAt(child, 1).value_or("yes") != "no";
        } else if (head == "name") {
            pin.name = WordAt(child, 1).value_or("");
        } else if (head == "number") {
            pin.number = WordAt(child, 1).value_or("");
            hasNumber = true;
        } else if (head == "at") {
            if (auto problem = ReadPinAt(child, end)) {
                return *std::move(problem);
            }
        } else if (head == "length") {
            const std::optional<std::int64_t> lengthNm = ParseMmAsNm(WordAt(child, 1).value_or(""));
            if (!lengthNm) {
                return std::format("line {}: a pin's (length) is not a number in plain decimal mm",
                                   child.line);
            }
            end.lengthNm = *lengthNm;
        }
    }
    if (!hasNumber || pin.number.empty()) {
        return std::format("line {}: a pin has no number", node.line);
    }
    end.number = pin.number;
    return ReadPinResult{std::move(pin), std::move(end)};
}

// Reads the pins and the shapes' boxes of one list (the symbol itself, or one of its sub-symbols, of `unit`)
// into `info`.
std::optional<std::string> ReadPins(const SNode& list, const std::int32_t unit, SymbolInfo& info)
{
    if (auto problem = ReadShapeBoxes(list, unit, info.shapeBoxes)) {
        return problem;
    }
    for (const SNode& child : list.children) {
        if (child.GetHead() != "pin") {
            continue;
        }
        auto read = ReadPin(child, unit);
        if (auto* problem = std::get_if<std::string>(&read)) {
            return std::move(*problem);
        }
        auto& [pin, end] = std::get<ReadPinResult>(read);
        info.pins.push_back(std::move(pin));
        info.pinEnds.push_back(std::move(end));
    }
    return std::nullopt;
}

// A property's (hide yes) (KiCad 9: right under the property), or one inside its (effects ...), with the bare
// `hide` of older files (KiCad's parser.cpp reads all three).
bool IsHiddenProperty(const SNode& node)
{
    for (const SNode& child : node.children) {
        const std::string_view head = child.GetHead();
        if (head == "hide") {
            return WordAt(child, 1).value_or("yes") != "no";
        }
        if (head == "effects") {
            for (const SNode& effect : child.children) {
                if (effect.kind == SNode::Kind::k_Atom && effect.text == "hide") {
                    return true;
                }
                if (effect.GetHead() == "hide") {
                    return WordAt(effect, 1).value_or("yes") != "no";
                }
            }
        }
    }
    return false;
}

void ReadProperty(const SNode& node, SymbolInfo& info)
{
    const std::string name = WordAt(node, 1).value_or("");
    const std::string value = WordAt(node, 2).value_or("");
    if (name == "Value") {
        info.value = value;
        info.isValueHidden = IsHiddenProperty(node);
    } else if (name == "Footprint") {
        info.footprint = value;
    } else if (name == "Datasheet") {
        info.datasheet = value;
    } else if (name == "Description") {
        info.description = value;
    }
}

// The symbol's own items: (power), (extends), properties, sub-symbols and pins.
std::optional<std::string> ReadItems(const SNode& root, SymbolInfo& info)
{
    const std::size_t colon = info.name.find(':');
    const std::string itemName = (colon == std::string::npos) ? info.name : info.name.substr(colon + 1);
    for (const SNode& child : root.children) {
        const std::string_view head = child.GetHead();
        if (head == "power") {
            info.isPower = true;
        } else if (head == "extends") {
            return std::format(
                "the symbol extends \"{}\": send the full symbol, as a schematic's lib_symbols "
                "holds it",
                WordAt(child, 1).value_or(""));
        } else if (head == "property") {
            ReadProperty(child, info);
        } else if (head == "symbol") {
            // KiCad: the sub-symbol's name must start with the symbol's item name and "_".
            const std::string subName = WordAt(child, 1).value_or("");
            const std::string prefix = itemName + "_";
            const std::optional<UnitAndStyle> numbers =
                subName.starts_with(prefix) ? UnitAndStyleOf(std::string_view(subName).substr(prefix.size()))
                                            : std::nullopt;
            if (!numbers || numbers->unit < 0 || numbers->unit > k_maxUnit) {
                return std::format(R"(the sub-symbol "{}" is not named "{}<unit>_<body style>")", subName,
                                   prefix);
            }
            // The first body style, and what all styles share.
            if (numbers->bodyStyle == 0 || numbers->bodyStyle == 1) {
                if (auto problem = ReadPins(child, static_cast<std::int32_t>(numbers->unit), info)) {
                    return problem;
                }
            }
        }
    }
    return ReadPins(root, 1, info); // pins right under the symbol: unit 1, body style 1
}

} // namespace

PointNm PinEnd::RootNm() const noexcept
{
    return Step(endNm, outward, -lengthNm);
}

std::variant<SymbolInfo, std::string> ReadSymbolText(const std::string_view text)
{
    SNode root;
    try {
        root = ParseSExpression(text);
    } catch (const core::EngineException& error) {
        return std::format("the text is not an s-expression: {}", error.what());
    }
    if (root.GetHead() != "symbol") {
        return std::string("the text is not one KiCad (symbol \"name\" ...)");
    }
    const std::optional<std::string> name = WordAt(root, 1);
    if (!name || name->empty()) {
        return std::string("the symbol has no name: (symbol \"lib:name\" ...)");
    }
    SymbolInfo info;
    info.name = *name;
    if (auto problem = ReadItems(root, info)) {
        return *std::move(problem);
    }
    return info;
}

} // namespace perfboard::schematic
