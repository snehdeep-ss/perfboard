// A symbol's drawn shapes into boxes (M8b2-T6a-1, T2.9 A3). See SymbolShapes.hpp.

#include "perfboard/schematic/SymbolShapes.hpp"

#include "perfboard/schematic/LayoutRules.hpp"

#include <algorithm>
#include <format>
#include <utility>

namespace perfboard::schematic {

namespace {

// The text size T3's bound was measured at.
constexpr std::int64_t k_measuredTextNm = 1'270'000;
// A centre farther than this from the arc (10 m) means three points nearly in a line: the arc is then taken
// by its points' box (no symbol draws such an arc; the bound keeps the arithmetic inside 64 bits).
constexpr std::int64_t k_farCentreNm = 10'000'000'000;

// The circle's centre in whole numbers needs products of three coordinates (about 1e27): past 64 bits, so
// exactness needs 128. GCC and Clang (our compilers) both have __int128.
__extension__ using Int128 = __int128;

// A point (x y) of a shape: the library's y turned over into the page's axes.
std::optional<PointNm> ReadPoint(const SNode& node)
{
    if (node.children.size() < 3) {
        return std::nullopt;
    }
    const std::optional<std::int64_t> xNm = ParseMmAsNm(node.children[1].text);
    const std::optional<std::int64_t> yNm = ParseMmAsNm(node.children[2].text);
    if (!xNm || !yNm || node.children[1].IsList() || node.children[2].IsList()) {
        return std::nullopt;
    }
    return PointNm{*xNm, -*yNm};
}

const SNode* FindChild(const SNode& list, const std::string_view head)
{
    const auto found =
        std::ranges::find_if(list.children, [head](const SNode& child) { return child.GetHead() == head; });
    return found == list.children.end() ? nullptr : &*found;
}

std::optional<std::int64_t> ReadNumber(const SNode* node, const std::size_t index)
{
    if (node == nullptr || node->children.size() <= index || node->children[index].IsList()) {
        return std::nullopt;
    }
    return ParseMmAsNm(node->children[index].text);
}

// Half the shape's stroke width, rounded up (0 for a width of 0 or none: T3 measured no growth for the
// engine's own power symbols, whose lines have width 0).
std::int64_t HalfStrokeNm(const SNode& shape)
{
    const SNode* stroke = FindChild(shape, "stroke");
    const std::optional<std::int64_t> widthNm =
        stroke == nullptr ? std::nullopt : ReadNumber(FindChild(*stroke, "width"), 1);
    return (std::max<std::int64_t>(widthNm.value_or(0), 0) + 1) / 2;
}

struct Bounds
{
    std::optional<PointNm> minNm;
    std::optional<PointNm> maxNm;

    void Add(const PointNm point) noexcept
    {
        minNm = minNm ? PointNm{std::min(minNm->xNm, point.xNm), std::min(minNm->yNm, point.yNm)} : point;
        maxNm = maxNm ? PointNm{std::max(maxNm->xNm, point.xNm), std::max(maxNm->yNm, point.yNm)} : point;
    }
};

Int128 FloorDiv(const Int128 numerator, const Int128 denominator) noexcept
{
    Int128 quotient = numerator / denominator;
    if ((numerator % denominator != 0) && ((numerator < 0) != (denominator < 0))) {
        --quotient;
    }
    return quotient;
}

// The least whole r with r x r at least `square` (square at most about 2e20).
std::int64_t CeilSqrt(const Int128 square) noexcept
{
    std::int64_t low = 0;
    std::int64_t high = 2 * k_farCentreNm;
    while (low < high) {
        const std::int64_t middle = low + ((high - low) / 2);
        if (static_cast<Int128>(middle) * middle >= square) {
            high = middle;
        } else {
            low = middle + 1;
        }
    }
    return low;
}

// The box of the whole circle through the arc's three points, or of the points when they are (nearly) in a
// line.
void AddArc(const PointNm start, const PointNm mid, const PointNm end, Bounds& bounds)
{
    bounds.Add(start);
    bounds.Add(mid);
    bounds.Add(end);
    const Int128 bx = mid.xNm - start.xNm;
    const Int128 by = mid.yNm - start.yNm;
    const Int128 cx = end.xNm - start.xNm;
    const Int128 cy = end.yNm - start.yNm;
    const Int128 d = 2 * ((bx * cy) - (by * cx));
    if (d == 0) {
        return;
    }
    const Int128 b2 = (bx * bx) + (by * by);
    const Int128 c2 = (cx * cx) + (cy * cy);
    const Int128 uxNum = (cy * b2) - (by * c2);
    const Int128 uyNum = (bx * c2) - (cx * b2);
    const Int128 uxLow = FloorDiv(uxNum, d);
    const Int128 uyLow = FloorDiv(uyNum, d);
    if (uxLow > k_farCentreNm || uxLow < -k_farCentreNm || uyLow > k_farCentreNm || uyLow < -k_farCentreNm) {
        return;
    }
    // The centre lies in the whole-nm cell [uxLow, uxLow + 1] x [uyLow, uyLow + 1] from `start`, which is on
    // the circle; the radius is at most the distance from `start` to the cell's farthest corner.
    Int128 radiusSquare = 0;
    for (const Int128 x : {uxLow, uxLow + 1}) {
        for (const Int128 y : {uyLow, uyLow + 1}) {
            radiusSquare = std::max(radiusSquare, (x * x) + (y * y));
        }
    }
    const std::int64_t radiusNm = CeilSqrt(radiusSquare);
    const auto lowX = static_cast<std::int64_t>(uxLow);
    const auto lowY = static_cast<std::int64_t>(uyLow);
    bounds.Add(PointNm{start.xNm + lowX - radiusNm, start.yNm + lowY - radiusNm});
    bounds.Add(PointNm{start.xNm + lowX + 1 + radiusNm, start.yNm + lowY + 1 + radiusNm});
}

// A text inside the symbol: a square round its point as long as the text's bound each way.
std::optional<std::string> AddText(const SNode& shape, Bounds& bounds)
{
    const SNode* at = FindChild(shape, "at");
    const std::optional<PointNm> point = at == nullptr ? std::nullopt : ReadPoint(*at);
    if (!point) {
        return std::format("line {}: a text's (at x y) is not two numbers in plain decimal mm", shape.line);
    }
    std::int64_t sizeNm = k_measuredTextNm;
    if (const SNode* effects = FindChild(shape, "effects")) {
        if (const SNode* font = FindChild(*effects, "font")) {
            const SNode* size = FindChild(*font, "size");
            sizeNm = std::max(ReadNumber(size, 1).value_or(sizeNm), ReadNumber(size, 2).value_or(sizeNm));
        }
    }
    const std::string text = shape.children.size() > 1 ? shape.children[1].text : std::string();
    const auto characters = static_cast<std::int64_t>(text.size());
    const std::int64_t lengthNm =
        (((characters * k_charNm) + k_fieldExtraNm) * sizeNm + k_measuredTextNm - 1) / k_measuredTextNm;
    const std::int64_t halfNm = (std::max(lengthNm, k_fieldHeightNm) + 1) / 2;
    bounds.Add(PointNm{point->xNm - halfNm, point->yNm - halfNm});
    bounds.Add(PointNm{point->xNm + halfNm, point->yNm + halfNm});
    return std::nullopt;
}

// Every (xy x y) of a (pts ...) list.
std::optional<std::string> AddPoints(const SNode& shape, Bounds& bounds)
{
    const SNode* pts = FindChild(shape, "pts");
    if (pts == nullptr) {
        return std::format("line {}: a {} has no (pts ...)", shape.line, shape.GetHead());
    }
    for (const SNode& xy : pts->children) {
        if (xy.GetHead() != "xy") {
            continue;
        }
        const std::optional<PointNm> point = ReadPoint(xy);
        if (!point) {
            return std::format("line {}: an (xy x y) is not two numbers in plain decimal mm", xy.line);
        }
        bounds.Add(*point);
    }
    return std::nullopt;
}

std::optional<PointNm> PointOf(const SNode& shape, const std::string_view head)
{
    const SNode* node = FindChild(shape, head);
    return node == nullptr ? std::nullopt : ReadPoint(*node);
}

// One shape's points into `bounds`; a reason when its numbers do not read.
std::optional<std::string> AddShape(const SNode& shape, Bounds& bounds)
{
    const std::string_view head = shape.GetHead();
    const auto unread = [&shape, head] {
        return std::format("line {}: a {}'s points are not numbers in plain decimal mm", shape.line, head);
    };
    if (head == "rectangle") {
        const std::optional<PointNm> start = PointOf(shape, "start");
        const std::optional<PointNm> end = PointOf(shape, "end");
        if (!start || !end) {
            return unread();
        }
        bounds.Add(*start);
        bounds.Add(*end);
    } else if (head == "circle") {
        const std::optional<PointNm> centre = PointOf(shape, "center");
        const std::optional<std::int64_t> radiusNm = ReadNumber(FindChild(shape, "radius"), 1);
        if (!centre || !radiusNm) {
            return unread();
        }
        bounds.Add(PointNm{centre->xNm - *radiusNm, centre->yNm - *radiusNm});
        bounds.Add(PointNm{centre->xNm + *radiusNm, centre->yNm + *radiusNm});
    } else if (head == "arc") {
        const std::optional<PointNm> start = PointOf(shape, "start");
        const std::optional<PointNm> mid = PointOf(shape, "mid");
        const std::optional<PointNm> end = PointOf(shape, "end");
        if (!start || !mid || !end) {
            return unread();
        }
        AddArc(*start, *mid, *end, bounds);
    } else if (head == "polyline" || head == "bezier") {
        return AddPoints(shape, bounds);
    } else if (head == "text") {
        return AddText(shape, bounds);
    }
    return std::nullopt;
}

bool IsShape(const std::string_view head) noexcept
{
    return head == "rectangle" || head == "circle" || head == "arc" || head == "polyline" ||
           head == "bezier" || head == "text";
}

} // namespace

std::optional<std::string> ReadShapeBoxes(const SNode& list, const std::int32_t unit,
                                          std::vector<ShapeBox>& boxes)
{
    for (const SNode& child : list.children) {
        if (!child.IsList() || !IsShape(child.GetHead())) {
            continue;
        }
        Bounds bounds;
        if (auto problem = AddShape(child, bounds)) {
            return problem;
        }
        if (!bounds.minNm || !bounds.maxNm) {
            continue; // a polyline with no point draws nothing
        }
        // A text's square is its own bound; every other shape grows by half its stroke.
        const std::int64_t growNm = child.GetHead() == "text" ? 0 : HalfStrokeNm(child);
        boxes.push_back(ShapeBox{unit,
                                 {bounds.minNm->xNm - growNm, bounds.minNm->yNm - growNm},
                                 {bounds.maxNm->xNm + growNm, bounds.maxNm->yNm + growNm}});
    }
    return std::nullopt;
}

} // namespace perfboard::schematic
