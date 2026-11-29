// The step's SHEET_FULL refusals sorted by what blocks them (M8b2-T8b, Part 1 of the task): for each refusal
// of a valid change, the kind of item its finding names beside the label (the neighbour pin's label, the
// page's edge, a part's body, a field, a power symbol, another net's room or wire), or the refusal's own case
// ("the room it had", a kept power net's longer name, no free place for a part); whether the pin was open
// before the change (B896: an open pin keeps no label box); whether the pin's lane reaches the page's edge
// before the label's room ends; and why the step's rule 5b left the label where it was. Read from the
// refusal's message and the layout before, as a caller would; test code only, no KiCad.
#pragma once

#include "perfboard/schematic/DrawnGeometry.hpp"
#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/SchematicLayout.hpp"
#include "perfboard/schematic/SchematicPage.hpp"
#include "perfboard/schematic/TidyParts.hpp"
#include "perfboard/schematic/TidyShapes.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <format>
#include <map>
#include <optional>
#include <ostream>
#include <string>
#include <string_view>
#include <tuple>
#include <utility>
#include <vector>

namespace perfboard::schematic::test_support {

// One refusal, sorted.
struct SortedRefusal
{
    std::string blocker; // what stands in the way (the classes above)
    std::string openPin; // "yes": the pin had no net before the change (B896); "no"; "-": no pin
    std::string
        pageEdge; // "yes": the pin's lane meets the page's edge before the label's room ends; "no"; "-"
    // M8b2-T8b: why rule 5b left the label (the message's "not moved: ..."): "a lane's or routed piece's",
    // "no place reached", "every place fails the checks"; "-": not a label rule 5b tried. M8b2-T8f: a lane's
    // or routed piece's label also says why rule 5e left it ("...; rule 5e: no free place aside").
    std::string notMoved;
    // M8b2-T8c: why rule 5c left the label's part's side (the message's "its part's side not drawn again:
    // ..."): "not boxed in by its own part", "a label there is not lone", "does not fit at once"; "-": not
    // tried.
    std::string sideNotRedrawn = "-";
    // "name too long for its room" for that case (rule 5b must have said why it left the label); else empty.
    std::string refusalCase;
    // M8b2-T8d (B910): for "the room it had", what changed at the pin: "signal net to power net", "power
    // net to another power net", "power net kept, pin given back", "open pin to power net", ...; else "-".
    std::string pinChange = "-";

    auto operator<=>(const SortedRefusal&) const = default;
};

namespace refusal_sort_detail {

// The text between `start` and the next `end` after it, or nullopt.
inline std::optional<std::string> Between(const std::string_view text, const std::string_view start,
                                          const std::string_view end)
{
    const std::size_t from = text.find(start);
    if (from == std::string_view::npos) {
        return std::nullopt;
    }
    const std::size_t begin = from + start.size();
    const std::size_t stop = text.find(end, begin);
    return stop == std::string_view::npos ? std::nullopt
                                          : std::optional<std::string>(text.substr(begin, stop - begin));
}

// "U1.B4" as a pin (the reference holds no dot).
inline std::optional<PinRef> PinOf(const std::string& text)
{
    const std::size_t dot = text.find('.');
    if (dot == std::string::npos) {
        return std::nullopt;
    }
    return PinRef{text.substr(0, dot), text.substr(dot + 1)};
}

// The kind of the item a box_overlap names that is not the label of `pin` ("symbol R2 unit 1", "local_label
// U1.B5 at (...)", "field R1.Value at (...)").
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): a finding's text, then a pin, named at the one call
inline std::string OtherBoxKind(const std::string& finding, const std::string& pin)
{
    const std::size_t split = finding.find(" and ");
    if (split == std::string::npos) {
        return "other";
    }
    const std::string first = finding.substr(0, split);
    const std::string second = finding.substr(split + 5);
    const auto isOurs = [&pin](const std::string& name) {
        return (name.starts_with("local_label ") || name.starts_with("global_label ")) &&
               name.find(" " + pin + " ") != std::string::npos;
    };
    const std::string other = isOurs(first) ? second : first;
    if (other.starts_with("local_label") || other.starts_with("global_label")) {
        return "the neighbour pin's label box";
    }
    if (other.starts_with("symbol ")) {
        return "a part's body";
    }
    if (other.starts_with("field ") || other.starts_with("title ")) {
        return "a field or title";
    }
    if (other.starts_with("power_symbol") || other.starts_with("pwr_flag") ||
        other.starts_with("no_connect")) {
        return "a power symbol, flag or no-connect mark";
    }
    return "other";
}

// The finding's blocker of a "name too long for its room" refusal.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): a finding's text, then a pin, named at the one call
inline std::string BlockerOf(const std::string& finding, const std::string& pin)
{
    if (finding.find("passes the page's drawing area") != std::string::npos) {
        return "the page's edge (the label passes the drawing area)";
    }
    if (finding.ends_with(" overlap")) {
        return OtherBoxKind(finding, pin);
    }
    if (finding.find("room") != std::string::npos || finding.find("label box") != std::string::npos) {
        return "another net's room or wire";
    }
    return "other";
}

// M8b2-T8d (B910): a "the room it had" refusal's own item and the kind of thing it meets, from the words
// after "the room it had: " ("its power symbol meets the field R1.Value" -> "its power symbol meets a
// field").
inline std::string RoomItHadWhy(const std::string& message)
{
    const std::size_t from = message.find("the room it had: ");
    if (from == std::string::npos) {
        return "(no why)";
    }
    std::string why = message.substr(from + std::string_view("the room it had: ").size());
    constexpr std::string_view k_meets = " meets ";
    const std::size_t meets = why.find(k_meets);
    if (meets == std::string::npos) {
        return why;
    }
    const std::string other = why.substr(meets + k_meets.size());
    std::string kind = "something else";
    for (const auto& [start, words] : std::array<std::pair<std::string_view, std::string_view>, 11>{
             {{"the Value text", "a power symbol's or flag's Value text"},
              {"the field", "a part's field"},
              {"the label", "a label"},
              {"the power symbol", "a power symbol"},
              {"the PWR_FLAG", "a PWR_FLAG"},
              {"the no-connect", "a no-connect mark"},
              {"a wire", "a wire"},
              {"a junction", "a junction"},
              {"the group title", "a group title"},
              {"the body", "a part's body"},
              {"the edge", "the page's edge"}}}) {
        if (other.starts_with(start)) {
            kind = std::string(words);
            break;
        }
    }
    if (other.starts_with("the items made again") || other.starts_with("the fields of")) {
        kind = "another item made again in this step";
    }
    return std::format("{} meets {}", why.substr(0, meets), kind);
}

// The steps from `at` to the edge of the page's drawing area, out the way the pin points.
inline std::int64_t StepsToEdge(const PointNm at, const Direction outward, const PageSize page)
{
    const PointNm min = k_pageAreaMinNm;
    const PointNm max = AreaOf(page).MaxNm();
    switch (outward) {
    case Direction::k_Left:
        return (at.xNm - min.xNm) / k_gridNm;
    case Direction::k_Right:
        return (max.xNm - at.xNm) / k_gridNm;
    case Direction::k_Up:
        return (at.yNm - min.yNm) / k_gridNm;
    case Direction::k_Down:
        return (max.yNm - at.yNm) / k_gridNm;
    }
    return 0;
}

// Where pin `pin` ends on the page of `layout` and the way it points out of its part's body; nullopt when the
// pin is not drawn there.
struct PinOut
{
    PointNm atNm;
    Direction outward = Direction::k_Left;
    std::string sheet;
};
inline std::optional<PinOut> PinOutOf(const SchematicLayout& layout, const Design& design,
                                      const SymbolTexts& texts, const PinRef& pin)
{
    for (const DrawnItem& item : layout.items) {
        if (item.kind != DrawnKind::k_Symbol || item.owner != pin.refdes) {
            continue;
        }
        const std::optional<ScoredBoxNm> found = LayoutBoxOf(item, design, texts);
        if (!found.has_value()) {
            continue;
        }
        const ScoredBoxNm& body = *found;
        for (const DrawnPinEnd& end : LayoutPinEnds(item, design, texts)) {
            if (end.number != pin.pin) {
                continue;
            }
            // The way out is toward the box's nearest edge (the box holds the pins with a margin, A3: a pin
            // end need not lie on its edge). Ties: left, right, up, down.
            const PointNm at = end.endNm;
            const std::array<std::pair<std::int64_t, Direction>, 4> edges{
                std::pair{at.xNm - body.minNm.xNm, Direction::k_Left},
                std::pair{body.maxNm.xNm - at.xNm, Direction::k_Right},
                std::pair{at.yNm - body.minNm.yNm, Direction::k_Up},
                std::pair{body.maxNm.yNm - at.yNm, Direction::k_Down}};
            const auto* const nearest = std::ranges::min_element(
                edges, {}, [](const std::pair<std::int64_t, Direction>& edge) { return edge.first; });
            return PinOut{at, nearest->second, item.sheet};
        }
    }
    return std::nullopt;
}

// "yes" when the pin's lane meets the page's edge before a label of `net` (its kind after the change) and its
// stub end; "-" when the pin is not found on the page.
inline std::string PageEdgeOf(const SchematicLayout& before, const Design& design, const SymbolTexts& texts,
                              const PinRef& pin, const std::string& net, const bool isGlobal)
{
    const std::optional<PinOut> out = PinOutOf(before, design, texts, pin);
    if (!out.has_value()) {
        return "-";
    }
    const std::int64_t needs = k_stubSteps + tidy_detail::LabelSteps(isGlobal, net) + 1;
    return StepsToEdge(out->atNm, out->outward, PageOfSheet(before, out->sheet)) < needs ? "yes" : "no";
}

// M8b2-T8d (B910): what changed at `pin` between the two designs' facts, in words.
inline std::string PinChangeOf(const tidy_detail::NetFacts& before, const tidy_detail::NetFacts& after,
                               const PinRef& pin)
{
    const auto kindOf = [&pin](const tidy_detail::NetFacts& facts) -> std::string {
        if (facts.noConnects.contains(pin)) {
            return "no-connect";
        }
        const auto net = facts.netOf.find(pin);
        if (net == facts.netOf.end()) {
            return "open pin";
        }
        return facts.powerNets.contains(net->second) ? "power net" : "signal net";
    };
    const std::string was = kindOf(before);
    const std::string now = kindOf(after);
    const auto netBefore = before.netOf.find(pin);
    const auto netAfter = after.netOf.find(pin);
    const bool isSameNet = netBefore != before.netOf.end() && netAfter != after.netOf.end() &&
                           netBefore->second == netAfter->second;
    if (was == "power net" && now == "power net") {
        return isSameNet ? "power net kept (its pins changed)" : "power net to another power net";
    }
    return std::format("{} to {}", was, now);
}

// Why rule 5b left a refusal's label (the message's "not moved: ..."), and for a lane's or routed piece's
// label why rule 5e left it too (M8b2-T8f); "-" when rule 5b did not try it.
inline std::string NotMovedOf(const std::string& message)
{
    std::string notMoved = "-";
    if (message.find("not moved: its wire joins it to other pins") != std::string::npos) {
        notMoved = "a lane's or routed piece's";
    } else if (message.find("not moved: the wiring search reaches no free place") != std::string::npos) {
        notMoved = "no place reached";
    } else if (message.find("not moved: each place the wiring search reached for it fails") !=
               std::string::npos) {
        notMoved = "every place fails the checks";
    } else if (message.find("not moved: each place the wiring search reached for it has its wire cross") !=
               std::string::npos) {
        notMoved = "every place's wire crosses a box";
    }
    // M8b2-T8f: why rule 5e left a lane's or routed piece's label (the message's "not teed off its wire:
    // ...").
    if (message.find("not teed off its wire: no point") != std::string::npos) {
        notMoved += "; rule 5e: no free place aside";
    } else if (message.find("not teed off its wire: each free place") != std::string::npos) {
        notMoved += "; rule 5e: every tee fails the checks";
    } else if (message.find("not teed off its wire: it does not stand") != std::string::npos) {
        notMoved += "; rule 5e: not at its pin's end";
    }
    return notMoved;
}

} // namespace refusal_sort_detail

// One SHEET_FULL refusal sorted (`before` the layout, `designBefore` the design the layout drew, `after` the
// plan's design after, `texts` the symbol texts after).
inline SortedRefusal SortRefusal(const std::string& message, const SchematicLayout& before,
                                 const Design& designBefore, const Design& after, const SymbolTexts& texts)
{
    using namespace refusal_sort_detail; // NOLINT(google-build-using-namespace): this header's own helpers
    SortedRefusal sorted{"other", "-", "-", "-", "-", {}, "-"};
    sorted.notMoved = NotMovedOf(message);
    if (message.find("side not drawn again: what boxes it in is not") != std::string::npos) {
        sorted.sideNotRedrawn = "not boxed in by its own part";
    } else if (message.find("there is not a lone one and stands in the way") != std::string::npos) {
        sorted.sideNotRedrawn = "a label there is not lone";
    } else if (message.find("do not fit the way a fresh layout would draw them either") !=
               std::string::npos) {
        sorted.sideNotRedrawn = "does not fit at once";
    }
    std::optional<std::string> pinText;
    if (message.find("the room it had") != std::string::npos) {
        // M8b2-T8d (B910): which of its items does not fit, and the kind of thing it meets.
        sorted.blocker = std::format("the room it had: {}", RoomItHadWhy(message));
        pinText = Between(message, "pin ", " on the page");
    } else if (message.starts_with("the power symbol of net")) {
        sorted.blocker = "a kept power net's longer name (its Value)";
    } else if (message.find("has no free place") != std::string::npos ||
               message.find(" is full: ") != std::string::npos) {
        sorted.blocker = "no free place for a part";
    } else if (message.find("name too long for its room") != std::string::npos) {
        sorted.refusalCase = "name too long for its room";
        pinText = Between(message, " at pin ", " on the page");
        const std::optional<std::string> finding = Between(message, "lane past it is taken (", "): the");
        sorted.blocker = finding.has_value() ? BlockerOf(*finding, pinText.value_or("")) : "other";
    }
    const std::optional<PinRef> pin = pinText.has_value() ? PinOf(*pinText) : std::nullopt;
    if (!pin.has_value()) {
        return sorted;
    }
    const tidy_detail::NetFacts factsBefore = tidy_detail::FactsOfDesign(designBefore);
    const tidy_detail::NetFacts factsAfter = tidy_detail::FactsOfDesign(after);
    sorted.openPin = factsBefore.netOf.contains(*pin) ? "no" : "yes";
    if (sorted.blocker.starts_with("the room it had")) {
        sorted.pinChange = PinChangeOf(factsBefore, factsAfter, *pin);
    }
    const auto net = factsAfter.netOf.find(*pin);
    if (net != factsAfter.netOf.end() && !factsAfter.powerNets.contains(net->second)) {
        sorted.pageEdge = PageEdgeOf(before, after, texts, *pin, net->second,
                                     factsAfter.crossSheetNets.contains(net->second));
    }
    return sorted;
}

// B913 (M8b2-T8c): the labels of `after` that `before` does not have, at a part's pin, whose text runs back
// toward the part (against the way the pin points out), as rule 5b's step 3 could put them.
inline std::uint64_t NewLabelsTowardTheirPart(const SchematicLayout& before, const SchematicLayout& after,
                                              const Design& design, const SymbolTexts& texts)
{
    std::uint64_t count = 0;
    for (const DrawnItem& item : after.items) {
        const bool isNewLabel =
            (item.kind == DrawnKind::k_LocalLabel || item.kind == DrawnKind::k_GlobalLabel) &&
            !item.owner.empty() && std::ranges::find(before.items, item) == before.items.end();
        const std::optional<refusal_sort_detail::PinOut> out =
            isNewLabel ? refusal_sort_detail::PinOutOf(after, design, texts, PinRef{item.owner, item.pin})
                       : std::nullopt;
        count += out.has_value() && item.direction == tidy_detail::Opposite(out->outward) ? 1U : 0U;
    }
    return count;
}

// What the sort got wrong in `table`, one line each (none when it is right): a refusal it could not sort (its
// blocker "other": a message or finding the sort does not know), or a "name too long for its room" refusal
// whose message does not say why rule 5b left the label (every such label is tried by rule 5b).
inline std::vector<std::string> SortProblems(const std::map<SortedRefusal, std::uint64_t>& table)
{
    std::vector<std::string> problems;
    for (const auto& [sorted, count] : table) {
        if (sorted.blocker == "other") {
            problems.push_back(std::format(R"({} refusal(s) not sorted: the blocker is "other")", count));
        }
        if (!sorted.refusalCase.empty() && sorted.notMoved == "-") {
            problems.push_back(std::format(R"({} "{}" refusal(s) with no "not moved:" reason ({}))", count,
                                           sorted.refusalCase, sorted.blocker));
        }
    }
    return problems;
}

// The table of one run: each sort's count, then the sum.
inline void PrintRefusalTable(std::ostream& out, const std::string& run,
                              const std::map<SortedRefusal, std::uint64_t>& table)
{
    std::uint64_t sum = 0;
    out << std::format(
        "M8b2-T8b refusals sorted, {}:\n| what blocks it | pin open before (B896) | lane meets "
        "the page's edge | rule 5b left it | rule 5c left it | the pin's change (B910) | count "
        "|\n|---|---|---|---|---|---|---|\n",
        run);
    for (const auto& [sorted, count] : table) {
        out << std::format("| {} | {} | {} | {} | {} | {} | {} |\n", sorted.blocker, sorted.openPin,
                           sorted.pageEdge, sorted.notMoved, sorted.sideNotRedrawn, sorted.pinChange, count);
        sum += count;
    }
    out << std::format("| all | | | | | | {} |\n", sum);
}

} // namespace perfboard::schematic::test_support
