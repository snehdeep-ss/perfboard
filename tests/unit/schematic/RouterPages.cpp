// Made-up pages for the router's property and speed tests. See RouterPages.hpp.

#include "RouterPages.hpp"

#include <algorithm>
#include <format>
#include <map>
#include <set>

namespace perfboard::schematic::test_support {

namespace {

std::string PinName(const std::size_t index)
{
    return std::format("P{}", index);
}

PointNm Along(const PagePin& pin, const std::int64_t steps)
{
    return Out(pin.endNm, pin.way, steps);
}

std::vector<PointNm> LaneOf(const PagePin& pin)
{
    std::vector<PointNm> lane;
    for (std::int64_t step = 0; step <= pin.laneSteps; ++step) {
        lane.push_back(Along(pin, step));
    }
    return lane;
}

// A seeded draw from 0 to count - 1 (no std:: distribution: their numbers differ between libraries).
class Draw
{
public:
    explicit Draw(const std::uint64_t seed) : m_numbers(seed) {}
    std::int64_t Next(const std::int64_t count)
    {
        return static_cast<std::int64_t>(m_numbers() % static_cast<std::uint64_t>(count));
    }

private:
    std::mt19937_64 m_numbers;
};

bool IsInRegion(const PointNm point)
{
    return point.xNm >= G(0, 0).xNm && point.yNm >= G(0, 0).yNm && point.xNm <= G(59, 0).xNm &&
           point.yNm <= G(0, 39).yNm;
}

// Tries to put a pin with its lane where nothing is yet, inside columns 0 to 59, rows 0 to 39.
bool TryPin(Draw& draw, std::set<PointNm>& used, PagePin& pin)
{
    pin.endNm = G(draw.Next(60), draw.Next(40));
    pin.way = static_cast<Direction>(draw.Next(4));
    for (const PointNm point : LaneOf(pin)) {
        if (used.contains(point) || !IsInRegion(point)) {
            return false;
        }
    }
    for (const PointNm point : LaneOf(pin)) {
        used.insert(point);
    }
    return true;
}

// The middle of a pair's wire between its two stubs' ends.
PointNm PairMiddle(const PagePin& first, const PagePin& second)
{
    const PointNm a = Along(first, first.stubSteps);
    const PointNm b = Along(second, second.stubSteps);
    return {(a.xNm + b.xNm) / 2, (a.yNm + b.yNm) / 2};
}

// Tries to put a pair (Page::pairs) where nothing is yet.
bool TryPair(Draw& draw, std::set<PointNm>& used, PagePin& first, PagePin& second)
{
    first.endNm = G(draw.Next(60), draw.Next(40));
    first.way = static_cast<Direction>(draw.Next(4));
    const auto side = static_cast<Direction>((static_cast<std::uint32_t>(first.way) + 1U) % 4U);
    second.endNm = Out(first.endNm, side, 2);
    second.way = first.way;
    std::vector<PointNm> points = LaneOf(first);
    const std::vector<PointNm> secondLane = LaneOf(second);
    points.insert(points.end(), secondLane.begin(), secondLane.end());
    points.push_back(PairMiddle(first, second));
    for (const PointNm point : points) {
        if (used.contains(point) || !IsInRegion(point)) {
            return false;
        }
    }
    used.insert(points.begin(), points.end());
    return true;
}

void AddRandomPair(Draw& draw, std::set<PointNm>& used, const std::string& net, Page& page)
{
    PagePin first;
    PagePin second;
    first.net = net;
    second.net = net;
    for (std::int32_t attempt = 0; attempt < 60; ++attempt) {
        if (TryPair(draw, used, first, second)) {
            page.pairs.emplace_back(page.pins.size(), page.pins.size() + 1);
            page.pins.push_back(first);
            page.pins.push_back(second);
            return;
        }
    }
}

void AddRandomPins(Draw& draw, std::set<PointNm>& used, const std::string& net, const std::int64_t count,
                   std::vector<PagePin>& pins)
{
    for (std::int64_t i = 0; i < count; ++i) {
        PagePin pin;
        pin.net = net;
        for (std::int32_t attempt = 0; attempt < 60; ++attempt) {
            if (TryPin(draw, used, pin)) {
                pins.push_back(pin);
                break;
            }
        }
    }
}

} // namespace

std::vector<NetToRoute> NetsOf(const Page& page)
{
    std::map<std::size_t, std::size_t> secondOf; // a pair's first pin -> its second
    std::set<std::size_t> seconds;
    for (const auto& [first, second] : page.pairs) {
        secondOf[first] = second;
        seconds.insert(second);
    }
    std::map<std::string, NetToRoute> byName;
    for (std::size_t i = 0; i < page.pins.size(); ++i) {
        const PagePin& pin = page.pins[i];
        if (pin.net.empty() || seconds.contains(i)) {
            continue;
        }
        NetToRoute& net = byName[pin.net];
        net.name = pin.net;
        net.group = static_cast<std::int32_t>(pin.net.size() % 2);
        NetPiece piece = LonePin(PinName(i), pin.endNm, pin.way, pin.stubSteps);
        piece.roomPoints = LaneOf(pin);
        const auto pair = secondOf.find(i);
        if (pair != secondOf.end()) {
            const PagePin& other = page.pins[pair->second];
            piece.pins.push_back({PinRef{PinName(pair->second), "1"}, other.endNm});
            piece.stubs.push_back({other.endNm, Along(other, other.stubSteps)});
            piece.wires.push_back({Along(pin, pin.stubSteps), Along(other, other.stubSteps)});
            piece.terminals = {{PairMiddle(pin, other), pin.way}};
            const std::vector<PointNm> lane = LaneOf(other);
            piece.roomPoints.insert(piece.roomPoints.end(), lane.begin(), lane.end());
        }
        net.pieces.push_back(std::move(piece));
    }
    std::vector<NetToRoute> nets;
    nets.reserve(byName.size());
    for (auto& entry : byName) {
        nets.push_back(std::move(entry.second));
    }
    return nets;
}

RoutingGrid GridOf(const Page& page, const bool isReversed)
{
    RoutingGrid grid(PageSize::k_A3);
    std::vector<ScoredBoxNm> walls = page.walls;
    std::vector<PagePin> pins = page.pins;
    if (isReversed) {
        std::ranges::reverse(walls);
        std::ranges::reverse(pins);
    }
    for (const ScoredBoxNm& wall : walls) {
        grid.AddWall(wall);
    }
    for (const PagePin& pin : pins) {
        grid.AddConnectionPoint(pin.endNm, pin.net);
        if (!pin.net.empty()) {
            grid.AddWire(pin.net, pin.endNm, Along(pin, pin.stubSteps));
        }
        for (const PointNm point : LaneOf(pin)) {
            grid.Reserve(point, pin.net);
        }
    }
    std::vector<std::pair<std::size_t, std::size_t>> pairs = page.pairs;
    if (isReversed) {
        std::ranges::reverse(pairs);
    }
    for (const auto& [first, second] : pairs) {
        const PagePin& a = page.pins[first];
        const PagePin& b = page.pins[second];
        grid.AddWire(a.net, Along(a, a.stubSteps), Along(b, b.stubSteps));
    }
    return grid;
}

Page RandomPage(const std::uint64_t seed)
{
    Draw draw(seed);
    Page page;
    std::set<PointNm> used;
    const std::int64_t walls = 2 + draw.Next(4);
    for (std::int64_t i = 0; i < walls; ++i) {
        const std::int64_t column = draw.Next(55);
        const std::int64_t row = draw.Next(35);
        const std::int64_t width = 1 + draw.Next(6);
        const std::int64_t height = 1 + draw.Next(6);
        page.walls.push_back({G(column, row), G(column + width - 1, row + height - 1)});
        for (std::int64_t c = column; c < column + width; ++c) {
            for (std::int64_t r = row; r < row + height; ++r) {
                used.insert(G(c, r));
            }
        }
    }
    const std::int64_t nets = 3 + draw.Next(5);
    for (std::int64_t n = 0; n < nets; ++n) {
        const std::string net = std::format("N{}", n);
        std::int64_t count = 2 + draw.Next(3);
        if (draw.Next(3) == 0) {
            AddRandomPair(draw, used, net, page);
            count -= 2;
        }
        AddRandomPins(draw, used, net, count, page.pins);
    }
    AddRandomPins(draw, used, "", draw.Next(3), page.pins);
    return page;
}

Page ChipPage(const std::uint64_t seed, const ChipPageSize& size)
{
    Draw draw(seed);
    Page page;
    for (std::int64_t chip = 0; chip < size.chips; ++chip) {
        const std::int64_t left = 20 + (chip % 4) * 70;
        const std::int64_t top = 15 + (chip / 4) * 60;
        page.walls.push_back({G(left, top), G(left + 15, top + 19)});
        for (std::int64_t k = 0; k < 10; ++k) {
            page.pins.push_back({"", G(left - 1, top + 1 + 2 * k), Direction::k_Left, 8, 8});
            page.pins.push_back({"", G(left + 16, top + 1 + 2 * k), Direction::k_Right, 8, 8});
        }
    }
    // Deal the nets to the pins: a seeded shuffle of the pins, then nets of 3, then nets of 2.
    std::vector<std::size_t> order(page.pins.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
        order[i] = i;
    }
    for (std::size_t i = order.size(); i > 1; --i) {
        std::swap(order[i - 1], order[static_cast<std::size_t>(draw.Next(static_cast<std::int64_t>(i)))]);
    }
    std::size_t next = 0;
    for (std::int64_t n = 0; n < size.netsOfThree + size.netsOfTwo; ++n) {
        const std::int64_t pins = n < size.netsOfThree ? 3 : 2;
        for (std::int64_t p = 0; p < pins; ++p) {
            page.pins[order[next++]].net = std::format("N{:02}", n);
        }
    }
    return page;
}

namespace {

// Each routed net in KiCad's form after its wires are pruned back to its pins (as the layout will do once
// labels are placed), into `drawn`.
void AddDrawnNet(const NetToRoute& net, const RoutedNet& routed, SheetWiring& drawn)
{
    std::vector<PointNm> keep;
    std::vector<ExitPin> exits;
    for (const NetPiece& piece : net.pieces) {
        for (const PiecePin& pin : piece.pins) {
            keep.push_back(pin.endNm);
            exits.push_back({pin.pin.refdes, pin.endNm});
        }
    }
    const NetWires form = CanonicalWires(PruneWires(routed.wiring.wires, keep), exits);
    for (const WireNm& wire : form.wires) {
        drawn.wires.push_back({routed.name, wire});
    }
    for (const PointNm point : form.junctions) {
        drawn.junctions.push_back({routed.name, point});
    }
}

// The routed net as text, and its pieces' pins into `pieces`.
std::string NetText(const NetToRoute& net, const RoutedNet& routed,
                    std::vector<std::vector<std::string>>& pieces)
{
    std::string text =
        std::format("net {} joins {} failed {}\n", routed.name, routed.joins, routed.failedJoins);
    for (const std::vector<std::int32_t>& piece : routed.pieces) {
        text += "piece";
        std::vector<std::string>& pins = pieces.emplace_back();
        for (const std::int32_t index : piece) {
            for (const PiecePin& pin : net.pieces[static_cast<std::size_t>(index)].pins) {
                text += std::format(" {}", pin.pin.ToText());
                pins.push_back(pin.pin.refdes);
            }
        }
        text += "\n";
    }
    for (const JoinAttempt& attempt : routed.attempts) {
        text += std::format("attempt {} {} visits {} steps {} price {}\n", attempt.piece,
                            attempt.failure ? ToString(*attempt.failure) : "drawn", attempt.visits,
                            attempt.steps, attempt.price);
    }
    for (const WireNm& wire : routed.wiring.wires) {
        text += std::format("wire {} {} {} {}\n", wire.aNm.xNm, wire.aNm.yNm, wire.bNm.xNm, wire.bNm.yNm);
    }
    for (const PointNm point : routed.wiring.junctions) {
        text += std::format("junction {} {}\n", point.xNm, point.yNm);
    }
    return text;
}

} // namespace

RoutedPage RoutePage(const Page& page, const bool isReversed, const RouterLimits& limits)
{
    RoutingGrid grid = GridOf(page, isReversed);
    std::vector<NetToRoute> nets = NetsOf(page);
    if (isReversed) {
        std::ranges::reverse(nets);
        for (NetToRoute& net : nets) {
            std::ranges::reverse(net.pieces);
            for (NetPiece& piece : net.pieces) {
                std::ranges::reverse(piece.pins);
                std::ranges::reverse(piece.stubs);
                std::ranges::reverse(piece.wires);
                std::ranges::reverse(piece.terminals);
                std::ranges::reverse(piece.roomPoints);
            }
        }
    }
    RoutedPage routed;
    routed.nets = RouteSheet(grid, nets, limits);
    for (std::size_t i = 0; i < page.pins.size(); ++i) {
        const PagePin& pin = page.pins[i];
        routed.drawn.pins.push_back({PinName(i), "1", pin.net, pin.endNm, SheetPinKind::k_Part, true});
        routed.drawn.rooms.push_back({pin.net, std::format("{}.1", PinName(i)), LaneOf(pin)});
    }
    for (std::size_t n = 0; n < nets.size(); ++n) {
        AddDrawnNet(nets[n], routed.nets[n], routed.drawn);
        routed.text += NetText(nets[n], routed.nets[n], routed.pieces);
    }
    return routed;
}

namespace {

std::size_t FindRoot(std::vector<std::size_t>& parent, std::size_t node)
{
    while (parent[node] != node) {
        parent[node] = parent[parent[node]];
        node = parent[node];
    }
    return node;
}

void Unite(std::vector<std::size_t>& parent, const std::size_t first, const std::size_t second)
{
    parent[FindRoot(parent, first)] = FindRoot(parent, second);
}

} // namespace

namespace {

// K6: KiCad's load repair and its editor put a junction at every point of 3 or more exits, joining all there.
// So the check joins them too, by KiCad's count alone (not by what CheckWiring finds).
void JoinAtNeededJunctions(const SheetWiring& drawn,
                           const std::map<PointNm, std::vector<std::size_t>>& atPoint,
                           std::vector<std::size_t>& parent)
{
    ExitItems exits;
    for (const SheetWire& wire : drawn.wires) {
        exits.wires.push_back(wire.wire);
    }
    for (const SheetPin& pin : drawn.pins) {
        exits.pins.push_back({pin.symbol, pin.endNm});
    }
    for (const SheetJunction& junction : drawn.junctions) {
        exits.junctions.push_back(junction.atNm);
    }
    for (const auto& entry : atPoint) {
        if (CountExits(exits, entry.first) < 3) {
            continue;
        }
        for (std::size_t w = 0; w < drawn.wires.size(); ++w) {
            if (IsOnWire(drawn.wires[w].wire, entry.first)) {
                Unite(parent, w, entry.second.front());
            }
        }
    }
}

// The sets KiCad's connectivity makes of the drawn page: nodes are the wires, then the pins. K1: items whose
// connection points are one point; K2: a junction joins every wire passing through it.
std::vector<std::size_t> JoinedSets(const SheetWiring& drawn)
{
    const std::size_t pinBase = drawn.wires.size();
    std::vector<std::size_t> parent(pinBase + drawn.pins.size());
    for (std::size_t i = 0; i < parent.size(); ++i) {
        parent[i] = i;
    }
    std::map<PointNm, std::vector<std::size_t>> atPoint;
    for (std::size_t w = 0; w < drawn.wires.size(); ++w) {
        atPoint[drawn.wires[w].wire.aNm].push_back(w);
        atPoint[drawn.wires[w].wire.bNm].push_back(w);
    }
    for (std::size_t p = 0; p < drawn.pins.size(); ++p) {
        atPoint[drawn.pins[p].endNm].push_back(pinBase + p);
    }
    for (const auto& entry : atPoint) {
        for (const std::size_t node : entry.second) {
            Unite(parent, node, entry.second.front());
        }
    }
    for (const SheetJunction& junction : drawn.junctions) {
        std::vector<std::size_t> through;
        for (std::size_t w = 0; w < drawn.wires.size(); ++w) {
            if (IsOnWire(drawn.wires[w].wire, junction.atNm)) {
                through.push_back(w);
            }
        }
        for (const std::size_t w : through) {
            Unite(parent, w, through.front());
        }
    }
    JoinAtNeededJunctions(drawn, atPoint, parent);
    for (std::size_t node = 0; node < parent.size(); ++node) {
        parent[node] = FindRoot(parent, node);
    }
    return parent;
}

} // namespace

std::vector<std::string> CheckJoins(const RoutedPage& routed)
{
    const SheetWiring& drawn = routed.drawn;
    const std::size_t pinBase = drawn.wires.size();
    const std::vector<std::size_t> setOf = JoinedSets(drawn);
    std::vector<std::string> problems;
    // Each piece the router says it joined: all its pins in one set.
    std::map<std::string, std::size_t> pinNode;
    for (std::size_t p = 0; p < drawn.pins.size(); ++p) {
        pinNode[drawn.pins[p].symbol] = pinBase + p;
    }
    for (const std::vector<std::string>& piece : routed.pieces) {
        for (const std::string& pin : piece) {
            if (setOf[pinNode.at(pin)] != setOf[pinNode.at(piece.front())]) {
                problems.push_back(std::format("{} and {} are one piece by the router, apart by the joins",
                                               piece.front(), pin));
            }
        }
    }
    // No set holds two nets.
    std::map<std::size_t, std::set<std::string>> netsOf;
    for (std::size_t w = 0; w < drawn.wires.size(); ++w) {
        netsOf[setOf[w]].insert(drawn.wires[w].net);
    }
    for (std::size_t p = 0; p < drawn.pins.size(); ++p) {
        const SheetPin& pin = drawn.pins[p];
        netsOf[setOf[pinBase + p]].insert(pin.net.empty() ? std::format("(open) {}", pin.symbol) : pin.net);
    }
    for (const auto& entry : netsOf) {
        if (entry.second.size() > 1) {
            problems.push_back(
                std::format("{} nets joined, the first {}", entry.second.size(), *entry.second.begin()));
        }
    }
    return problems;
}

} // namespace perfboard::schematic::test_support
