// The step-by-step drawing tees a label off its own lane (M8b2-T8f; T2.11 rule 5e, the lead's rule of
// 2026-11-28; BACKLOG B911): a changed net's label at its pin's end on its own lane or wire (a lane's attach
// pin, or W5's carrier of a routed piece) that does not fit there, and that rules 5b and 5c could not help,
// is carried by a short new stub of its own net that tees off that wire past its part's body, one or more
// rows aside, with a junction. See TidyStep.hpp. Also the sentence the answer gives for it (LabelTeedNote,
// SchematicDrawing.hpp).

#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/TidyShapes.hpp"
#include "perfboard/schematic/TidyStep.hpp"
#include "perfboard/schematic/TidyStepRoom.hpp"
#include "perfboard/schematic/TidyUnit.hpp"
#include "perfboard/schematic/WireTree.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <iterator>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace perfboard::schematic::tidy_detail {

namespace {

bool IsLabel(const DrawnItem& item)
{
    return item.kind == DrawnKind::k_LocalLabel || item.kind == DrawnKind::k_GlobalLabel;
}

// The net a candidate's points and boxes get on the canvas: no item's, so it touches nothing, not even an
// item of its own net (but the wire teed off, which its canvas leaves out).
std::string CandidateNet(const std::string& net)
{
    return "#teed:" + net;
}

// The label a finding names (`named`), standing at its pin's end: its place in the items, its pin, and that
// pin's unit's body box.
struct LabelAtPin
{
    std::size_t label = 0;
    const PinPlace* pin = nullptr;
    std::optional<Box> body;
};
std::optional<LabelAtPin> FindLabelAtPin(const PageDrawing& drawing, const std::vector<DrawnItem>& items,
                                         const FindingLabel& named)
{
    for (std::size_t index = 0; index < items.size(); ++index) {
        const DrawnItem& label = items[index];
        if (!IsLabel(label) || label.text != named.net ||
            PinRef{label.owner, label.pin}.ToText() != named.pin) {
            continue;
        }
        const auto part = std::ranges::find(drawing.parts, label.owner, &PartDrawing::refdes);
        const PinPlace* pin = part == drawing.parts.end() ? nullptr : LeaderOf(*part, label.pin);
        if (pin == nullptr || label.aNm != pin->atNm) {
            return std::nullopt;
        }
        const auto body = part->bodyBoxes.find(pin->unit);
        return LabelAtPin{index, pin,
                          body == part->bodyBoxes.end() ? std::nullopt : std::optional<Box>(body->second)};
    }
    return std::nullopt;
}

// Whether the wire runs along the pin's lane: both its ends on the line out of the pin's end.
bool IsAlongLane(const PinPlace& pin, const DrawnItem& wire)
{
    const bool isAcross = pin.outward == Direction::k_Up || pin.outward == Direction::k_Down;
    return isAcross ? wire.aNm.xNm == pin.atNm.xNm && wire.bNm.xNm == pin.atNm.xNm
                    : wire.aNm.yNm == pin.atNm.yNm && wire.bNm.yNm == pin.atNm.yNm;
}

// Whether `point` lies on the straight wire, its ends included.
bool IsOn(const DrawnItem& wire, const PointNm point)
{
    return std::min(wire.aNm.xNm, wire.bNm.xNm) <= point.xNm &&
           point.xNm <= std::max(wire.aNm.xNm, wire.bNm.xNm) &&
           std::min(wire.aNm.yNm, wire.bNm.yNm) <= point.yNm &&
           point.yNm <= std::max(wire.aNm.yNm, wire.bNm.yNm);
}

// Whether anything but the inside of the wire teed off (`wire`, its place in the items) stands at `point`:
// any other wire through it or ending there, a junction, a label, a power symbol, a PWR_FLAG or a no-connect
// mark of any net, or a pin end of any part.
bool IsTaken(const PageDrawing& drawing, const std::vector<DrawnItem>& items, const std::size_t wire,
             const PointNm point)
{
    for (std::size_t index = 0; index < items.size(); ++index) {
        const DrawnItem& item = items[index];
        switch (item.kind) {
        case DrawnKind::k_Wire:
            if (index != wire ? IsOn(item, point) : item.aNm == point || item.bNm == point) {
                return true;
            }
            break;
        case DrawnKind::k_Junction:
        case DrawnKind::k_LocalLabel:
        case DrawnKind::k_GlobalLabel:
        case DrawnKind::k_PowerSymbol:
        case DrawnKind::k_PwrFlag:
        case DrawnKind::k_NoConnect:
            if (item.aNm == point) {
                return true;
            }
            break;
        case DrawnKind::k_Field:
        case DrawnKind::k_Title:
        case DrawnKind::k_SheetSymbol:
        case DrawnKind::k_Symbol: // boxes, or nothing at a point: the canvas judges them
            break;
        }
    }
    return std::ranges::any_of(drawing.parts, [point](const PartDrawing& part) {
        return std::ranges::any_of(part.pins, [point](const PinPlace& pin) { return pin.atNm == point; });
    });
}

// One place for the label: the tee's point on the wire `wire` (its place in the items), `stepsOut` from the
// pin's end; the stub `rows` aside of the lane to `atNm`, where the label stands, its text running `runs`.
struct TeeSpot
{
    std::size_t wire = 0;
    PointNm teeNm;
    PointNm atNm;
    Direction runs = Direction::k_Left;
    std::int32_t stepsOut = 0;
    std::int32_t rows = 0;
};

// The places, nearest first: the tee's steps out, then the rows aside, then the side, then the text running
// away from the part before back toward it. The walk out along the lane ends where the net's wires leave it.
std::vector<TeeSpot> TeeSpots(const PageDrawing& drawing, const std::vector<DrawnItem>& items,
                              const DrawnItem& label, const LabelAtPin& at)
{
    const PinPlace& pin = *at.pin;
    std::vector<TeeSpot> spots;
    for (std::int32_t steps = 1; steps <= k_labelFreePlaceSteps; ++steps) {
        const PointNm tee = Step(pin.atNm, pin.outward, steps * k_gridNm);
        const auto wire = std::ranges::find_if(items, [&](const DrawnItem& item) {
            return item.kind == DrawnKind::k_Wire && item.text == label.text && IsAlongLane(pin, item) &&
                   IsOn(item, tee);
        });
        if (wire == items.end()) {
            break; // the net's wire leaves the lane here
        }
        const auto index = static_cast<std::size_t>(std::distance(items.begin(), wire));
        if ((at.body.has_value() && Holds(*at.body, tee)) || IsTaken(drawing, items, index, tee)) {
            continue; // inside its own part's body, or not an inner point of the wire
        }
        for (std::int32_t rows = 1; rows <= k_labelStaggerRows; ++rows) {
            for (const std::int32_t quarters : {1, 3}) {
                const PointNm end = Step(tee, TurnedQuarter(pin.outward, quarters), rows * k_gridNm);
                for (const Direction runs : {pin.outward, Opposite(pin.outward)}) {
                    spots.push_back(TeeSpot{index, tee, end, runs, steps, rows});
                }
            }
        }
    }
    return spots;
}

// Whether the new stub (but its tee's point, on its own wire) and the label at its end stand free on
// `canvas`, which holds every item but the label and the wire teed off (CanvasWithout): on a net of their
// own, they touch nothing there, of another net or of their own (no other wire, junction or pin end of the
// net may lie under the label's box), no body, no box and no room but their own pin's. Only the wire teed off
// may lie under the label's box (a global label one row aside of its lane does, by a few hundredths of a
// millimetre).
bool IsFreeOn(const Canvas& canvas, const DrawnItem& label, const TeeSpot& spot)
{
    const std::string net = CandidateNet(label.text);
    Footprint footprint;
    AddItemFootprint(WireItem(label.sheet, label.text, spot.teeNm, spot.atNm), net, footprint);
    std::erase_if(footprint.points, [&spot](const FootPoint& point) { return point.atNm == spot.teeNm; });
    DrawnItem moved = label;
    moved.aNm = spot.atNm;
    moved.direction = spot.runs;
    AddItemFootprint(moved, net, footprint);
    return canvas.IsFree(footprint, {});
}

// The page as the tee's places see it (LabelCanvasOf): the items but the label and the wire teed off.
Canvas CanvasWithout(const PageDrawing& drawing, const std::vector<DrawnItem>& items, const LabelAtPin& at,
                     const std::size_t wire, const PageSize size)
{
    std::vector<DrawnItem> rest;
    for (std::size_t index = 0; index < items.size(); ++index) {
        if (index != at.label && index != wire) {
            rest.push_back(items[index]);
        }
    }
    return LabelCanvasOf(drawing, rest, *at.pin, size);
}

// The page's items with the label at `spot`: the wire teed off cut at the tee in KiCad's form, the new stub,
// the tee's junction, the label moved to the stub's end.
std::vector<DrawnItem> WithTee(const std::vector<DrawnItem>& items, const std::size_t labelIndex,
                               const TeeSpot& spot)
{
    const DrawnItem& label = items[labelIndex];
    const DrawnItem& wire = items[spot.wire];
    const NetWires canonical = CanonicalWires({{wire.aNm, wire.bNm}, {spot.teeNm, spot.atNm}}, {});
    std::vector<DrawnItem> drawn;
    for (std::size_t index = 0; index < items.size(); ++index) {
        if (index != labelIndex && index != spot.wire) {
            drawn.push_back(items[index]);
        }
    }
    for (const WireNm& part : canonical.wires) {
        drawn.push_back(WireItem(label.sheet, label.text, part.aNm, part.bNm));
    }
    for (const PointNm point : canonical.junctions) {
        DrawnItem junction;
        junction.kind = DrawnKind::k_Junction;
        junction.sheet = label.sheet;
        junction.text = label.text;
        junction.aNm = point;
        drawn.push_back(std::move(junction));
    }
    DrawnItem moved = label;
    moved.aNm = spot.atNm;
    moved.direction = spot.runs;
    drawn.push_back(std::move(moved));
    return drawn;
}

// Rule 5e for one label `named` at its pin's end (`found`), the page's findings now `before`: the first place
// whose drawing is kept, `items` changed to it, or nullopt with `why` said (`items` as they were).
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the page's facts, named at the one call
std::optional<LabelTeed> TeeOne(const PageDrawing& drawing, const PageSize size, const LabelAtPin& found,
                                const FindingLabel& named, const std::vector<WiringFinding>& before,
                                const PageCheck& check, std::vector<DrawnItem>& items, TeeNotPlaced& why)
{
    const DrawnItem label = items[found.label];
    std::vector<DrawnItem> rest = items;
    rest.erase(rest.begin() + static_cast<std::ptrdiff_t>(found.label));
    const StartWalls walls = StartWallsOf(drawing, rest, *found.pin);
    std::map<std::size_t, Canvas> canvases; // by the wire teed off
    std::int32_t tries = 0;
    for (const TeeSpot& spot : TeeSpots(drawing, items, label, found)) {
        if (tries >= k_labelPlaceTries) {
            break;
        }
        auto canvas = canvases.find(spot.wire);
        if (canvas == canvases.end()) {
            canvas = canvases.emplace(spot.wire, CanvasWithout(drawing, items, found, spot.wire, size)).first;
        }
        if (!IsFreeOn(canvas->second, label, spot) ||
            MeetsAWall(walls, *found.pin, {spot.teeNm, spot.atNm})) {
            continue;
        }
        ++tries;
        std::vector<DrawnItem> drawn = WithTee(items, found.label, spot);
        if (IsBetter(before, check(drawn), named)) {
            items = std::move(drawn);
            const LabelReads reads = spot.runs == found.pin->outward ? LabelReads::k_AwayFromItsPart
                                                                     : LabelReads::k_BackTowardItsPart;
            return LabelTeed{{}, named.net, named.pin, spot.stepsOut, spot.rows, reads};
        }
        why = TeeNotPlaced::k_FailsChecks;
    }
    return std::nullopt;
}

bool Names(const std::vector<WiringFinding>& findings, const FindingLabel& label)
{
    return std::ranges::any_of(findings, [&label](const WiringFinding& finding) {
        return std::ranges::find(finding.labels, label) != finding.labels.end();
    });
}

} // namespace

std::string_view ToText(const TeeNotPlaced why) noexcept
{
    switch (why) {
    case TeeNotPlaced::k_NotOnItsWire:
        return "it does not stand at its pin's end on a wire of its own net";
    case TeeNotPlaced::k_NoPlace:
        return "no point of its wire past its part's body, within reach of the pin, "
               "has a free place for it one or more rows aside";
    case TeeNotPlaced::k_FailsChecks:
        return "each free place on a stub teed off its wire fails the page's checks";
    }
    return "?";
}

TeeRoom TeeOffWires(const PageDrawing& drawing, const PageSize size, const std::vector<FindingLabel>& labels,
                    const PageCheck& check, std::vector<DrawnItem>& items)
{
    TeeRoom room;
    for (const FindingLabel& named : labels) {
        const std::vector<WiringFinding> before = check(items);
        if (!Names(before, named)) {
            continue; // no longer named: a label teed off before made room for it
        }
        const std::optional<LabelAtPin> at = FindLabelAtPin(drawing, items, named);
        if (!at.has_value()) {
            room.notTeed.emplace(named, TeeNotPlaced::k_NotOnItsWire);
            continue;
        }
        TeeNotPlaced why = TeeNotPlaced::k_NoPlace;
        if (std::optional<LabelTeed> teed = TeeOne(drawing, size, *at, named, before, check, items, why)) {
            room.teed.push_back(*std::move(teed));
        } else {
            room.notTeed.emplace(named, why);
        }
    }
    return room;
}

} // namespace perfboard::schematic::tidy_detail

namespace perfboard::schematic {

std::string LabelTeedNote(const LabelTeed& teed)
{
    const std::string page = teed.sheet.empty() ? std::string("the root page") : "sheet " + teed.sheet;
    return std::format(R"(to make room for the label of net "{}" at pin {} on {}, )"
                       "the label now stands on a short stub of its own net, {} row(s) aside, "
                       "that tees off its wire {} step(s) out from the pin, with a junction{}; "
                       "nothing of another net, no part and no other wire moved",
                       teed.net, teed.pin, page, teed.rowsAside, teed.stepsOut,
                       teed.reads == LabelReads::k_BackTowardItsPart
                           ? " (its text runs back toward its part: the other way was not free)"
                           : "");
}

} // namespace perfboard::schematic
