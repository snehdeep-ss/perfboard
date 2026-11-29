// One unit of the readable drawing drawn alone: rooms, stubs and fields (M8b2-T6a-1, T2.9 A5, A6). See
// TidyUnit.hpp.

#include "perfboard/schematic/TidyUnit.hpp"

#include "perfboard/schematic/LayoutRules.hpp"

#include <algorithm>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::schematic::tidy_detail {

Direction FieldAway(const bool isTwoPins, const bool isLying, const std::size_t index) noexcept
{
    if (isTwoPins && !isLying) {
        return Direction::k_Right;
    }
    return index == 0 ? Direction::k_Up : Direction::k_Down;
}

Direction TurnedQuarter(const Direction direction, const std::int32_t quarters) noexcept
{
    return TurnDirection(direction, SymbolTurn{quarters, false});
}

SchErrorInfo Overlap(const Part& part, const std::string& what)
{
    return SchErrorInfo{std::string(draw_error_code::k_drawingOverlap),
                        std::format("{} ({}) cannot be drawn: {}", part.refdes, part.libId, what),
                        "use a symbol whose pins have room for their wires and labels on its outline"};
}

std::string NetOrOpen(const PinPlace& pin)
{
    return pin.net.empty() ? OpenNetOf(pin.pin) : pin.net;
}

// A5: the room of one pin, its lane points and its label's box (both forms: on the pin's end and on the
// stub's end), staggered past a label box it would overlap (the lead's decision).
std::optional<SchErrorInfo> AddRoom(UnitContext& context, PinPlace& pin)
{
    const std::string net = NetOrOpen(pin);
    const std::int32_t steps = pin.net.empty() ? 0 : LabelSteps(pin.isGlobal, pin.net);
    pin.roomSteps = std::max(k_labelRoomSteps, k_stubSteps + steps + 1);
    pin.labelSteps = k_stubSteps;
    const auto at = [&pin](const std::int32_t step) { return Step(pin.atNm, pin.outward, step * k_gridNm); };
    std::optional<Box> label;
    if (!pin.net.empty()) {
        const Box onEnd = LabelBoxNm(pin.isGlobal, pin.net, pin.atNm, pin.outward);
        const Box onStub = LabelBoxNm(pin.isGlobal, pin.net, at(k_stubSteps), pin.outward);
        label = Joined(onEnd, onStub);
        // Staggered: past every own label box it would overlap, on its stub's end only. A label on the stub's
        // end must also clear the unit's own body (one on the pin's end never counts against it: H1).
        for (std::int32_t step = k_stubSteps; step <= k_stubSteps + k_maxStubGrowSteps; ++step) {
            const Box onItsEnd =
                step == k_stubSteps ? onStub : LabelBoxNm(pin.isGlobal, pin.net, at(step), pin.outward);
            const Box candidate = step == k_stubSteps ? *label : onItsEnd;
            const bool isClear = !Overlaps(onItsEnd, context.out.bodyBox) &&
                                 std::ranges::none_of(context.labelBoxes, [&candidate](const auto& other) {
                                     return Overlaps(other.first, candidate);
                                 });
            if (isClear) {
                pin.isStaggered = step != k_stubSteps;
                pin.labelSteps = step;
                label = candidate;
                break;
            }
        }
        if (pin.isStaggered) {
            ++context.out.staggeredPairs;
            pin.roomSteps = std::max(pin.roomSteps, pin.labelSteps + steps + 1);
        }
    }
    for (std::int32_t step = 1; step <= pin.roomSteps; ++step) {
        const FootPoint point{at(step), net, PointKind::k_Room, context.part->refdes};
        if (!context.IsFree(point)) {
            return Overlap(*context.part, std::format("the room of pin {} meets another pin's", pin.pin.pin));
        }
        context.Put(point);
    }
    if (label) {
        const FootBox box{*label, BoxKind::k_Label, net, context.part->refdes};
        if (!context.IsFree(box)) {
            return Overlap(*context.part,
                           std::format("the label room of pin {} meets another pin's", pin.pin.pin));
        }
        context.Put(box);
        context.labelBoxes.emplace_back(*label, pin.pin);
    }
    return std::nullopt;
}

// A stub's points from the pin's end, steps 1 to `steps`, free on the canvas.
bool StubIsFree(const UnitContext& context, const PinPlace& pin, const std::int32_t steps)
{
    for (std::int32_t step = 1; step <= steps; ++step) {
        if (!context.IsFree(FootPoint{Step(pin.atNm, pin.outward, step * k_gridNm), NetOrOpen(pin),
                                      PointKind::k_Wire, context.part->refdes})) {
            return false;
        }
    }
    return true;
}

void PutStub(UnitContext& context, PinPlace& pin, const std::int32_t steps)
{
    for (std::int32_t step = 1; step <= steps; ++step) {
        context.Put(FootPoint{Step(pin.atNm, pin.outward, step * k_gridNm), NetOrOpen(pin), PointKind::k_Wire,
                              context.part->refdes});
    }
    pin.stubSteps = steps;
    if (steps > 0) {
        DrawnItem wire = context.PinItem(DrawnKind::k_Wire, pin);
        wire.aNm = pin.atNm;
        wire.bNm = Step(pin.atNm, pin.outward, steps * k_gridNm);
        wire.direction = pin.outward;
        context.out.items.push_back(std::move(wire));
    }
}

namespace {

// One shown field: its name and its text.
struct ShownField
{
    std::string name;
    std::string text;
};

// The length of `fields` in one text row, one step between two.
std::int64_t RowLengthNm(const std::vector<ShownField>& fields)
{
    std::int64_t lengthNm = 0;
    for (const ShownField& field : fields) {
        lengthNm += TextBoxLengthNm(field.text) + (lengthNm > 0 ? k_gridNm : 0);
    }
    return lengthNm;
}

// Puts `fields` in one text row, one step between two, the row's left end at `start.xNm` and its middle at
// `start.yNm`; moved out `away` one step at a time when a box is not free (the helper's reading for the lead:
// A6 has one place; a label leaning into a corner can take it). A row that finds no free place within
// k_maxFieldMoveSteps is refused (DRAWING_OVERLAP: the part's own pins, rooms and labels leave it none),
// never put over them.
std::optional<SchErrorInfo> PutFieldRow(UnitContext& context, const std::vector<ShownField>& fields,
                                        const PointNm start, const Direction away)
{
    for (std::int32_t step = 0; step <= k_maxFieldMoveSteps; ++step) {
        const PointNm at = Step(start, away, step * k_gridNm);
        std::vector<FootBox> boxes;
        std::int64_t leftNm = at.xNm;
        for (const ShownField& field : fields) {
            const std::int64_t lengthNm = TextBoxLengthNm(field.text);
            boxes.push_back(FootBox{TextBoxNm(field.text, {leftNm + ((lengthNm + 1) / 2), at.yNm}),
                                    BoxKind::k_Text,
                                    {},
                                    context.part->refdes});
            leftNm += lengthNm + k_gridNm;
        }
        if (!std::ranges::all_of(boxes, [&context](const FootBox& box) { return context.IsFree(box); })) {
            continue;
        }
        for (std::size_t index = 0; index < fields.size(); ++index) {
            context.Put(boxes[index]);
            DrawnItem item;
            item.kind = DrawnKind::k_Field;
            item.sheet = context.part->sheet;
            item.owner = context.part->refdes;
            item.pin = fields[index].name;
            item.unit = context.unit;
            item.text = fields[index].text;
            item.aNm = boxes[index].box.minNm;
            item.bNm = boxes[index].box.maxNm;
            context.out.items.push_back(std::move(item));
        }
        return std::nullopt;
    }
    return Overlap(*context.part, std::format("its {} field finds no free place within {} steps of its "
                                              "place (its own pins, rooms and labels are in the way)",
                                              fields.front().name, k_maxFieldMoveSteps));
}

// The box of the unit's field `name` as PutFieldRow put it (D3: a later field stands under it); none when it
// is not put.
std::optional<Box> FieldBoxOf(const UnitContext& context, const std::string& name)
{
    const auto found = std::ranges::find_if(context.out.items, [&](const DrawnItem& item) {
        return item.kind == DrawnKind::k_Field && item.owner == context.part->refdes &&
               item.unit == context.unit && item.pin == name;
    });
    if (found == context.out.items.end()) {
        return std::nullopt;
    }
    return Box{found->aNm, found->bNm};
}

// D2 (M8b2-T6a-1b): a part of 2 pins lying on a lane shows its fields in one text row on `side` of its body:
// centred over or under it for a lane along x (A6's row), starting one step right of it or ending one step
// left of it for a lane along y (on the body's middle row).
std::optional<SchErrorInfo> AddFieldRow(UnitContext& context, const std::vector<ShownField>& fields,
                                        const Direction side)
{
    const Box& body = context.out.bodyBox;
    const std::int64_t rowNm = k_gridNm + (k_fieldRowNm / 2);
    const std::int64_t lengthNm = RowLengthNm(fields);
    const std::int64_t middleXNm = (body.minNm.xNm + body.maxNm.xNm) / 2;
    const std::int64_t middleYNm = RoundDownToGrid((body.minNm.yNm + body.maxNm.yNm) / 2);
    const std::int64_t gapNm = k_fieldGapSteps * k_gridNm;
    PointNm start;
    switch (side) {
    case Direction::k_Up:
        start = {middleXNm - ((lengthNm + 1) / 2), body.minNm.yNm - rowNm};
        break;
    case Direction::k_Down:
        start = {middleXNm - ((lengthNm + 1) / 2), body.maxNm.yNm + rowNm};
        break;
    case Direction::k_Left:
        start = {body.minNm.xNm - gapNm - lengthNm, middleYNm};
        break;
    case Direction::k_Right:
        start = {body.maxNm.xNm + gapNm, middleYNm};
        break;
    }
    return PutFieldRow(context, fields, start, side);
}

} // namespace

// A6 with D3's marks (M8b2-T6a-1b): the part's shown fields (ShownFieldsOf: the Reference, the Value when
// shown, then the shown user fields by name). The first two take A6's places by the kind of part, measured
// from the body box; each later one stands one text row farther out on the Value's side than where the one
// before it landed. D2: a part of 2 pins lying on a lane has them all in one row, when the caller says on
// which side.
std::optional<SchErrorInfo> AddFields(UnitContext& context)
{
    const Box& body = context.out.bodyBox;
    const Box& pins = context.out.pinsBox;
    const bool isTwoPins = context.part->pins.size() == 2;
    std::vector<ShownField> fields;
    for (Field& field : ShownFieldsOf(*context.part)) {
        fields.push_back(ShownField{std::move(field.name), std::move(field.value)});
    }
    if (isTwoPins && context.fieldRow) {
        return AddFieldRow(context, fields, *context.fieldRow);
    }
    const bool isLying = pins.maxNm.xNm - pins.minNm.xNm > pins.maxNm.yNm - pins.minNm.yNm;
    const std::int64_t rowNm = k_gridNm + (k_fieldRowNm / 2);
    const std::int64_t middleXNm = (body.minNm.xNm + body.maxNm.xNm) / 2;
    const std::int64_t middleYNm = RoundDownToGrid((body.minNm.yNm + body.maxNm.yNm) / 2);
    // The middle of each place's row: A6's for the first two, then one row under the field before it.
    const auto rowYNm = [&](const std::size_t index) {
        const std::optional<Box> before =
            index >= 2 ? FieldBoxOf(context, fields[index - 1].name) : std::nullopt;
        if (before) { // each field before it is put, or AddFields has returned its refusal
            return ((before->minNm.yNm + before->maxNm.yNm) / 2) + k_fieldRowNm;
        }
        const bool isFirst = index == 0;
        if (isTwoPins && !isLying) {
            return isFirst ? middleYNm - k_gridNm : middleYNm + k_gridNm;
        }
        return isFirst ? body.minNm.yNm - rowNm : body.maxNm.yNm + rowNm;
    };
    for (std::size_t index = 0; index < fields.size(); ++index) {
        const ShownField& field = fields[index];
        const std::int64_t halfNm = (TextBoxLengthNm(field.text) + 1) / 2;
        const Direction outward = FieldAway(isTwoPins, isLying, index);
        std::optional<SchErrorInfo> refusal;
        if (isTwoPins && isLying) {
            refusal = PutFieldRow(context, {field}, {middleXNm - halfNm, rowYNm(index)}, outward);
        } else if (isTwoPins) {
            refusal = PutFieldRow(context, {field},
                                  {body.maxNm.xNm + (k_fieldGapSteps * k_gridNm), rowYNm(index)}, outward);
        } else {
            refusal =
                PutFieldRow(context, {field}, {body.minNm.xNm - halfNm - halfNm, rowYNm(index)}, outward);
        }
        if (refusal) {
            return refusal;
        }
    }
    return std::nullopt;
}

} // namespace perfboard::schematic::tidy_detail
