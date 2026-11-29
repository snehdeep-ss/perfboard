// The step-by-step drawing draws a part's side's labels again (M8b2-T8c; T2.11 rule 5c, the lead's rule of
// 2026-11-28): a changed net's label boxed in at its pin by the rooms of its part's other pins, which rule 5b
// found no place for, gets room by the at-once rule for a part's labels (A5's stagger and rooms) on that
// side, with the side's other lone labels drawn again by the same rule. See TidyStep.hpp. Also the sentence
// the answer gives for it (LabelsRedrawnNote, SchematicDrawing.hpp).

#include "perfboard/core/Contracts.hpp"
#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/TidyShapes.hpp"
#include "perfboard/schematic/TidyStep.hpp"
#include "perfboard/schematic/TidyStepRoom.hpp"
#include "perfboard/schematic/WireTree.hpp"

#include <algorithm>
#include <format>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace perfboard::schematic::tidy_detail {

namespace {

bool IsLabel(const DrawnItem& item)
{
    return item.kind == DrawnKind::k_LocalLabel || item.kind == DrawnKind::k_GlobalLabel;
}

bool Names(const WiringFinding& finding, const FindingLabel& label)
{
    return std::ranges::find(finding.labels, label) != finding.labels.end();
}

// Whether `other` names a neighbour pin of `pin` on `part`: another pin of the same unit on the same side
// (pointing out the same way), looked up by its number on the part.
bool IsNeighbourPin(const PartDrawing& part, const PinPlace& pin, const FindingLabel& other)
{
    const std::string prefix = part.refdes + ".";
    if (!other.pin.starts_with(prefix)) {
        return false;
    }
    const PinPlace* place = LeaderOf(part, other.pin.substr(prefix.size()));
    return place != nullptr && place->pin != pin.pin && place->unit == pin.unit &&
           place->outward == pin.outward;
}

// Whether a finding names `label` together with a label or room of a neighbour pin of its pin `pin` on its
// part `part` (the same unit and side, B918 item 1): the label is boxed in by its own part's neighbours.
bool IsBoxedByItsPart(const std::vector<WiringFinding>& findings, const FindingLabel& label,
                      const PartDrawing& part, const PinPlace& pin)
{
    return std::ranges::any_of(findings, [&](const WiringFinding& finding) {
        return Names(finding, label) && std::ranges::any_of(finding.labels, [&](const FindingLabel& other) {
                   return other != label && IsNeighbourPin(part, pin, other);
               });
    });
}

// The labels at one side of a part: the lone ones (drawn again by rule 5c), and every other pin of the side
// whose net stands there in another form (a lane's label, a routed piece, a wire that goes on): these stay.
struct SidePins
{
    std::vector<LoneLabel> lone;
    std::vector<FindingLabel> notLone;
};

SidePins PinsOfSide(const PageDrawing& drawing, const PartDrawing& part, const PinPlace& pin,
                    const std::vector<DrawnItem>& items)
{
    SidePins side;
    for (const PinPlace& other : part.pins) {
        if (other.unit != pin.unit || other.outward != pin.outward || other.kind != PinKind::k_Room ||
            other.net.empty()) {
            continue;
        }
        const FindingLabel named{other.net, other.pin.ToText()};
        const bool hasLabel = std::ranges::any_of(items, [&](const DrawnItem& item) {
            return IsLabel(item) && item.owner == part.refdes && item.pin == other.pin.pin &&
                   item.text == other.net;
        });
        const bool hasWire = std::ranges::any_of(items, [&](const DrawnItem& item) {
            return item.kind == DrawnKind::k_Wire && item.text == other.net &&
                   (item.aNm == other.atNm || item.bNm == other.atNm);
        });
        const std::optional<LoneLabel> lone = hasLabel ? FindLoneLabel(drawing, items, named) : std::nullopt;
        const bool isLoneSeen =
            lone.has_value() &&
            std::ranges::any_of(side.lone, [&](const LoneLabel& seen) { return seen.label == lone->label; });
        if (lone.has_value() && !isLoneSeen) {
            side.lone.push_back(*lone);
        } else if (!lone.has_value() && (hasLabel || hasWire) &&
                   std::ranges::find(side.notLone, named) == side.notLone.end()) {
            side.notLone.push_back(named);
        }
    }
    return side;
}

// The page's items with the side's lone labels drawn again: each label at its pin's A5 place (labelSteps out
// along its lane, its text running outward) on a straight stub from the pin's end, in KiCad's form. A label
// already there keeps its items byte for byte. Into `redrawn`: the pins of other nets whose label now stands
// elsewhere (the changed net's own pin is left out: its label is drawn again anyway), and how many lone
// labels the rule drew.
std::vector<DrawnItem> WithSideRedrawn(const std::vector<DrawnItem>& items,
                                       const std::vector<LoneLabel>& lone, LabelsRedrawn& redrawn)
{
    std::set<std::size_t> skip;
    std::vector<DrawnItem> added;
    for (const LoneLabel& label : lone) {
        const PinPlace& pin = *label.pin;
        const PointNm at = Step(pin.atNm, pin.outward, pin.labelSteps * k_gridNm);
        ++redrawn.lone;
        DrawnItem moved = items[label.label];
        if (moved.aNm == at && moved.direction == pin.outward) {
            continue;
        }
        if (moved.text != redrawn.net) {
            redrawn.pins.push_back(pin.pin.pin);
        }
        skip.insert(label.label);
        skip.insert(label.stub);
        const NetWires stub = CanonicalWires(
            {{pin.atNm, at}}, {ExitPin{std::format("{}:{}", pin.pin.refdes, pin.unit), pin.atNm}});
        for (const WireNm& wire : stub.wires) {
            added.push_back(WireItem(moved.sheet, moved.text, wire.aNm, wire.bNm));
        }
        moved.aNm = at;
        moved.direction = pin.outward;
        added.push_back(std::move(moved));
    }
    std::vector<DrawnItem> drawn;
    for (std::size_t index = 0; index < items.size(); ++index) {
        if (!skip.contains(index)) {
            drawn.push_back(items[index]);
        }
    }
    std::ranges::move(added, std::back_inserter(drawn));
    std::ranges::sort(redrawn.pins);
    return drawn;
}

// Why the side's drawing was not kept: a label of the side that is not a lone one and that a finding names
// (after the side was drawn again, or before, beside the label), else the side does not fit.
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the findings before and after, named at the one call
SideRefusal WhyNot(const SidePins& side, const std::vector<WiringFinding>& before,
                   const std::vector<WiringFinding>& after, const FindingLabel& label)
{
    for (const FindingLabel& notLone : side.notLone) {
        const bool isNamedAfter =
            std::ranges::any_of(after, [&](const auto& found) { return Names(found, notLone); });
        const bool isBeside = std::ranges::any_of(
            before, [&](const auto& found) { return Names(found, notLone) && Names(found, label); });
        if (isNamedAfter || isBeside) {
            return SideRefusal{SideNotRedrawn::k_NotLoneInTheWay, notLone};
        }
    }
    return SideRefusal{SideNotRedrawn::k_DoesNotFit, {}};
}

} // namespace

std::string SideRefusalText(const SideRefusal& refusal)
{
    switch (refusal.why) {
    case SideNotRedrawn::k_NotBoxedByItsPart:
        return "what boxes it in is not the labels of its own part's other pins";
    case SideNotRedrawn::k_NotLoneInTheWay:
        return std::format(R"(the label of net "{}" at pin {} there is not a lone one and stands in the way)",
                           refusal.inTheWay.net, refusal.inTheWay.pin);
    case SideNotRedrawn::k_DoesNotFit:
        return "the side's labels do not fit the way a fresh layout would draw them either";
    }
    return "?";
}

SideRoom RedrawPartSides(const PageDrawing& drawing, const LabelRoom& room, const PageCheck& check,
                         std::vector<DrawnItem>& items)
{
    SideRoom result;
    // Each side tried once a step: its refusal, or nullopt when it was drawn again.
    std::map<std::tuple<std::string, std::int32_t, Direction>, std::optional<SideRefusal>> triedSides;
    for (const auto& [label, notMoved] : room.notMoved) {
        const std::optional<LoneLabel> lone =
            notMoved == LabelNotMoved::k_NotLone ? std::nullopt : FindLoneLabel(drawing, items, label);
        if (!lone.has_value()) {
            continue; // a lane's or routed piece's label (rule 5b's k_NotLone), or drawn again by a side
                      // before
        }
        const std::string& refdes = items[lone->label].owner;
        const auto key = std::make_tuple(refdes, lone->pin->unit, lone->pin->outward);
        const auto tried = triedSides.find(key);
        const std::optional<SideRefusal> triedWhy = tried == triedSides.end() ? std::nullopt : tried->second;
        if (triedWhy.has_value()) {
            result.notRedrawn.emplace(label, *triedWhy);
            continue; // its side was tried and refused: no check needed
        }
        const std::vector<WiringFinding> findings = check(items);
        if (std::ranges::none_of(findings,
                                 [&label](const WiringFinding& found) { return Names(found, label); })) {
            continue; // no longer named
        }
        if (tried != triedSides.end()) {
            result.notRedrawn.emplace(label, SideRefusal{SideNotRedrawn::k_DoesNotFit, {}});
            continue; // its side was drawn again, and it is still named
        }
        const auto part = std::ranges::find(drawing.parts, refdes, &PartDrawing::refdes);
        PB_ASSERT_ALWAYS(part != drawing.parts.end(),
                         "RedrawPartSides: a lone label's part is not on its page");
        if (!IsBoxedByItsPart(findings, label, *part, *lone->pin)) {
            result.notRedrawn.emplace(label, SideRefusal{SideNotRedrawn::k_NotBoxedByItsPart, {}});
            continue;
        }
        const SidePins side = PinsOfSide(drawing, *part, *lone->pin, items);
        LabelsRedrawn redrawn{{}, refdes, lone->pin->unit, lone->pin->outward, label.net, {}, 0};
        std::vector<DrawnItem> drawn = WithSideRedrawn(items, side.lone, redrawn);
        const std::vector<WiringFinding> found = check(drawn);
        if (IsBetter(findings, found, label)) {
            items = std::move(drawn);
            triedSides.emplace(key, std::nullopt);
            result.redrawn.push_back(std::move(redrawn));
            continue;
        }
        const SideRefusal why = WhyNot(side, findings, found, label);
        triedSides.emplace(key, why);
        result.notRedrawn.emplace(label, why);
    }
    return result;
}

} // namespace perfboard::schematic::tidy_detail

namespace perfboard::schematic {

namespace {

// "U1.3, U1.4" for pins 3 and 4 of U1.
std::string PinList(const std::string& refdes, const std::vector<std::string>& pins)
{
    std::string list;
    for (const std::string& pin : pins) {
        list += std::format("{}{}.{}", list.empty() ? "" : ", ", refdes, pin);
    }
    return list;
}

} // namespace

std::string LabelsRedrawnNote(const LabelsRedrawn& redrawn)
{
    std::string side = "left";
    switch (redrawn.side) {
    case Direction::k_Left:
        break;
    case Direction::k_Right:
        side = "right";
        break;
    case Direction::k_Up:
        side = "top";
        break;
    case Direction::k_Down:
        side = "bottom";
        break;
    }
    const std::string page = redrawn.sheet.empty() ? std::string("the root page") : "sheet " + redrawn.sheet;
    return std::format(
        R"(to make room for the label of net "{}", the labels at the {} side of {}{} on {} )"
        "were drawn again the way a fresh layout would draw them: {} label(s) of other nets moved with "
        "their stubs ({}); no part, nothing at another part and no routed wire moved",
        redrawn.net, side, redrawn.refdes,
        redrawn.unit > 1 ? std::format(" (unit {})", redrawn.unit) : std::string(), page, redrawn.pins.size(),
        PinList(redrawn.refdes, redrawn.pins));
}

} // namespace perfboard::schematic
