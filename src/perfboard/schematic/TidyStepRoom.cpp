// The step-by-step drawing makes room for a changed net's label (M8b2-T8b; T2.11 rule 5b, the lead's rule of
// 2026-11-28): a label that does not fit at the end of its pin's stub is put further out along the pin's
// lane or some grid rows aside (step 2), else at the nearest free place near the pin (step 3), joined to the
// pin by a wire the wiring search finds (WireRouter, its own prices and limits). See TidyStep.hpp; the places
// and the quick look at one on the grid are in TidyStepSpots.cpp, the search itself, which rule 5d shares, in
// TidyStepSearch.cpp (both declared in TidyStepRoom.hpp; split out at M8b2-T8f for its length).

#include "perfboard/schematic/TidyStepRoom.hpp"

#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/TidyShapes.hpp"
#include "perfboard/schematic/TidyStep.hpp"
#include "perfboard/schematic/TidyWiring.hpp"
#include "perfboard/schematic/WireTree.hpp"

#include <algorithm>
#include <format>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::schematic::tidy_detail {

namespace {

// How many wire ends and junctions of `net` are at `at`.
std::size_t WireEndsAt(const std::vector<DrawnItem>& items, const std::string& net, const PointNm at)
{
    return static_cast<std::size_t>(std::ranges::count_if(items, [&](const DrawnItem& item) {
        return item.text == net && ((item.kind == DrawnKind::k_Wire && (item.aNm == at || item.bNm == at)) ||
                                    (item.kind == DrawnKind::k_Junction && item.aNm == at));
    }));
}

} // namespace

Canvas LabelCanvasOf(const PageDrawing& drawing, const std::vector<DrawnItem>& rest, const PinPlace& own,
                     const PageSize size)
{
    Footprint all;
    for (const DrawnItem& item : rest) {
        AddItemFootprint(item, item.text, all);
    }
    for (const PartDrawing& part : drawing.parts) {
        AddOpenPinLabels(part, all);
        for (const auto& [unit, box] : part.bodyBoxes) {
            all.boxes.push_back(FootBox{box, BoxKind::k_Body, {}, part.refdes});
        }
        for (const PinPlace& pin : part.pins) {
            if (pin.kind == PinKind::k_Stacked) {
                continue;
            }
            all.points.push_back(FootPoint{pin.atNm, pin.net.empty() ? OpenNetOf(pin.pin) : pin.net,
                                           PointKind::k_PinEnd, part.refdes});
            const bool isOwn = pin.pin == own.pin && pin.unit == own.unit;
            for (std::int32_t step = 1; pin.kind == PinKind::k_Room && !isOwn && step <= pin.roomSteps;
                 ++step) {
                all.points.push_back(FootPoint{Step(pin.atNm, pin.outward, step * k_gridNm), pin.net,
                                               PointKind::k_Room, part.refdes});
            }
        }
    }
    AddWalls(AreaOf(size), all);
    Canvas canvas;
    canvas.Add(all, {});
    return canvas;
}

namespace {

// Whether the label stands free at `spot`: its point, the point its wire turns in at, and its box.
bool IsFreeSpot(const Canvas& canvas, const DrawnItem& label, const LabelSpot& spot)
{
    Footprint candidate;
    candidate.points.push_back(FootPoint{spot.atNm, label.text, PointKind::k_Wire, {}});
    candidate.points.push_back(FootPoint{EntryOf(spot), label.text, PointKind::k_Wire, {}});
    candidate.boxes.push_back(
        FootBox{LabelBoxNm(label.kind == DrawnKind::k_GlobalLabel, label.text, spot.atNm, spot.runs),
                BoxKind::k_Label,
                label.text,
                {}});
    return canvas.IsFree(candidate, {});
}

// The page's items with the lone label at its new place: its stub, the search's wires and the turn-in step
// in KiCad's form, the label moved there.
std::vector<DrawnItem> WithLabelAt(const std::vector<DrawnItem>& rest, const DrawnItem& label,
                                   const PinPlace& pin, const LabelSpot& spot,
                                   const std::vector<WireNm>& found)
{
    std::vector<WireNm> wires{{pin.atNm, Step(pin.atNm, pin.outward, k_stubSteps * k_gridNm)}};
    wires.insert(wires.end(), found.begin(), found.end());
    wires.push_back({EntryOf(spot), spot.atNm});
    const NetWires canonical =
        CanonicalWires(wires, {ExitPin{std::format("{}:{}", pin.pin.refdes, pin.unit), pin.atNm}});
    std::vector<DrawnItem> items = rest;
    for (const WireNm& wire : canonical.wires) {
        items.push_back(WireItem(label.sheet, label.text, wire.aNm, wire.bNm));
    }
    DrawnItem moved = label;
    moved.aNm = spot.atNm;
    moved.direction = spot.runs;
    items.push_back(std::move(moved));
    return items;
}

// Steps 2 and 3 for one lone label, in that order (SearchPlaces): the drawing with it moved, or nullopt (it
// stays where it is). Step 3 tries its places whose text runs outward first, then the others; no place whose
// label box covers the pin's own stub or pin end is tried (B913, M8b2-T8c). `before`: the page's findings
// now. A place is kept when its drawing is better (IsBetter).
std::optional<std::vector<DrawnItem>> PlaceLabel(const PageDrawing& drawing, const PageSize size,
                                                 const std::vector<DrawnItem>& items, const LoneLabel& lone,
                                                 const std::vector<WiringFinding>& before,
                                                 const FindingLabel& named, const PageCheck& check,
                                                 LabelNotMoved& why)
{
    std::vector<DrawnItem> rest;
    for (std::size_t index = 0; index < items.size(); ++index) {
        if (index != lone.label && index != lone.stub) {
            rest.push_back(items[index]);
        }
    }
    const DrawnItem& label = items[lone.label];
    const RoutingGrid grid = GridOfPage(drawing, size, rest);
    const std::int32_t netId = grid.FindNetId(label.text);
    std::optional<Canvas> canvas;
    SpotTests tests;
    tests.quickLook = [&](const LabelSpot& spot) {
        return !CoversOwnPin(*lone.pin, label, spot) && GridAllows(grid, size, netId, label, spot);
    };
    tests.isFree = [&](const LabelSpot& spot) {
        if (!canvas) {
            canvas = LabelCanvasOf(drawing, rest, *lone.pin, size);
        }
        return IsFreeSpot(*canvas, label, spot);
    };
    tests.keep = [&](const LabelSpot& spot,
                     const std::vector<WireNm>& wires) -> std::optional<std::vector<DrawnItem>> {
        std::vector<DrawnItem> moved = WithLabelAt(rest, label, *lone.pin, spot, wires);
        return IsBetter(before, check(moved), named) ? std::optional(std::move(moved)) : std::nullopt;
    };
    // Step 2, then step 3 in two passes (B913): first its places whose text runs outward, then the others.
    // The two passes of step 3 share its tries.
    return SearchPlaces(grid, StartWallsOf(drawing, rest, *lone.pin), label.text, *lone.pin,
                        {SpotPass{StaggerSpots(*lone.pin), true}, SpotPass{NearSpots(*lone.pin, true), true},
                         SpotPass{NearSpots(*lone.pin, false), false}},
                        tests, why);
}

} // namespace

std::optional<LoneLabel> FindLoneLabel(const PageDrawing& drawing, const std::vector<DrawnItem>& items,
                                       const FindingLabel& named)
{
    for (std::size_t index = 0; index < items.size(); ++index) {
        const DrawnItem& label = items[index];
        const bool isLabel = label.kind == DrawnKind::k_LocalLabel || label.kind == DrawnKind::k_GlobalLabel;
        if (!isLabel || label.text != named.net || PinRef{label.owner, label.pin}.ToText() != named.pin) {
            continue;
        }
        const auto part = std::ranges::find(drawing.parts, label.owner, &PartDrawing::refdes);
        const PinPlace* pin = part == drawing.parts.end() ? nullptr : LeaderOf(*part, label.pin);
        if (pin == nullptr || pin->kind != PinKind::k_Room) {
            return std::nullopt;
        }
        const auto stub = std::ranges::find_if(items, [&](const DrawnItem& item) {
            return item.kind == DrawnKind::k_Wire && item.text == label.text &&
                   ((item.aNm == pin->atNm && item.bNm == label.aNm) ||
                    (item.bNm == pin->atNm && item.aNm == label.aNm));
        });
        if (stub == items.end() || WireEndsAt(items, label.text, pin->atNm) != 1 ||
            WireEndsAt(items, label.text, label.aNm) != 1) {
            return std::nullopt; // a lane's or a routed piece's label: the wiring's own (W5)
        }
        return LoneLabel{index, static_cast<std::size_t>(std::distance(items.begin(), stub)), pin};
    }
    return std::nullopt;
}

bool IsBetter(const std::vector<WiringFinding>& before, const std::vector<WiringFinding>& found,
              const FindingLabel& named)
{
    const bool namesIt = std::ranges::any_of(found, [&named](const WiringFinding& finding) {
        return std::ranges::find(finding.labels, named) != finding.labels.end();
    });
    if (namesIt || found.size() >= before.size()) {
        return false;
    }
    std::vector<WiringFinding> sortedBefore = before;
    std::vector<WiringFinding> sortedFound = found;
    std::ranges::sort(sortedBefore);
    std::ranges::sort(sortedFound);
    return std::ranges::includes(sortedBefore, sortedFound);
}

std::string_view ToText(const LabelNotMoved why) noexcept
{
    switch (why) {
    case LabelNotMoved::k_NotLone:
        return "its wire joins it to other pins of its net";
    case LabelNotMoved::k_NoPlace:
        return "the wiring search reaches no free place for it from the pin";
    case LabelNotMoved::k_FailsChecks:
        return "each place the wiring search reached for it fails the page's checks";
    case LabelNotMoved::k_WireMeetsAWall:
        return "each place the wiring search reached for it has its wire cross a box of the page";
    }
    return "?";
}

LabelRoom MakeRoomForLabels(const PageDrawing& drawing, const PageSize size, const NetChanges& changes,
                            const PageCheck& check, std::vector<DrawnItem>& items)
{
    LabelRoom room;
    std::set<FindingLabel> tried;
    for (;;) {
        const std::vector<WiringFinding> findings = check(items);
        std::optional<FindingLabel> next;
        for (const WiringFinding& finding : findings) {
            for (const FindingLabel& label : finding.labels) {
                if (!next && changes.redrawn.contains(label.net) && !tried.contains(label)) {
                    next = label;
                }
            }
        }
        if (!next) {
            return room;
        }
        tried.insert(*next);
        const std::optional<LoneLabel> lone = FindLoneLabel(drawing, items, *next);
        if (!lone) {
            room.notMoved.emplace(*next, LabelNotMoved::k_NotLone);
            continue;
        }
        LabelNotMoved why = LabelNotMoved::k_NoPlace;
        if (std::optional<std::vector<DrawnItem>> placed =
                PlaceLabel(drawing, size, items, *lone, findings, *next, check, why)) {
            items = std::move(*placed);
            ++room.moved;
        } else {
            room.notMoved.emplace(*next, why);
        }
    }
}

} // namespace perfboard::schematic::tidy_detail
