// How far the step's room rules move what they place (M8b2-T8e, BACKLOG B923 item 5): a count of refusals can
// fall while the drawing gets worse, so each accepted step's new labels and power symbols at an old part's
// pin that do not stand at their plain place are measured: the length of their own wire from the pin in grid
// steps, how far they stand from the pin (grid steps along x plus along y), and whether they read back toward
// their part. Four kinds: a label of a part's side rule 5c drew again (a moved one its answer names, or the
// changed net's own there), another label not at its plain place (rule 5b, and rule 5's older move out along
// the lane, which looks the same), a power symbol not at its plain place (rule 5d), and since M8b2-T8f a
// label teed off its own lane or wire (rule 5e, its answer names it). A plain place: where an
// item of the same kind of that pin stood before, or one of A5's two places (on the pin's end, or at the end
// of one straight stub of k_stubSteps out of the pin). Shown, not judged: no ceilings yet. Test code only,
// no KiCad.
#pragma once

#include "RefusalSortSupport.hpp"
#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"
#include "perfboard/schematic/SchematicLayout.hpp"
#include "perfboard/schematic/TidyShapes.hpp"
#include "perfboard/schematic/WireTree.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <format>
#include <optional>
#include <ostream>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace perfboard::schematic::test_support {

// The moves of one kind: per item its wire's length and its distance from the pin (grid steps), and how many
// read back toward their part.
struct MoveCounts
{
    std::vector<std::int64_t> wireSteps;
    std::vector<std::int64_t> pinSteps;
    std::uint64_t towardPart = 0;
};
struct MovedItems
{
    MoveCounts rule5b; // labels not at their plain place, not drawn again by rule 5c
    MoveCounts rule5c; // labels a part's side drew again
    MoveCounts rule5d; // power symbols not at their plain place
    MoveCounts rule5e; // labels teed off their own lane or wire (M8b2-T8f)
};

namespace move_detail {

// The length in grid steps of the wires of `net` on `sheet` that lead from `ends.aNm` to `ends.bNm` one after
// another (the item's own stub, maybe bent, or a lane to a tee and the stub off it); nullopt when they do not
// lead there. Every branch is followed (B929, M8b2-T8f: a lane goes on past a tee), each wire once; a net's
// wires on a page are a tree, so the way found is the only one.
inline std::optional<std::int64_t> WireStepsBetween(const SchematicLayout& layout, const std::string& sheet,
                                                    const std::string& net, const WireNm& ends)
{
    std::vector<std::size_t> wires;
    for (std::size_t index = 0; index < layout.items.size(); ++index) {
        const DrawnItem& wire = layout.items[index];
        if (wire.kind == DrawnKind::k_Wire && wire.sheet == sheet && wire.text == net) {
            wires.push_back(index);
        }
    }
    struct Reached
    {
        PointNm at;
        std::int64_t lengthNm = 0;
    };
    std::vector<Reached> open{{ends.aNm, 0}};
    std::set<std::size_t> used;
    while (!open.empty()) {
        const Reached reached = open.back();
        open.pop_back();
        if (reached.at == ends.bNm) {
            return reached.lengthNm / k_gridNm;
        }
        for (const std::size_t index : wires) {
            const DrawnItem& wire = layout.items[index];
            if ((wire.aNm == reached.at || wire.bNm == reached.at) && used.insert(index).second) {
                const std::int64_t stepNm =
                    std::abs(wire.bNm.xNm - wire.aNm.xNm) + std::abs(wire.bNm.yNm - wire.aNm.yNm);
                open.push_back({wire.aNm == reached.at ? wire.bNm : wire.aNm, reached.lengthNm + stepNm});
            }
        }
    }
    return std::nullopt;
}

// One item counted: its wire's length, its distance from its pin (`span`: the pin's end, then the item's
// point), whether it reads back toward its part.
inline void Count(MoveCounts& counts, const std::int64_t wireSteps, const WireNm& span,
                  const bool isTowardPart)
{
    counts.wireSteps.push_back(wireSteps);
    counts.pinSteps.push_back(
        (std::abs(span.bNm.xNm - span.aNm.xNm) + std::abs(span.bNm.yNm - span.aNm.yNm)) / k_gridNm);
    counts.towardPart += isTowardPart ? 1U : 0U;
}

// The value at `percent` of the sorted counts (100: the largest); 0 for none.
inline std::int64_t At(std::vector<std::int64_t> counts, const std::size_t percent)
{
    std::ranges::sort(counts);
    return counts.empty() ? 0 : counts[std::min(counts.size() - 1, (counts.size() * percent) / 100)];
}

// Rule 5c's labels of one step: the moved ones its answer names, by (sheet, pin), and the changed net's own
// at that side, by (sheet, net, part).
struct SideLabels
{
    std::set<std::pair<std::string, std::string>> pins;
    std::set<std::tuple<std::string, std::string, std::string>> nets;

    [[nodiscard]] bool HoldsLabel(const DrawnItem& item) const
    {
        return pins.contains({item.sheet, PinRef{item.owner, item.pin}.ToText()}) ||
               nets.contains({item.sheet, item.text, item.owner});
    }
};
inline SideLabels SideLabelsOf(const std::vector<LabelsRedrawn>& redrawn)
{
    SideLabels labels;
    for (const LabelsRedrawn& side : redrawn) {
        for (const std::string& pin : side.pins) {
            labels.pins.emplace(side.sheet, PinRef{side.refdes, pin}.ToText());
        }
        labels.nets.emplace(side.sheet, side.net, side.refdes);
    }
    return labels;
}

// Whether `item`, `steps` of wire from its pin (`out`), stands at a plain place: where an item of the same
// kind of that pin stood in `before`, or at one of A5's two places (on the pin's end, or at the end of a
// straight stub of k_stubSteps).
inline bool IsPlainPlace(const SchematicLayout& before, const DrawnItem& item,
                         const refusal_sort_detail::PinOut& out, const std::int64_t steps)
{
    const bool wasThere = std::ranges::any_of(before.items, [&item](const DrawnItem& old) {
        return old.kind == item.kind && old.owner == item.owner && old.pin == item.pin && old.aNm == item.aNm;
    });
    return wasThere || (steps == 0 && item.aNm == out.atNm) ||
           (steps == k_stubSteps && item.aNm == Step(out.atNm, out.outward, k_stubSteps * k_gridNm));
}

} // namespace move_detail

// One accepted step's moved items counted into `moved`: the new labels and power symbols of `after` (not in
// `before` byte for byte) at the pin of a part drawn before. `redrawn` and `teed`: the step's answer of rule
// 5c and of rule 5e (M8b2-T8f: a label teed off its wire stands at the end of its stub, its wire from the pin
// the lane to the tee and the stub). NOLINTNEXTLINE(readability-function-cognitive-complexity): one pass, a
// kind per branch
inline void CountMoves(const SchematicLayout& before, const SchematicLayout& after, const Design& design,
                       const SymbolTexts& texts, const std::vector<LabelsRedrawn>& redrawn,
                       const std::vector<LabelTeed>& teed, MovedItems& moved)
{
    const move_detail::SideLabels side = move_detail::SideLabelsOf(redrawn);
    std::set<std::pair<std::string, std::string>> teedPins;
    for (const LabelTeed& label : teed) {
        teedPins.emplace(label.sheet, label.pin);
    }
    for (const DrawnItem& item : after.items) {
        const bool isLabel = item.kind == DrawnKind::k_LocalLabel || item.kind == DrawnKind::k_GlobalLabel;
        const bool isOld = std::ranges::any_of(
            before.parts, [&item](const PartPlacement& part) { return part.refdes == item.owner; });
        if ((!isLabel && item.kind != DrawnKind::k_PowerSymbol) || item.owner.empty() || !isOld ||
            std::ranges::find(before.items, item) != before.items.end()) {
            continue;
        }
        const std::optional<refusal_sort_detail::PinOut> out =
            refusal_sort_detail::PinOutOf(after, design, texts, PinRef{item.owner, item.pin});
        if (!out.has_value()) {
            continue;
        }
        const refusal_sort_detail::PinOut& pin = *out;
        const std::optional<std::int64_t> steps =
            move_detail::WireStepsBetween(after, item.sheet, item.text, {pin.atNm, item.aNm});
        if (!steps.has_value()) {
            continue; // not a pin's own stub (a lane's or routed piece's label)
        }
        const std::int64_t wireSteps = *steps;
        const bool isBack = item.direction == tidy_detail::Opposite(pin.outward);
        if (isLabel && teedPins.contains({item.sheet, PinRef{item.owner, item.pin}.ToText()})) {
            move_detail::Count(moved.rule5e, wireSteps, {pin.atNm, item.aNm}, isBack);
        } else if (isLabel && side.HoldsLabel(item)) {
            move_detail::Count(moved.rule5c, wireSteps, {pin.atNm, item.aNm}, isBack);
        } else if (!move_detail::IsPlainPlace(before, item, pin, wireSteps)) {
            move_detail::Count(isLabel ? moved.rule5b : moved.rule5d, wireSteps, {pin.atNm, item.aNm},
                               isBack);
        }
    }
}

// The table of one run, a row a kind.
inline void PrintMoves(std::ostream& out, const std::string& run, const MovedItems& moved)
{
    out << std::format(
        "M8b2-T8e moved items, {}:\n| kind | items | wire steps median / p90 / max | steps from "
        "the pin median / p90 / max | read back toward their part |\n|---|---|---|---|---|\n",
        run);
    const auto row = [&out](const std::string& kind, const MoveCounts& counts) {
        using move_detail::At;
        out << std::format("| {} | {} | {} / {} / {} | {} / {} / {} | {} |\n", kind, counts.wireSteps.size(),
                           At(counts.wireSteps, 50), At(counts.wireSteps, 90), At(counts.wireSteps, 100),
                           At(counts.pinSteps, 50), At(counts.pinSteps, 90), At(counts.pinSteps, 100),
                           counts.towardPart);
    };
    row("rule 5b label (and the move out along the lane)", moved.rule5b);
    row("rule 5c label (its side drawn again)", moved.rule5c);
    row("rule 5d power symbol", moved.rule5d);
    row("rule 5e label (teed off its wire)", moved.rule5e);
}

} // namespace perfboard::schematic::test_support
