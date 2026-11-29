// The readable drawing's canvas: what is drawn and whether a footprint is free (M8b2-T6a-1). See
// TidyCanvas.hpp. Its hash maps are only looked up, never walked, so their order reaches no result.

#include "perfboard/schematic/TidyCanvas.hpp"

#include "perfboard/core/Contracts.hpp"

#include <algorithm>
#include <set>

namespace perfboard::schematic::tidy_detail {

namespace {

// A bucket of boxes is 16 x 16 grid steps.
constexpr std::int64_t k_bucketNm = 16 * k_gridNm;
constexpr std::int64_t k_keyHalf = std::int64_t{1} << 31;

std::int64_t KeyOf(const std::int64_t column, const std::int64_t row) noexcept
{
    return ((column + k_keyHalf) << 32) | ((row + k_keyHalf) & 0xffff'ffffLL);
}

std::int64_t PointKey(const PointNm at) noexcept
{
    return KeyOf(at.xNm / k_gridNm, at.yNm / k_gridNm);
}

std::int64_t FloorDiv(const std::int64_t value, const std::int64_t by) noexcept
{
    return value >= 0 ? value / by : -((-value + by - 1) / by);
}

// The rule between a point and a box (TidyCanvas.hpp): true when they clash.
// NOLINTBEGIN(bugprone-easily-swappable-parameters): the box's facts, then the point's, each named at the
// calls.
bool Clash(const BoxKind boxKind, const std::int32_t boxNet, const std::int32_t boxPart,
           const PointKind pointKind, const std::int32_t pointNet, const std::int32_t pointPart) noexcept
{
    switch (boxKind) {
    case BoxKind::k_Body:
        return pointPart != boxPart;
    case BoxKind::k_Text:
    case BoxKind::k_Sheet:
        return true;
    case BoxKind::k_Label:
        return pointNet != boxNet && pointKind != PointKind::k_Room;
    case BoxKind::k_Power:
        return pointNet != boxNet;
    }
    return true;
}
// NOLINTEND(bugprone-easily-swappable-parameters)

// Two points at one place: they clash but for two of one net, neither a lane point, not both pin ends.
bool PointsClash(const PointKind firstKind, const std::int32_t firstNet, const PointKind secondKind,
                 const std::int32_t secondNet) noexcept
{
    if (firstNet != secondNet || firstKind == PointKind::k_Room || secondKind == PointKind::k_Room) {
        return true;
    }
    return firstKind == PointKind::k_PinEnd && secondKind == PointKind::k_PinEnd;
}

// Two boxes that overlap by H1's test clash, but a body box and a label box of the same part.
bool BoxesClash(const BoxKind firstKind, const std::int32_t firstPart, const BoxKind secondKind,
                const std::int32_t secondPart) noexcept
{
    const bool isBodyAndLabel = (firstKind == BoxKind::k_Body && secondKind == BoxKind::k_Label) ||
                                (firstKind == BoxKind::k_Label && secondKind == BoxKind::k_Body);
    return !isBodyAndLabel || firstPart != secondPart || firstPart == 0;
}

} // namespace

void Footprint::Append(const Footprint& other)
{
    points.insert(points.end(), other.points.begin(), other.points.end());
    boxes.insert(boxes.end(), other.boxes.begin(), other.boxes.end());
}

std::optional<Box> Footprint::Bounds() const
{
    std::optional<Box> bounds;
    for (const FootPoint& point : points) {
        bounds = bounds ? Joined(*bounds, Box{point.atNm, point.atNm}) : Box{point.atNm, point.atNm};
    }
    for (const FootBox& box : boxes) {
        bounds = bounds ? Joined(*bounds, box.box) : box.box;
    }
    return bounds;
}

std::int32_t Canvas::FindId(const std::string& name) const
{
    if (name.empty()) {
        return 0;
    }
    const auto found = m_ids.find(name);
    return found == m_ids.end() ? -1 : found->second; // -1: a name nothing on the canvas has
}

std::int32_t Canvas::Id(const std::string& name)
{
    if (name.empty()) {
        return 0;
    }
    return m_ids.emplace(name, static_cast<std::int32_t>(m_ids.size()) + 1).first->second;
}

std::vector<std::int32_t> Canvas::BoxesNear(const Box& box) const
{
    std::set<std::int32_t> near;
    for (std::int64_t column = FloorDiv(box.minNm.xNm, k_bucketNm);
         column <= FloorDiv(box.maxNm.xNm, k_bucketNm); ++column) {
        for (std::int64_t row = FloorDiv(box.minNm.yNm, k_bucketNm);
             row <= FloorDiv(box.maxNm.yNm, k_bucketNm); ++row) {
            const auto found = m_buckets.find(KeyOf(column, row));
            if (found != m_buckets.end()) {
                near.insert(found->second.begin(), found->second.end());
            }
        }
    }
    return {near.begin(), near.end()};
}

bool Canvas::PointIsFree(const FootPoint& point, const PointNm at) const
{
    PB_PRECONDITION(IsOnGrid(at), "a footprint's points are on the grid");
    const std::int32_t net = FindId(point.net);
    const std::int32_t part = FindId(point.part);
    const auto found = m_points.find(PointKey(at));
    if (found != m_points.end() && std::ranges::any_of(found->second, [&](const PointRecord& record) {
            return PointsClash(point.kind, net, record.kind, record.net);
        })) {
        return false;
    }
    return std::ranges::none_of(BoxesNear(Box{at, at}), [&](const std::int32_t index) {
        const BoxRecord& record = m_boxes[static_cast<std::size_t>(index)];
        return Holds(record.box, at) && Clash(record.kind, record.net, record.part, point.kind, net, part);
    });
}

bool Canvas::BoxIsFree(const FootBox& box, const Box& at) const
{
    const std::int32_t net = FindId(box.net);
    const std::int32_t part = FindId(box.part);
    for (const std::int32_t index : BoxesNear(at)) {
        const BoxRecord& record = m_boxes[static_cast<std::size_t>(index)];
        if (Overlaps(record.box, at) && BoxesClash(box.kind, part, record.kind, record.part)) {
            return false;
        }
    }
    const Box grid = RoundedOut(at);
    for (std::int64_t xNm = grid.minNm.xNm; xNm <= grid.maxNm.xNm; xNm += k_gridNm) {
        for (std::int64_t yNm = grid.minNm.yNm; yNm <= grid.maxNm.yNm; yNm += k_gridNm) {
            if (!Holds(at, PointNm{xNm, yNm})) {
                continue;
            }
            const auto found = m_points.find(PointKey(PointNm{xNm, yNm}));
            if (found == m_points.end()) {
                continue;
            }
            for (const PointRecord& record : found->second) {
                if (Clash(box.kind, net, part, record.kind, record.net, record.part)) {
                    return false;
                }
            }
        }
    }
    return true;
}

bool Canvas::IsFree(const Footprint& footprint, const PointNm offset) const
{
    return std::ranges::all_of(
               footprint.points,
               [&](const FootPoint& point) { return PointIsFree(point, Plus(point.atNm, offset)); }) &&
           std::ranges::all_of(footprint.boxes,
                               [&](const FootBox& box) { return BoxIsFree(box, Moved(box.box, offset)); });
}

void Canvas::Add(const Footprint& footprint, const PointNm offset)
{
    for (const FootPoint& point : footprint.points) {
        const PointNm at = Plus(point.atNm, offset);
        m_points[PointKey(at)].push_back(PointRecord{Id(point.net), Id(point.part), point.kind});
        m_bounds = m_bounds ? Joined(*m_bounds, Box{at, at}) : Box{at, at};
    }
    for (const FootBox& box : footprint.boxes) {
        const Box at = Moved(box.box, offset);
        const auto index = static_cast<std::int32_t>(m_boxes.size());
        m_boxes.push_back(BoxRecord{at, box.kind, Id(box.net), Id(box.part)});
        for (std::int64_t column = FloorDiv(at.minNm.xNm, k_bucketNm);
             column <= FloorDiv(at.maxNm.xNm, k_bucketNm); ++column) {
            for (std::int64_t row = FloorDiv(at.minNm.yNm, k_bucketNm);
                 row <= FloorDiv(at.maxNm.yNm, k_bucketNm); ++row) {
                m_buckets[KeyOf(column, row)].push_back(index);
            }
        }
        m_bounds = m_bounds ? Joined(*m_bounds, at) : at;
    }
}

} // namespace perfboard::schematic::tidy_detail
