// The step-by-step drawing's changed nets drawn again on one page (M8b2-T7, T2.11 T7 rules 5 and 6): their
// lanes, their labelled form, the name too long for its room, then the wiring and W6. See TidyStep.hpp.

#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/SchematicRelayout.hpp"
#include "perfboard/schematic/TidyLayout.hpp"
#include "perfboard/schematic/TidyStep.hpp"
#include "perfboard/schematic/TidyWiring.hpp"
#include "perfboard/schematic/WiringChecks.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <format>
#include <functional>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::schematic::tidy_detail {

namespace {

// How many of the checks' findings an INTERNAL refusal names.
constexpr std::size_t k_findingsNamed = 5;

// The pins whose room the change made larger over a tee drawn before it (GrownRooms), on the page with
// `items`; asked only when one of `findings` is a tee in a room (B929 item 2), else empty.
using GrownRoomsOf = std::function<std::set<std::string>(const std::vector<WiringFinding>& findings,
                                                         const std::vector<DrawnItem>& items)>;

// What rules 5b to 5e did for one label, for the refusal's words.
struct RoomRules
{
    LabelRoom room;
    SideRoom side;
    TeeRoom tee;
};

// T2.11 rule 5, "a label that outgrew its room": SHEET_FULL naming the net and the pin the finding is about,
// why rule 5b did not move it, why rule 5c did not draw its part's side again, and why rule 5e did not tee it
// off its wire (each when that rule tried it).
SchErrorInfo NameTooLong(const SheetInputs& inputs, const FindingLabel& label, const WiringFinding& finding,
                         const RoomRules& rules)
{
    const std::string pin = label.pin.empty() ? std::string("its pins") : "pin " + label.pin;
    const auto why = rules.room.notMoved.find(label);
    const auto sideWhy = rules.side.notRedrawn.find(label);
    const auto teeWhy = rules.tee.notTeed.find(label);
    return SchErrorInfo{
        std::string(draw_error_code::k_sheetFull),
        std::format(R"(the label of net "{}" at {} on the page of sheet "{}" does not fit its room )"
                    "and the lane past it is taken ({}): the \"name too long for its room\" case{}{}{}",
                    label.net, pin, inputs.sheet, finding.text,
                    why == rules.room.notMoved.end() ? std::string()
                                                     : "; not moved: " + std::string(ToText(why->second)),
                    sideWhy == rules.side.notRedrawn.end()
                        ? std::string()
                        : "; its part's side not drawn again: " + SideRefusalText(sideWhy->second),
                    teeWhy == rules.tee.notTeed.end()
                        ? std::string()
                        : "; not teed off its wire: " + std::string(ToText(teeWhy->second))),
        "a shorter name, or leave this change out. " + RelayoutNote(inputs.sheet)};
}

SchErrorInfo Internal(const std::vector<WiringFinding>& findings)
{
    std::string named;
    for (std::size_t index = 0; index < std::min(findings.size(), k_findingsNamed); ++index) {
        named += std::format("{}{}: {}", index == 0 ? "" : "; ", findings[index].kind, findings[index].text);
    }
    return SchErrorInfo{
        std::string(draw_error_code::k_internal),
        std::format("the step-by-step drawing broke its own rules ({} findings): {}", findings.size(), named),
        "this is the engine's fault: report it with the transaction"};
}

// A label of a net drawn again whose box passes the page's drawing area (H2's area holds a label's box too:
// A11.3 keeps every block's box inside it), as a finding naming its net.
void AddLabelsOutsideTheArea(const std::vector<DrawnItem>& items, const NetChanges& changes,
                             const PageSize size, std::vector<WiringFinding>& findings)
{
    const Box area{k_pageAreaMinNm, AreaOf(size).MaxNm()};
    for (const DrawnItem& item : items) {
        const bool isLabel = item.kind == DrawnKind::k_LocalLabel || item.kind == DrawnKind::k_GlobalLabel;
        if (!isLabel || !changes.redrawn.contains(item.text)) {
            continue;
        }
        const Box box =
            LabelBoxNm(item.kind == DrawnKind::k_GlobalLabel, item.text, item.aNm, item.direction);
        if (box.minNm.xNm < area.minNm.xNm || box.minNm.yNm < area.minNm.yNm ||
            box.maxNm.xNm > area.maxNm.xNm || box.maxNm.yNm > area.maxNm.yNm) {
            findings.push_back(WiringFinding{
                "box_overlap",
                std::format("the label of {}.{} passes the page's drawing area", item.owner, item.pin),
                {item.text},
                {FindingLabel{item.text, PinRef{item.owner, item.pin}.ToText()}}});
        }
    }
}

// The changed nets whose label or room a finding is about (OutgrownLabel; T2.11 rule 5: any changed net's
// label may have outgrown its room: a longer name, a net that now crosses sheets, an open pin joined to a net
// whose name is longer than its room holds).
std::set<std::string> OutgrownNets(const std::vector<WiringFinding>& findings, const NetChanges& changes)
{
    std::set<std::string> nets;
    for (const WiringFinding& finding : findings) {
        for (const FindingLabel& label : finding.labels) {
            if (changes.redrawn.contains(label.net)) {
                nets.insert(label.net);
            }
        }
    }
    return nets;
}

// T2.11 rule 5, "the label is then tried at another pin of its piece (W5)": each label of a changed net that
// W5 chose as the carrier of a routed group (WiredPage::carriersOf) and that a finding is about, its pin
// added to the net's pins tried (NetPieces::notCarriers). True when a pin was added: the page is wired again,
// and W5 takes the group's next pin. It ends: each round adds a pin, and a net has only so many. Narrowed
// (B901 item 4): a lone piece's label (no carrier: W5 never moves it) and a finding only of rooms that meet,
// or of a tee in a room (M8b2-T8e; a room stays where its pin is, whichever pin carries the label), add no
// pin, so they cost no wasted routing of the page.
bool AddTriedCarriers(const std::vector<WiringFinding>& findings, const WiredPage& wired,
                      const NetChanges& changes, std::map<std::string, std::set<PinRef>>& tried)
{
    bool isAdded = false;
    for (const WiringFinding& finding : findings) {
        if (finding.kind == "rooms_meet" || finding.kind == "tee_in_room") {
            continue;
        }
        for (const FindingLabel& label : finding.labels) {
            const auto carriers = wired.carriersOf.find(label.net);
            if (!changes.redrawn.contains(label.net) || carriers == wired.carriersOf.end()) {
                continue;
            }
            for (const PinRef& carrier : carriers->second) {
                if (carrier.ToText() == label.pin) {
                    isAdded = tried[label.net].insert(carrier).second || isAdded;
                }
            }
        }
    }
    return isAdded;
}

// The page wired (WirePage), then wired again while a finding names a routed group's carrier of a changed net
// (AddTriedCarriers: T2.11 rule 5's "tried at another pin of its piece"), then W6 (PutBackFaultyNets).
// `check` is CheckLayoutPage's; `checkWithArea` adds the labels past the page's drawing area.
// NOLINTBEGIN(bugprone-easily-swappable-parameters): the two checks, named at the one call
WiredPage WireTryingCarriers(const SheetInputs& inputs, const PageDrawing& drawing, const PageSize size,
                             const PagePieces& changed, const std::vector<DrawnItem>& labelled,
                             const PageCheck& check, const PageCheck& checkWithArea,
                             const NetChanges& changes)
// NOLINTEND(bugprone-easily-swappable-parameters)
{
    std::map<std::string, std::set<PinRef>> tried;
    WiredPage wired = WirePage(inputs, drawing, size, changed, labelled, tried);
    while (AddTriedCarriers(checkWithArea(wired.items), wired, changes, tried)) {
        wired = WirePage(inputs, drawing, size, changed, labelled, tried);
    }
    PutBackFaultyNets(wired, check);
    return wired;
}

// The page's drawing: the old parts, the new ones, every lane drawn again, the new blocks' and remade items.
PageDrawing DrawingOf(const LivePage& page, const NewParts& placed)
{
    PageDrawing drawing;
    drawing.parts = page.oldParts;
    drawing.parts.insert(drawing.parts.end(), placed.parts.begin(), placed.parts.end());
    drawing.lanes = placed.lanes;
    drawing.items = placed.items;
    drawing.items.insert(drawing.items.end(), page.remade.begin(), page.remade.end());
    return drawing;
}

// A page's rooms and junctions (PageRooms) in `layout`.
PageRooms PageRoomsOf(const SchematicLayout& layout, const Design& design, const SymbolTexts& texts,
                      const std::string& sheet)
{
    PageRooms page;
    page.rooms = RoomsOf(layout, design, texts, sheet);
    for (const DrawnItem& item : layout.items) {
        if (item.kind == DrawnKind::k_Junction && item.sheet == sheet) {
            page.junctions.emplace(item.text, item.aNm);
        }
    }
    return page;
}

// The pins of `inputs.sheet` whose room grew with `items` over a tee drawn before the change (GrownRooms),
// worked out only when one of `findings` is a tee in a room (B929 item 2); else none.
std::set<std::string> GrownRoomsOfPage(const SheetInputs& inputs, const StepInputs& step, const PageSize size,
                                       const std::vector<WiringFinding>& findings,
                                       const std::vector<DrawnItem>& items)
{
    const bool hasTee = std::ranges::any_of(
        findings, [](const WiringFinding& finding) { return finding.kind == "tee_in_room"; });
    if (!hasTee) {
        return {};
    }
    SchematicLayout layout;
    layout.items = items;
    SetPageOfSheet(layout, inputs.sheet, size);
    return GrownRooms(PageRoomsOf(*step.before, *step.designBefore, *step.textsBefore, inputs.sheet),
                      PageRoomsOf(layout, *inputs.design, *step.texts, inputs.sheet), step.newParts);
}

// The labels rule 5e may tee off its wire (T2.11 rule 5e, M8b2-T8f): those rule 5b left as a lane's or routed
// piece's (k_NotLone) that a finding still names, but for a tee in a room that did not grow over it (our own
// fault, B929 item 2, or one the step drew), sorted by net and then pin (LabelRoom::notMoved's order). Rule
// 5b names only changed nets' labels.
std::vector<FindingLabel> LabelsToTee(const std::vector<WiringFinding>& findings, const LabelRoom& room,
                                      const std::set<std::string>& grownRooms)
{
    std::vector<FindingLabel> labels;
    for (const auto& [label, why] : room.notMoved) {
        const bool isNamed = std::ranges::any_of(findings, [&](const WiringFinding& finding) {
            const bool isOurTee = finding.kind == "tee_in_room" && !grownRooms.contains(label.pin);
            return std::ranges::find(finding.labels, label) != finding.labels.end() && !isOurTee;
        });
        if (why == LabelNotMoved::k_NotLone && isNamed) {
            labels.push_back(label);
        }
    }
    return labels;
}

// The page's items once the checks find nothing, after T2.11 rule 5b (a lone label that still does not fit is
// drawn again by the wiring search, MakeRoomForLabels), rule 5c (a label boxed in by its part's other pins'
// rooms gets room by that side's labels drawn again at once, RedrawPartSides) and rule 5e (a lane's or routed
// piece's label is teed off its own wire, TeeOffWires); `note` says what 5c and 5e did. Else the refusal:
// INTERNAL when a finding is no changed net's label or room (T2.5 rule 9: our own fault, whatever else is
// found; a tee in a room that kept its size too, `grownRooms`), else SHEET_FULL for the name too long for its
// room, saying why rules 5b, 5c and 5e left it.
// NOLINTBEGIN(bugprone-easily-swappable-parameters): the page's facts, each named at the one call
std::variant<std::vector<DrawnItem>, SchErrorInfo>
PageOrRefusal(const SheetInputs& inputs, const NetChanges& changes, const PageDrawing& drawing,
              const PageSize size, const PageCheck& checkWithArea, const GrownRoomsOf& grownRoomsOf,
              WiredPage& wired, SheetLayoutNote& note)
// NOLINTEND(bugprone-easily-swappable-parameters)
{
    std::vector<WiringFinding> findings = checkWithArea(wired.items);
    RoomRules rules;
    if (!findings.empty()) {
        rules.room = MakeRoomForLabels(drawing, size, changes, checkWithArea, wired.items);
        findings = rules.room.moved > 0 ? checkWithArea(wired.items) : findings;
    }
    if (!findings.empty()) {
        rules.side = RedrawPartSides(drawing, rules.room, checkWithArea, wired.items);
        findings = rules.side.redrawn.empty() ? findings : checkWithArea(wired.items);
    }
    if (!findings.empty()) {
        const std::vector<FindingLabel> toTee =
            LabelsToTee(findings, rules.room, grownRoomsOf(findings, wired.items));
        if (!toTee.empty()) {
            rules.tee = TeeOffWires(drawing, size, toTee, checkWithArea, wired.items);
            findings = rules.tee.teed.empty() ? findings : checkWithArea(wired.items);
        }
    }
    if (findings.empty()) {
        note.wiring = std::move(wired.note);
        for (LabelsRedrawn& redrawn : rules.side.redrawn) {
            redrawn.sheet = inputs.sheet;
            note.labelsRedrawn.push_back(std::move(redrawn));
        }
        for (LabelTeed& teed : rules.tee.teed) {
            teed.sheet = inputs.sheet;
            note.labelsTeed.push_back(std::move(teed));
        }
        return std::move(wired.items);
    }
    const std::set<std::string> grownRooms = grownRoomsOf(findings, wired.items);
    const auto isOurs = [&](const WiringFinding& finding) {
        return !OutgrownLabel(finding, changes, grownRooms).has_value();
    };
    const std::optional<FindingLabel> outgrown = OutgrownLabel(findings.front(), changes, grownRooms);
    if (!outgrown.has_value() || std::ranges::any_of(findings, isOurs)) {
        return Internal(findings);
    }
    return NameTooLong(inputs, *outgrown, findings.front(), rules);
}

} // namespace

std::optional<FindingLabel> OutgrownLabel(const WiringFinding& finding, const NetChanges& changes,
                                          const std::set<std::string>& grownRooms)
{
    if (finding.kind == "tee_in_room" &&
        std::ranges::none_of(finding.labels, [&grownRooms](const FindingLabel& room) {
            return grownRooms.contains(room.pin);
        })) {
        return std::nullopt; // the room kept its size: the tee is our own
    }
    const auto found = std::ranges::find_if(finding.labels, [&changes](const FindingLabel& label) {
        return changes.redrawn.contains(label.net);
    });
    return found == finding.labels.end() ? std::nullopt : std::optional<FindingLabel>(*found);
}

// NOLINTBEGIN(bugprone-easily-swappable-parameters): the page before and after, named at every call
std::set<std::string> GrownRooms(const PageRooms& before, const PageRooms& after,
                                 const std::set<std::string>& newParts)
// NOLINTEND(bugprone-easily-swappable-parameters)
{
    std::set<std::string> grown;
    for (const auto& [pin, room] : after.rooms) {
        const auto was = before.rooms.find(pin);
        const std::size_t sizeBefore = was == before.rooms.end() ? 0 : was->second.lanePointsNm.size();
        const bool isNewPart = newParts.contains(pin.substr(0, pin.find('.')));
        std::size_t tees = 0;
        bool isEachOld = true;
        for (const PointNm point : room.lanePointsNm) {
            if (after.junctions.contains({room.net, point})) {
                ++tees;
                isEachOld = isEachOld && before.junctions.contains({room.net, point});
            }
        }
        if (!isNewPart && room.lanePointsNm.size() > sizeBefore && tees > 0 && isEachOld) {
            grown.insert(pin);
        }
    }
    return grown;
}

std::variant<std::vector<DrawnItem>, SchErrorInfo> DrawStepPage(const SheetInputs& inputs,
                                                                const StepInputs& step, const LivePage& page,
                                                                const NewParts& placed, SheetLayoutNote& note)
{
    const PageDrawing drawing = DrawingOf(page, placed);
    auto pieces = PiecesOfPage(inputs, drawing);
    if (auto* refusal = std::get_if<SchErrorInfo>(&pieces)) {
        return std::move(*refusal);
    }
    PagePieces changed;
    for (auto& [net, netPieces] : std::get<PagePieces>(pieces)) {
        if (step.changes->redrawn.contains(net)) {
            changed.emplace(net, std::move(netPieces));
        }
    }
    std::vector<DrawnItem> labelled = page.kept;
    std::ranges::move(FinishItems(inputs, drawing, changed), std::back_inserter(labelled));
    for (DrawnItem& item : labelled) {
        item.sheet = inputs.sheet; // a new part's items are drawn with no page yet
    }
    const auto check = [&](const std::vector<DrawnItem>& items) {
        SchematicLayout layout;
        layout.items = items;
        SetPageOfSheet(layout, inputs.sheet, page.size);
        return CheckLayoutPage(layout, *inputs.design, *step.texts, inputs.sheet);
    };
    // T2.11 rule 5's order (the lead's reading of 2026-11-28, B901 item 1): the lanes and the labelled form,
    // the router, then W5's labels. A label that outgrew its room is first moved out along the lane past its
    // room; the wiring may then join its piece to one whose label fits (W5: one label a piece), and a joined
    // piece's label that does not fit is tried at its other pins (WireTryingCarriers) before W6 puts its net
    // back.
    const std::vector<WiringFinding> labelledFindings = check(labelled);
    if (const std::set<std::string> outgrown = OutgrownNets(labelledFindings, *step.changes);
        !outgrown.empty()) {
        std::vector<DrawnItem> movedOut = labelled;
        if (MoveLabelsOut(drawing, movedOut, outgrown) && check(movedOut).size() < labelledFindings.size()) {
            labelled = std::move(movedOut);
        }
    }
    const auto checkWithArea = [&](const std::vector<DrawnItem>& items) {
        std::vector<WiringFinding> found = check(items);
        AddLabelsOutsideTheArea(items, *step.changes, page.size, found);
        return found;
    };
    WiredPage wired = WireTryingCarriers(inputs, drawing, page.size, changed, labelled, check, checkWithArea,
                                         *step.changes);
    const GrownRoomsOf grownRoomsOf = [&](const std::vector<WiringFinding>& findings,
                                          const std::vector<DrawnItem>& items) {
        return GrownRoomsOfPage(inputs, step, page.size, findings, items);
    };
    return PageOrRefusal(inputs, *step.changes, drawing, page.size, checkWithArea, grownRoomsOf, wired, note);
}

} // namespace perfboard::schematic::tidy_detail
