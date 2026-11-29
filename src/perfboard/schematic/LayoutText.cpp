// The layout's text form (M8b-T6): ToLayoutText and ReadLayoutText. See SchematicLayout.hpp for its grammar.

#include "perfboard/schematic/LayoutTextWords.hpp"
#include "perfboard/schematic/SchematicLayout.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <format>
#include <optional>
#include <set>
#include <utility>

namespace perfboard::schematic {

namespace {

using layout_text_detail::Quote;
using layout_text_detail::ReadNumbers;
using layout_text_detail::SplitWords;
using layout_text_detail::ToInteger;

// Version 2 when every page is A3 (the form before pages, byte for byte); version 3 with page records.
constexpr std::string_view k_headerA3 = "perfboard-schematic-layout 2";
constexpr std::string_view k_headerWithPages = "perfboard-schematic-layout 3";

std::optional<DrawnKind> ParseKind(const std::string_view text) noexcept
{
    for (const DrawnKind kind :
         {DrawnKind::k_Symbol, DrawnKind::k_SheetSymbol, DrawnKind::k_Wire, DrawnKind::k_GlobalLabel,
          DrawnKind::k_PowerSymbol, DrawnKind::k_PwrFlag, DrawnKind::k_NoConnect, DrawnKind::k_LocalLabel,
          DrawnKind::k_Junction, DrawnKind::k_Field, DrawnKind::k_Title}) {
        if (ToString(kind) == text) {
            return kind;
        }
    }
    return std::nullopt;
}

std::string TurnText(const SymbolTurn& turn)
{
    return std::format("{} {}", turn.quarterTurns, turn.isMirrored ? 1 : 0);
}

// A turn from its two words (quarter turns 0 to 3, mirrored 0 or 1); nullopt for anything else.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): two words of one record, in the record's order.
std::optional<SymbolTurn> ReadTurn(const std::string_view quarterTurns, const std::string_view mirrored)
{
    const std::optional<std::int32_t> turns = ToInteger<std::int32_t>(quarterTurns);
    if (!turns || *turns < 0 || *turns > 3 || (mirrored != "0" && mirrored != "1")) {
        return std::nullopt;
    }
    return SymbolTurn{*turns, mirrored == "1"};
}

// One "item" line's words (after "item") into an item, or a reason.
std::variant<DrawnItem, std::string> ReadItem(const std::vector<std::string>& words)
{
    constexpr std::size_t k_itemWords = 15;
    if (words.size() != k_itemWords) {
        return std::format("an item has {} words, not {}", words.size(), k_itemWords);
    }
    DrawnItem item;
    const std::optional<DrawnKind> kind = ParseKind(words[1]);
    if (!kind) {
        return std::format(R"(an unknown item kind "{}")", words[1]);
    }
    item.kind = *kind;
    item.sheet = words[2];
    item.owner = words[3];
    item.pin = words[4];
    const std::optional<std::int32_t> unit = ToInteger<std::int32_t>(words[5]);
    item.text = words[6];
    item.reference = words[7];
    const auto points = ReadNumbers<4>(words, 8);
    const std::optional<Direction> direction = ParseDirection(words[12]);
    const std::optional<SymbolTurn> turn = ReadTurn(words[13], words[14]);
    if (!unit || !points) {
        return std::string("an item's unit and positions must be integers");
    }
    if (!direction) {
        return std::format(R"(an unknown direction "{}")", words[12]);
    }
    if (!turn) {
        return std::string("an item's turn must be 0 to 3 quarter turns and 0 or 1 for a mirror");
    }
    item.unit = *unit;
    item.aNm = PointNm{(*points)[0], (*points)[1]};
    item.bNm = PointNm{(*points)[2], (*points)[3]};
    item.direction = *direction;
    item.turn = *turn;
    return item;
}

// The number of a name made of `prefix` and digits ("#PWR07" -> 7); nullopt for any other form.
std::optional<std::int32_t> NumberAfter(const std::string_view name, const std::string_view prefix) noexcept
{
    if (!name.starts_with(prefix) || name.size() == prefix.size()) {
        return std::nullopt;
    }
    return ToInteger<std::int32_t>(name.substr(prefix.size()));
}

// A name the counter `next` should have given already: its number at or above `next`.
std::optional<std::string> CheckCounted(const std::string_view name, const std::string_view prefix,
                                        const std::int32_t next, const std::string_view counter)
{
    const std::optional<std::int32_t> number = NumberAfter(name, prefix);
    if (number && *number >= next) {
        return std::format(R"("{}" is at or above {} {})", name, counter, next);
    }
    return std::nullopt;
}

// Lines 2 and 3: the two counters, each once, in this order.
std::optional<std::string> ReadCounter(const std::vector<std::string>& words, const std::int32_t lineNumber,
                                       SchematicLayout& layout)
{
    constexpr std::array<std::string_view, 2> k_counters = {"next_power", "next_flag"};
    const std::string_view expected = k_counters.at(static_cast<std::size_t>(lineNumber - 2));
    if (words.front() != expected) {
        return std::format("{} must be here (lines 2 and 3 are next_power, next_flag, once each)", expected);
    }
    const std::optional<std::int32_t> number =
        words.size() == 2 ? ToInteger<std::int32_t>(words[1]) : std::nullopt;
    if (!number || *number < 1) {
        return std::format("{} needs one whole number of 1 or more", expected);
    }
    std::array<std::int32_t*, 2> counters = {&layout.nextPowerNumber, &layout.nextFlagNumber};
    *counters.at(static_cast<std::size_t>(lineNumber - 2)) = *number;
    return std::nullopt;
}

// Where a record kind comes in the written order.
constexpr std::array<std::string_view, 4> k_recordOrder = {"page", "part", "sheet", "item"};

// A "page" record: a sheet and KiCad's name of a page bigger than A3 (version 3 only).
std::optional<std::string> ReadPage(const std::vector<std::string>& words, const bool isVersion3,
                                    SchematicLayout& layout)
{
    if (!isVersion3) {
        return std::format("a page record needs version 3 (line 1 \"{}\")", k_headerWithPages);
    }
    const std::optional<PageSize> page = words.size() == 3 ? PageSizeNamed(words[2]) : std::nullopt;
    if (!page || *page == k_firstPage) {
        return std::string(
            "page needs a sheet and a page bigger than A3: A2 or A1 (a sheet with no page record "
            "is on A3)");
    }
    layout.pages.push_back(SheetPage{words[1], *page});
    return std::nullopt;
}

// Reads one record and adds it; the caller checks the order.
std::optional<std::string> ReadRecord(const std::vector<std::string>& words, const bool isVersion3,
                                      SchematicLayout& layout)
{
    const std::string& head = words.front();
    if (head == "page") {
        return ReadPage(words, isVersion3, layout);
    }
    if (head == "part") {
        constexpr std::size_t k_partWords = 7;
        const auto origin = words.size() == k_partWords ? ReadNumbers<2>(words, 3) : std::nullopt;
        const std::optional<SymbolTurn> turn =
            words.size() == k_partWords ? ReadTurn(words[5], words[6]) : std::nullopt;
        if (!origin || !turn) {
            return std::string(
                "part needs a reference, a sheet, an origin (two integers) and a turn (0 to 3, "
                "and 0 or 1)");
        }
        layout.parts.push_back(PartPlacement{words[1], words[2], {(*origin)[0], (*origin)[1]}, *turn});
        return std::nullopt;
    }
    if (head == "sheet") {
        constexpr std::size_t k_sheetWords = 6;
        const auto box = words.size() == k_sheetWords ? ReadNumbers<4>(words, 2) : std::nullopt;
        if (!box) {
            return std::string("sheet needs a name and four integers");
        }
        layout.sheets.push_back(SheetPlacement{words[1], {(*box)[0], (*box)[1]}, {(*box)[2], (*box)[3]}});
        return std::nullopt;
    }
    auto item = ReadItem(words);
    if (auto* problem = std::get_if<std::string>(&item)) {
        return std::move(*problem);
    }
    layout.items.push_back(std::get<DrawnItem>(std::move(item)));
    const DrawnItem& read = layout.items.back();
    if (read.kind == DrawnKind::k_PowerSymbol) {
        return CheckCounted(read.reference, "#PWR", layout.nextPowerNumber, "next_power");
    }
    if (read.kind == DrawnKind::k_PwrFlag) {
        return CheckCounted(read.reference, "#FLG", layout.nextFlagNumber, "next_flag");
    }
    return std::nullopt;
}

// True when the last two entries of `list` are in strictly increasing order by `key` (or there is one).
template <typename TList, typename TKey> bool IsLastInOrder(const TList& list, TKey key)
{
    return list.size() < 2 || key(list[list.size() - 2]) < key(list.back());
}

// One record after the counters: read, then checked against the written order.
std::optional<std::string> ReadOrdered(const std::vector<std::string>& words, const bool isVersion3,
                                       std::size_t& rank, SchematicLayout& layout)
{
    const auto* const found = std::ranges::find(k_recordOrder, words.front());
    if (found == k_recordOrder.end()) {
        return std::format(R"(an unknown record "{}")", words.front());
    }
    const auto newRank = static_cast<std::size_t>(found - k_recordOrder.begin());
    if (newRank < rank && newRank == 0) {
        return std::format("a page after a {} (page records come first, then part, sheet, item)",
                           k_recordOrder.at(rank));
    }
    if (newRank < rank) {
        return std::format("a {} after a {} (the order is part, sheet, item)", *found,
                           k_recordOrder.at(rank));
    }
    rank = newRank;
    if (auto problem = ReadRecord(words, isVersion3, layout)) {
        return problem;
    }
    const bool isInOrder =
        IsLastInOrder(layout.pages, [](const SheetPage& page) { return page.sheet; }) &&
        IsLastInOrder(layout.parts, [](const PartPlacement& part) { return part.refdes; }) &&
        IsLastInOrder(layout.sheets, [](const SheetPlacement& sheet) { return sheet.name; }) &&
        IsLastInOrder(layout.items, [](const DrawnItem& item) { return item.Key(); });
    if (!isInOrder) {
        return std::format("a {} repeated or out of its order (each list is sorted by its name or key)",
                           *found);
    }
    return std::nullopt;
}

} // namespace

std::string ToLayoutText(const SchematicLayout& layout)
{
    std::string text = std::string(layout.pages.empty() ? k_headerA3 : k_headerWithPages) + "\n";
    text += std::format("next_power {}\nnext_flag {}\n", layout.nextPowerNumber, layout.nextFlagNumber);
    for (const SheetPage& page : layout.pages) {
        text += std::format("page {} {}\n", Quote(page.sheet), ToString(page.page));
    }
    for (const PartPlacement& part : layout.parts) {
        text += std::format("part {} {} {} {} {}\n", Quote(part.refdes), Quote(part.sheet), part.originNm.xNm,
                            part.originNm.yNm, TurnText(part.turn));
    }
    for (const SheetPlacement& placed : layout.sheets) {
        text += std::format("sheet {} {} {} {} {}\n", Quote(placed.name), placed.minNm.xNm, placed.minNm.yNm,
                            placed.maxNm.xNm, placed.maxNm.yNm);
    }
    for (const DrawnItem& item : layout.items) {
        text += std::format("item {} {} {} {} {} {} {} {} {} {} {} {} {}\n", ToString(item.kind),
                            Quote(item.sheet), Quote(item.owner), Quote(item.pin), item.unit,
                            Quote(item.text), Quote(item.reference), item.aNm.xNm, item.aNm.yNm, item.bNm.xNm,
                            item.bNm.yNm, ToString(item.direction), TurnText(item.turn));
    }
    return text;
}

namespace {

// A power symbol's or flag's reference used twice; `seen` keeps those read so far.
std::optional<std::string> CheckUnique(const SchematicLayout& layout, const std::string_view head,
                                       std::set<std::string>& seen)
{
    if (head != "item" || layout.items.back().reference.empty()) {
        return std::nullopt;
    }
    const std::string& name = layout.items.back().reference;
    if (!seen.insert(name).second) {
        return std::format(R"("{}" is given twice)", name);
    }
    return std::nullopt;
}

// The first line where `text` differs from `written` (the writer's own form of what was read).
std::int32_t FirstDifferentLine(const std::string_view text, const std::string_view written) noexcept
{
    std::int32_t line = 1;
    for (std::size_t at = 0; at < text.size() && at < written.size() && text[at] == written[at]; ++at) {
        line += text[at] == '\n' ? 1 : 0;
    }
    return line;
}

} // namespace

std::variant<SchematicLayout, std::string> ReadLayoutText(const std::string_view text)
{
    std::set<std::string> seen;
    constexpr std::int32_t k_lastCounterLine = 3;
    SchematicLayout layout;
    bool isVersion3 = false;
    std::size_t rank = 0;
    std::size_t at = 0;
    std::int32_t lineNumber = 0;
    while (at < text.size()) {
        const std::size_t end = text.find('\n', at);
        if (end == std::string_view::npos) {
            return std::format("line {}: the text must end with a newline", lineNumber + 1);
        }
        const std::string_view line = text.substr(at, end - at);
        at = end + 1;
        ++lineNumber;
        if (lineNumber == 1) {
            if (line != k_headerA3 && line != k_headerWithPages) {
                return std::format(R"(line 1: not "{}")", k_headerA3); // (nor version 3: SchematicLayout.hpp)
            }
            isVersion3 = line == k_headerWithPages;
            continue;
        }
        auto words = SplitWords(line);
        if (auto* problem = std::get_if<std::string>(&words)) {
            return std::format("line {}: {}", lineNumber, *problem);
        }
        const auto& list = std::get<std::vector<std::string>>(words);
        if (list.empty()) {
            return std::format("line {}: an empty line", lineNumber);
        }
        auto problem = lineNumber <= k_lastCounterLine ? ReadCounter(list, lineNumber, layout)
                                                       : ReadOrdered(list, isVersion3, rank, layout);
        if (!problem && lineNumber > k_lastCounterLine) {
            problem = CheckUnique(layout, list.front(), seen);
        }
        if (problem) {
            return std::format("line {}: {}", lineNumber, *problem);
        }
    }
    if (lineNumber == 0) {
        return std::format(R"(the text is empty: it must start "{}")", k_headerA3);
    }
    if (lineNumber < k_lastCounterLine) {
        return std::format("line {}: the text ends before next_power and next_flag", lineNumber + 1);
    }
    if (isVersion3 && layout.pages.empty()) {
        return std::format(R"(line 1: version 3 has no page record; a layout on A3 only is "{}")",
                           k_headerA3);
    }
    // Only the writer's own form reads, so a read and a write never change a byte (no "\x41" for "A", no
    // "007").
    const std::string written = ToLayoutText(layout);
    if (written != text) {
        return std::format("line {}: not in the written form (escape only what must be, numbers with no "
                           "leading zero or plus sign)",
                           FirstDifferentLine(text, written));
    }
    return layout;
}

} // namespace perfboard::schematic
