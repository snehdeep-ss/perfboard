// The step-by-step drawing's first answer to a label that outgrew its room (M8b2-T7; T2.11 rule 5): the label
// of a lone pin moved out along its pin's lane past its room, its stub grown with it. Moved out of
// TidyStepNets.cpp for its length at M8b2-T8f. See TidyStep.hpp.

#include "perfboard/schematic/LayoutRules.hpp"
#include "perfboard/schematic/TidyShapes.hpp"
#include "perfboard/schematic/TidyStep.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace perfboard::schematic::tidy_detail {

namespace {

// The page's every other item on a canvas, for a label moved out: the items but `skip` (the label and its
// stub), every part's body and pin ends, and every room but the label's own pin's.
Canvas CanvasWithout(const PageDrawing& drawing, const std::vector<DrawnItem>& items,
                     const std::set<std::size_t>& skip, const PinPlace& own)
{
    Footprint all;
    for (std::size_t index = 0; index < items.size(); ++index) {
        if (!skip.contains(index)) {
            AddItemFootprint(items[index], items[index].text, all);
        }
    }
    for (const PartDrawing& part : drawing.parts) {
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
    Canvas canvas;
    canvas.Add(all, {});
    return canvas;
}

// The first place out along `pin`'s lane, from `from` steps on, where a label of `label`'s kind and text on a
// stub that long, and the room it then needs (CheckLayout's rule), are free on `canvas`; nullopt when none is
// within k_placeScanSteps.
std::optional<PointNm> FreePlaceOut(const Canvas& canvas, const PinPlace& pin, const DrawnItem& label,
                                    const std::int32_t from)
{
    const bool isGlobal = label.kind == DrawnKind::k_GlobalLabel;
    const std::int32_t textSteps = LabelSteps(isGlobal, label.text);
    for (std::int32_t steps = from; steps <= from + k_placeScanSteps; ++steps) {
        const PointNm at = Step(pin.atNm, pin.outward, steps * k_gridNm);
        Footprint candidate;
        for (std::int32_t step = 1; step <= std::max(k_labelRoomSteps, steps + textSteps + 1); ++step) {
            candidate.points.push_back(FootPoint{Step(pin.atNm, pin.outward, step * k_gridNm),
                                                 label.text,
                                                 step <= steps ? PointKind::k_Wire : PointKind::k_Room,
                                                 {}});
        }
        candidate.boxes.push_back(
            FootBox{LabelBoxNm(isGlobal, label.text, at, label.direction), BoxKind::k_Label, label.text, {}});
        if (canvas.IsFree(candidate, {})) {
            return at;
        }
    }
    return std::nullopt;
}

} // namespace

bool MoveLabelsOut(const PageDrawing& drawing, std::vector<DrawnItem>& items,
                   const std::set<std::string>& nets)
{
    for (std::size_t index = 0; index < items.size(); ++index) {
        DrawnItem& label = items[index];
        const bool isLabel = label.kind == DrawnKind::k_LocalLabel || label.kind == DrawnKind::k_GlobalLabel;
        const auto part = std::ranges::find(drawing.parts, label.owner, &PartDrawing::refdes);
        const PinPlace* pin = part == drawing.parts.end() ? nullptr : LeaderOf(*part, label.pin);
        if (!isLabel || !nets.contains(label.text) || pin == nullptr || pin->kind != PinKind::k_Room) {
            continue;
        }
        const auto stub = std::ranges::find_if(items, [&](const DrawnItem& item) {
            return item.kind == DrawnKind::k_Wire && item.text == label.text &&
                   ((item.aNm == pin->atNm && item.bNm == label.aNm) ||
                    (item.bNm == pin->atNm && item.aNm == label.aNm));
        });
        if (stub == items.end()) {
            continue; // a lane's label sits at its attach pin: it has no stub to grow
        }
        const auto stubIndex = static_cast<std::size_t>(std::distance(items.begin(), stub));
        const auto from = static_cast<std::int32_t>(
            (std::abs(label.aNm.xNm - pin->atNm.xNm) + std::abs(label.aNm.yNm - pin->atNm.yNm)) / k_gridNm);
        const std::optional<PointNm> at =
            FreePlaceOut(CanvasWithout(drawing, items, {index, stubIndex}, *pin), *pin, label, from);
        if (!at.has_value()) {
            return false;
        }
        label.aNm = at.value();
        (stub->aNm == pin->atNm ? stub->bNm : stub->aNm) = at.value();
    }
    return true;
}

} // namespace perfboard::schematic::tidy_detail
