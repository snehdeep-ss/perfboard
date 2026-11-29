#include "perfboard/model/BoardBuilder.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/core/NaturalOrder.hpp"
#include "perfboard/model/Pose.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <map>
#include <numeric>
#include <ranges>
#include <set>
#include <string>
#include <utility>

namespace perfboard::model {

namespace {

bool FitsInt32(const core::Nm value) noexcept
{
    return value.GetValue() >= std::numeric_limits<std::int32_t>::lowest() &&
           value.GetValue() <= std::numeric_limits<std::int32_t>::max();
}

bool FitsInt32(const Point& p) noexcept
{
    return FitsInt32(p.x) && FitsInt32(p.y);
}

bool IsUsableBox(const Box& b) noexcept
{
    return FitsInt32(b.min) && FitsInt32(b.max) && b.min.x <= b.max.x && b.min.y <= b.max.y;
}

Box Union(const Box& a, const Box& b) noexcept
{
    return {{std::min(a.min.x, b.min.x), std::min(a.min.y, b.min.y)},
            {std::max(a.max.x, b.max.x), std::max(a.max.y, b.max.y)}};
}

// The search angle in tenths of a degree: folded first (so a huge angle can't wrap), then rounded to the 0.1°
// grid. `isOffGrid`: KiCad's angle is not on that grid (KiCad keeps 10 digits, e.g. 12.345°).
core::Ddeg SearchAngle(const double degrees, bool& isOffGrid)
{
    PB_ASSERT_ALWAYS(std::isfinite(degrees), "BoardBuilder: an angle is not a usable number");
    const double tenths = Normalize180(degrees) * core::k_ddegPerDegree;
    const double rounded = std::round(tenths);
    isOffGrid = std::abs(tenths - rounded) >= 1e-6;
    return NormalizeDdeg(core::Ddeg(static_cast<std::int32_t>(std::llround(rounded))));
}

void CheckPad(const PadInput& pad, const std::size_t netCount)
{
    PB_ASSERT_ALWAYS(FitsInt32(pad.lib), "BoardBuilder: a pad offset is outside KiCad's 32-bit range");
    PB_ASSERT_ALWAYS(!pad.libCopper || IsUsableBox(*pad.libCopper),
                     "BoardBuilder: a pad's copper box is upside down or out of range");
    PB_ASSERT_ALWAYS(!pad.libHole || IsUsableBox(*pad.libHole),
                     "BoardBuilder: a pad's hole box is upside down or out of range");
    PB_ASSERT_ALWAYS(!pad.net || pad.net->value < netCount, "BoardBuilder: a net index is too big");
}

// A pad's net as the board's column keeps it: -1 for no net.
std::int32_t NetColumn(const std::optional<NetIndex> net) noexcept
{
    return net ? static_cast<std::int32_t>(net->value) : -1;
}

// M4-Q7 a, D1-T5 (Q2 a): a part with no courtyard gets the box around its body on the fab layer and its pads'
// copper (so never less than the copper; its anchor if it has neither) plus a margin.
template <typename TBoxes> Box EstimatedCourtyard(const TBoxes& copper, const std::optional<Box>& fabBody)
{
    std::optional<Box> around = fabBody;
    for (const Box& pad : copper) {
        around = around ? Union(*around, pad) : pad;
    }
    const Box box = around.value_or(Box{});
    const core::Nm margin = k_estimatedCourtyardMarginNm;
    return {{box.min.x - margin, box.min.y - margin}, {box.max.x + margin, box.max.y + margin}};
}

} // namespace

BoardBuilder::BoardBuilder(std::vector<std::string> netNames)
{
    PB_ASSERT_ALWAYS(netNames.size() < static_cast<std::size_t>(std::numeric_limits<std::int32_t>::max()),
                     "BoardBuilder: too many nets");
    m_board.m_design.netNames = std::move(netNames);
}

PartIndex BoardBuilder::AddPart(PartInput part)
{
    Board& b = m_board;
    const auto index = static_cast<std::uint32_t>(b.m_partXNm.size());
    b.m_partXNm.emplace_back();
    b.m_partYNm.emplace_back();
    b.m_partDdeg.emplace_back();
    b.m_partFlags.emplace_back();
    b.m_partLibCourtyard.emplace_back();
    b.m_partExactPose.emplace_back();
    b.m_partReachNm.emplace_back();
    WritePart(b, index, part);
    b.m_partFirstPad.push_back(static_cast<std::uint32_t>(b.m_padXNm.size()));
    b.m_partPadCount.push_back(0);
    b.m_partFirstHole.push_back(static_cast<std::uint32_t>(b.m_holeLibBox.size()));
    b.m_partHoleCount.push_back(0);
    m_fabBody.push_back(part.fabBody);
    b.m_design.partIds.push_back(std::move(part.id));
    b.m_design.partRefdes.push_back(std::move(part.refdes));
    b.m_design.partSheets.push_back(std::move(part.sheet));
    b.m_design.partValues.push_back(std::move(part.value));
    b.m_design.partLibIds.push_back(std::move(part.libId));
    return {index};
}

void BoardBuilder::WritePart(Board& board, const std::uint32_t part, const PartInput& input)
{
    PB_ASSERT_ALWAYS(FitsInt32(input.pose.anchor), "BoardBuilder: an anchor is outside KiCad's 32-bit range");
    PB_ASSERT_ALWAYS(std::isfinite(input.pose.scaleX) && std::isfinite(input.pose.scaleY) &&
                         input.pose.scaleX != 0.0 && input.pose.scaleY != 0.0,
                     "BoardBuilder: a scale is not a usable number");
    PB_ASSERT_ALWAYS(!input.courtyard || IsUsableBox(*input.courtyard),
                     "BoardBuilder: a courtyard is upside down or outside KiCad's 32-bit range");
    PB_ASSERT_ALWAYS(!input.fabBody || IsUsableBox(*input.fabBody),
                     "BoardBuilder: a fab body is upside down or outside KiCad's 32-bit range");
    PB_ASSERT_ALWAYS(input.reach.GetValue() >= 0, "BoardBuilder: a reach is negative");
    PB_ASSERT_ALWAYS(!input.isLockedByGroup || input.isLocked,
                     "BoardBuilder: a part in a locked group must be locked (KiCad reports it so)");
    bool isOffGrid = false;
    const core::Ddeg angle = SearchAngle(input.pose.angleDegrees, isOffGrid);
    board.m_partXNm[part] = static_cast<std::int32_t>(input.pose.anchor.x.GetValue());
    board.m_partYNm[part] = static_cast<std::int32_t>(input.pose.anchor.y.GetValue());
    board.m_partDdeg[part] = static_cast<std::int16_t>(angle.GetValue());
    board.m_partFlags[part] = static_cast<std::uint8_t>(
        (input.isBottom ? Board::k_bottom : std::uint8_t{0}) |
        (input.isLocked ? Board::k_locked : std::uint8_t{0}) |
        (input.courtyard ? std::uint8_t{0} : Board::k_estimatedCourtyard) |
        (isOffGrid ? Board::k_angleOffGrid : std::uint8_t{0}) |
        (input.isLockedByGroup ? Board::k_lockedByGroup : std::uint8_t{0}) |
        (input.hasEdgeCuts ? Board::k_hasEdgeCuts : std::uint8_t{0}) |
        (!input.courtyard && input.fabBody ? Board::k_courtyardFromFab : std::uint8_t{0}));
    board.m_partLibCourtyard[part] = input.courtyard.value_or(Box{});
    board.m_partExactPose[part] = input.pose;
    board.m_partReachNm[part] = input.reach.GetValue();
}

PadIndex BoardBuilder::AddPad(const PadInput& pad)
{
    Board& b = m_board;
    PB_ASSERT_ALWAYS(!b.m_partXNm.empty() && pad.part.value == b.m_partXNm.size() - 1,
                     "BoardBuilder: pads must come right after their part (each part's pads as one block)");
    CheckPad(pad, b.m_design.netNames.size());
    PB_ASSERT_ALWAYS(pad.libCopper || (b.m_partFlags.back() & Board::k_estimatedCourtyard) == 0,
                     "BoardBuilder: a pad of a part with no courtyard needs its copper box");
    const auto index = static_cast<std::uint32_t>(b.m_padXNm.size());
    b.m_padXNm.push_back(static_cast<std::int32_t>(pad.lib.x.GetValue()));
    b.m_padYNm.push_back(static_cast<std::int32_t>(pad.lib.y.GetValue()));
    b.m_padNet.push_back(NetColumn(pad.net));
    b.m_padPart.push_back(pad.part.value);
    m_padCopper.push_back(pad.libCopper.value_or(Box{}));
    if (pad.libHole) {
        b.m_holeLibBox.push_back(*pad.libHole);
        b.m_holeIsPlated.push_back(pad.isPlatedHole ? 1 : 0);
        ++b.m_partHoleCount.back();
    }
    b.m_design.padPinNames.push_back(pad.pinName);
    b.m_design.padPinTypes.push_back(pad.pinType);
    b.m_design.padNumbers.push_back(pad.number);
    ++b.m_partPadCount.back();
    return {index};
}

void BoardBuilder::SetOutline(std::vector<std::vector<Point>> rings)
{
    RefreshOutline(m_board, std::move(rings));
}

void BoardBuilder::SetOutlineBox(const std::optional<Box> outline)
{
    PB_ASSERT_ALWAYS(!outline || IsUsableBox(*outline),
                     "BoardBuilder: the outline box is upside down or out of range");
    if (!outline) {
        SetOutline({});
        return;
    }
    const Box& box = *outline;
    SetOutline({{box.min, Point{box.max.x, box.min.y}, box.max, Point{box.min.x, box.max.y}}});
}

void BoardBuilder::RefreshOutline(Board& board, std::vector<std::vector<Point>> rings)
{
    std::optional<Box> box;
    for (const std::vector<Point>& ring : rings) {
        PB_ASSERT_ALWAYS(ring.size() >= 3, "BoardBuilder: an outline ring has fewer than 3 points");
        for (const Point& point : ring) {
            PB_ASSERT_ALWAYS(FitsInt32(point),
                             "BoardBuilder: an outline point is outside KiCad's 32-bit range");
            box = box ? Box{{std::min(box->min.x, point.x), std::min(box->min.y, point.y)},
                            {std::max(box->max.x, point.x), std::max(box->max.y, point.y)}}
                      : Box{point, point};
        }
    }
    board.m_outline = box;
    board.m_outlineRings = std::move(rings);
}

void BoardBuilder::AddGroup(Group group)
{
    m_board.m_design.groups.push_back(std::move(group));
}

void BoardBuilder::MarkNetsWithZones(const std::span<const NetIndex> nets)
{
    Design& d = m_board.m_design;
    d.netHasZone.resize(d.netNames.size(), 0);
    for (const NetIndex net : nets) {
        PB_ASSERT_ALWAYS(net.value < d.netNames.size(), "BoardBuilder: a zone's net index is too big");
        d.netHasZone[net.value] = 1;
    }
}

void BoardBuilder::AddRuleArea(RuleArea area)
{
    for (const std::vector<Point>& outline : area.outlines) {
        for (const Point& point : outline) {
            PB_ASSERT_ALWAYS(point.x >= area.box.min.x && point.y >= area.box.min.y &&
                                 point.x <= area.box.max.x && point.y <= area.box.max.y,
                             "BoardBuilder: a rule area's box doesn't hold its outline");
        }
    }
    m_board.m_design.ruleAreas.push_back(std::move(area));
}

void BoardBuilder::SetNetClasses(std::vector<NetClass> classes, std::vector<std::uint32_t> classOfNet)
{
    PB_ASSERT_ALWAYS(classOfNet.size() == m_board.m_design.netNames.size(),
                     "BoardBuilder: net classes need one class per net");
    for (const std::uint32_t c : classOfNet) {
        PB_ASSERT_ALWAYS(c < classes.size(), "BoardBuilder: a net's class index is too big");
    }
    m_board.m_design.netClasses = std::move(classes);
    m_board.m_design.netClassOfNet = std::move(classOfNet);
}

namespace {

// Names every unnamed item ("<prefix>-1", ...) in ID order, skipping names already taken; then sorts all by
// name (natural order), then ID. Each item's parts must be valid part indices; they are sorted, once each.
template <typename TItem>
void NameAndSort(std::vector<TItem>& items, const std::string& prefix, const std::size_t parts)
{
    std::set<std::string, std::less<>> taken;
    std::vector<TItem*> unnamed;
    for (TItem& item : items) {
        PB_ASSERT_ALWAYS(
            std::ranges::all_of(item.parts, [parts](const std::uint32_t p) { return p < parts; }),
            "BoardBuilder: a group or rule area names a part that doesn't exist");
        std::ranges::sort(item.parts);
        item.parts.erase(std::unique(item.parts.begin(), item.parts.end()), item.parts.end());
        if (item.name.empty()) {
            unnamed.push_back(&item);
        } else {
            taken.insert(item.name);
        }
    }
    std::ranges::sort(unnamed, {}, [](const TItem* item) -> const std::string& { return item->id; });
    std::size_t next = 1;
    for (TItem* item : unnamed) {
        std::string name = prefix + "-" + std::to_string(next++);
        while (taken.contains(name)) {
            name = prefix + "-" + std::to_string(next++);
        }
        item->name = name;
        item->isNamed = false;
        taken.insert(std::move(name));
    }
    std::ranges::sort(items, [](const TItem& a, const TItem& b) {
        if (a.name != b.name) {
            return core::NaturalLess(a.name, b.name);
        }
        return a.id < b.id;
    });
}

// The ID's hex digits (dashes left out). An old KiCad ID ("00000000-0000-0000-0000-000054a581e5", a
// timestamp) loses its leading zeros, so its digits that tell parts apart come first ("54a581e5").
std::string IdDigits(const std::string& id)
{
    std::string digits;
    for (const char c : id) {
        if (c != '-') {
            digits += c;
        }
    }
    if (digits.starts_with("00000000")) {
        const std::size_t firstDigit = digits.find_first_not_of('0'); // all zeros: keep the last one
        digits.erase(0, firstDigit == std::string::npos ? digits.size() - 1 : firstDigit);
    }
    return digits;
}

// Every part's unique name (Design::partNames), from its refdes and ID.
std::vector<std::string> UniqueNames(const Design& design)
{
    const std::vector<std::string>& refdes = design.partRefdes;
    const std::vector<std::string>& ids = design.partIds;
    std::map<std::string, int, std::less<>> uses;
    for (const std::string& r : refdes) {
        ++uses[r];
    }
    std::set<std::string, std::less<>> taken;
    std::vector<std::string> names(refdes.size());
    for (std::size_t p = 0; p < refdes.size(); ++p) {
        if (!refdes[p].empty() && uses[refdes[p]] == 1) {
            names[p] = refdes[p];
            taken.insert(refdes[p]);
        }
    }
    // The others in ID order, so the same board always gets the same names.
    std::vector<std::size_t> rest;
    for (std::size_t p = 0; p < refdes.size(); ++p) {
        if (names[p].empty()) {
            rest.push_back(p);
        }
    }
    std::ranges::sort(rest, {}, [&ids](const std::size_t p) -> const std::string& { return ids[p]; });
    for (const std::size_t p : rest) {
        const std::string digits = IdDigits(ids[p]);
        const auto tagged = [&](const std::size_t length) { // "<refdes>@<the first `length` digits>"
            std::string name = refdes[p];
            name += '@';
            name.append(digits, 0, length);
            return name;
        };
        std::size_t length = std::min<std::size_t>(8, digits.size());
        std::string name = tagged(length);
        while (taken.contains(name)) { // 8 digits clash (or a refdes really is "X@1a2b3c4d"): use more
            if (length < digits.size()) {
                name = tagged(++length);
            } else {
                name += '+';
            }
        }
        taken.insert(name);
        names[p] = std::move(name);
    }
    return names;
}

} // namespace

void BoardBuilder::FinishDesign()
{
    Design& d = m_board.m_design;
    d.partNames = UniqueNames(d);
    NameAndSort(d.groups, "group", d.partIds.size());
    NameAndSort(d.ruleAreas, "area", d.partIds.size());
    PB_ASSERT_ALWAYS(d.netClassOfNet.empty() || d.netClassOfNet.size() == d.netNames.size(),
                     "BoardBuilder: net classes need one class per net");
    d.netHasZone.resize(d.netNames.size(), 0); // no zones marked: none
}

Board BoardBuilder::Build()
{
    Board& b = m_board;
    const auto id = [&b](const std::uint32_t part) -> const std::string& { return b.m_design.partIds[part]; };
    b.m_partsById.resize(b.m_partXNm.size());
    std::iota(b.m_partsById.begin(), b.m_partsById.end(), std::uint32_t{0});
    std::ranges::sort(b.m_partsById, {}, id);
    PB_ASSERT_ALWAYS(std::ranges::adjacent_find(b.m_partsById, {}, id) == b.m_partsById.end(), // once here
                     "BoardBuilder: a part ID repeats");
    // Already in ID order: a stable sort by refdes keeps that order within a refdes.
    b.m_partsByRefdes = b.m_partsById;
    std::ranges::stable_sort(b.m_partsByRefdes, {}, [&b](const std::uint32_t part) -> const std::string& {
        return b.m_design.partRefdes[part];
    });
    FinishCourtyards();
    FinishNets();
    FinishDesign();
    Board done = std::move(m_board);
    m_board = Board{};
    m_padCopper.clear();
    m_fabBody.clear();
    return done;
}

void BoardBuilder::FinishCourtyards()
{
    Board& b = m_board;
    for (std::size_t p = 0; p < b.m_partXNm.size(); ++p) {
        if ((b.m_partFlags[p] & Board::k_estimatedCourtyard) != 0) {
            b.m_partLibCourtyard[p] = EstimatedCourtyard(
                std::span(m_padCopper).subspan(b.m_partFirstPad[p], b.m_partPadCount[p]), m_fabBody[p]);
        }
    }
}

void BoardBuilder::RefreshPart(Board& board, const PartIndex part, const PartInput& input,
                               const std::span<const PadInput> pads)
{
    PB_ASSERT_ALWAYS(part.value < board.PartCount(), "BoardBuilder: no such part to refresh");
    const std::uint32_t p = part.value;
    PB_ASSERT_ALWAYS(board.m_design.partIds[p] == input.id && board.m_design.partRefdes[p] == input.refdes &&
                         board.m_design.partSheets[p] == input.sheet,
                     "BoardBuilder: a refresh must keep the part's ID, refdes and sheet");
    PB_ASSERT_ALWAYS(pads.size() == board.m_partPadCount[p],
                     "BoardBuilder: a refresh must keep the pad count");
    PB_ASSERT_ALWAYS(
        std::ranges::count_if(pads, [](const PadInput& pad) { return pad.libHole.has_value(); }) ==
            board.m_partHoleCount[p],
        "BoardBuilder: a refresh must keep the pads with holes");
    for (std::uint32_t i = 0; i < pads.size(); ++i) { // all checked before anything is written
        PB_ASSERT_ALWAYS(pads[i].part == part, "BoardBuilder: a refresh got a pad of another part");
        CheckPad(pads[i], board.m_design.netNames.size());
        PB_ASSERT_ALWAYS(input.courtyard || pads[i].libCopper,
                         "BoardBuilder: a pad of a part with no courtyard needs its copper box");
        PB_ASSERT_ALWAYS(NetColumn(pads[i].net) == board.m_padNet[board.m_partFirstPad[p] + i],
                         "BoardBuilder: a refresh must keep every pad's net");
    }
    WritePart(board, p, input);
    std::uint32_t hole = board.m_partFirstHole[p];
    for (std::uint32_t i = 0; i < pads.size(); ++i) {
        board.m_padXNm[board.m_partFirstPad[p] + i] = static_cast<std::int32_t>(pads[i].lib.x.GetValue());
        board.m_padYNm[board.m_partFirstPad[p] + i] = static_cast<std::int32_t>(pads[i].lib.y.GetValue());
        if (const std::optional<Box>& libHole = pads[i].libHole) {
            board.m_holeIsPlated[hole] = pads[i].isPlatedHole ? 1 : 0;
            board.m_holeLibBox[hole++] = *libHole;
        }
    }
    if (!input.courtyard) {
        board.m_partLibCourtyard[p] = EstimatedCourtyard(
            pads | std::views::transform([](const PadInput& pad) { return *pad.libCopper; }), input.fabBody);
    }
}

void BoardBuilder::FinishNets()
{
    Board& b = m_board;
    const std::size_t nets = b.m_design.netNames.size();
    b.m_netFirst.assign(nets + 1, 0);
    for (const std::int32_t net : b.m_padNet) {
        if (net >= 0) {
            ++b.m_netFirst[static_cast<std::size_t>(net) + 1];
        }
    }
    for (std::size_t n = 0; n < nets; ++n) {
        b.m_netFirst[n + 1] += b.m_netFirst[n];
    }
    b.m_netPads.assign(b.m_netFirst.back(), 0);
    std::vector<std::uint32_t> next(b.m_netFirst.begin(), b.m_netFirst.end() - 1);
    for (std::uint32_t pad = 0; pad < b.m_padNet.size(); ++pad) { // pads in order: each net's list is sorted
        if (b.m_padNet[pad] >= 0) {
            b.m_netPads[next[static_cast<std::size_t>(b.m_padNet[pad])]++] = pad;
        }
    }
    b.m_partNetFirst.assign(1, 0);
    b.m_partNets.clear();
    for (std::uint32_t p = 0; p < b.m_partXNm.size(); ++p) {
        const auto begin = static_cast<std::ptrdiff_t>(b.m_partNets.size());
        for (std::uint32_t i = 0; i < b.m_partPadCount[p]; ++i) {
            const std::int32_t net = b.m_padNet[b.m_partFirstPad[p] + i];
            if (net >= 0) {
                b.m_partNets.push_back(static_cast<std::uint32_t>(net));
            }
        }
        std::sort(b.m_partNets.begin() + begin, b.m_partNets.end());
        b.m_partNets.erase(std::unique(b.m_partNets.begin() + begin, b.m_partNets.end()), b.m_partNets.end());
        b.m_partNetFirst.push_back(static_cast<std::uint32_t>(b.m_partNets.size()));
    }
}

} // namespace perfboard::model
