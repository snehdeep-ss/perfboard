// WireRouter: a net's joins in their order (T2.8 rule 14), the pieces' order (W3) and a sheet's nets. The
// search itself is in WireRouterSearch.cpp. See WireRouter.hpp.

#include "perfboard/schematic/WireRouter.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/schematic/WireRouterState.hpp"

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdlib>
#include <format>
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string_view>
#include <tuple>

namespace perfboard::schematic {

std::string_view ToString(const RouteFailure failure) noexcept
{
    switch (failure) {
    case RouteFailure::k_NoPath:
        return "no_path";
    case RouteFailure::k_VisitLimit:
        return "visit_limit";
    case RouteFailure::k_TooLong:
        return "too_long";
    case RouteFailure::k_TooManyCrossings:
        return "too_many_crossings";
    }
    return "?";
}

namespace {

// CountRoutedNets' count: a process-wide tally for tests (atomic: workers may route on more than one thread).
// NOLINTNEXTLINE(cppcoreguidelines-avoid-non-const-global-variables): a test's tally; no result depends on it
std::atomic<std::uint64_t> s_routedNets{0};

std::int32_t FindGroup(std::vector<std::int32_t>& parent, std::int32_t piece)
{
    while (parent[static_cast<std::size_t>(piece)] != piece) {
        const std::int32_t up = parent[static_cast<std::size_t>(piece)];
        parent[static_cast<std::size_t>(piece)] = parent[static_cast<std::size_t>(up)];
        piece = up;
    }
    return piece;
}

void JoinGroups(std::vector<std::int32_t>& parent, const std::int32_t first, const std::int32_t second)
{
    const std::int32_t a = FindGroup(parent, first);
    const std::int32_t b = FindGroup(parent, second);
    // The lower index is the root, so a group's root is its first piece.
    parent[static_cast<std::size_t>(std::max(a, b))] = std::min(a, b);
}

// Marks used: the start terminal of the piece that searched, and every terminal of the pieces before it at
// the goal point.
void MarkUsedTerminals(std::vector<std::vector<std::uint8_t>>& used, const NetToRoute& net,
                       const std::int32_t searching, const JoinAttempt& attempt)
{
    const PointNm start = attempt.wires.front().aNm;
    const PointNm goal = attempt.wires.back().bNm;
    for (std::size_t p = 0; p <= static_cast<std::size_t>(searching); ++p) {
        const std::vector<Terminal>& terminals = net.pieces[p].terminals;
        for (std::size_t t = 0; t < terminals.size(); ++t) {
            const bool isStart = static_cast<std::int32_t>(p) == searching && terminals[t].atNm == start;
            const bool isGoal = static_cast<std::int32_t>(p) < searching && terminals[t].atNm == goal;
            if (isStart || isGoal) {
                used[p][t] = 1;
            }
        }
    }
}

// The own map walks a piece's wires step by step: a wire of another form must throw, not loop.
void RequirePieceWires(const NetPiece& piece)
{
    for (const WireNm& wire : piece.stubs) {
        RequireGridWire(wire);
    }
    for (const WireNm& wire : piece.wires) {
        RequireGridWire(wire);
    }
}

NetWires WiringOf(const NetToRoute& net, const std::vector<std::pair<std::int32_t, WireNm>>& drawn)
{
    std::vector<WireNm> wires;
    std::vector<ExitPin> pins;
    for (const NetPiece& piece : net.pieces) {
        wires.insert(wires.end(), piece.stubs.begin(), piece.stubs.end());
        wires.insert(wires.end(), piece.wires.begin(), piece.wires.end());
        for (const PiecePin& pin : piece.pins) {
            pins.push_back({pin.symbol.empty() ? pin.pin.refdes : pin.symbol, pin.endNm});
        }
    }
    for (const auto& entry : drawn) {
        wires.push_back(entry.second);
    }
    return CanonicalWires(wires, pins);
}

} // namespace

std::uint64_t CountRoutedNets() noexcept
{
    return s_routedNets.load();
}

RoutedNet WireRouter::RouteNet(RoutingGrid& grid, const NetToRoute& net)
{
    s_routedNets.fetch_add(1);
    PB_PRECONDITION(!net.name.empty() && !net.pieces.empty(), "a net to route has a name and a piece");
    // Every piece is checked before the grid is touched, so a throw leaves the grid as it was.
    for (const NetPiece& piece : net.pieces) {
        PB_PRECONDITION(!piece.pins.empty(), "every piece holds a pin");
        RequirePieceWires(piece);
    }
    // The net's pin ends are its connection points; putting them in again changes nothing, and it gives the
    // net its id in the grid.
    for (const NetPiece& piece : net.pieces) {
        for (const PiecePin& pin : piece.pins) {
            grid.AddConnectionPoint(pin.endNm, net.name);
        }
    }
    m_grid = &grid;
    SizeTablesFor(grid);
    m_netId = grid.FindNetId(net.name);
    NetState state;
    state.net = &net;
    for (std::size_t p = 0; p < net.pieces.size(); ++p) {
        state.usedTerminals.emplace_back(net.pieces[p].terminals.size(), 0);
        state.groupParent.push_back(static_cast<std::int32_t>(p));
    }
    RoutedNet routed;
    routed.name = net.name;
    for (std::size_t p = 1; p < net.pieces.size(); ++p) {
        const auto searching = static_cast<std::int32_t>(p);
        BuildOwnMap(state, searching);
        const Found found = Search(net.pieces[p].terminals);
        JoinAttempt attempt = Judge(found);
        attempt.piece = searching;
        if (attempt.failure) {
            ++routed.failedJoins;
        } else {
            ++routed.joins;
            for (const WireNm& wire : attempt.wires) {
                grid.AddWire(net.name, wire.aNm, wire.bNm);
                state.drawn.emplace_back(searching, wire);
            }
            MarkUsedTerminals(state.usedTerminals, net, searching, attempt);
            JoinGroups(state.groupParent, searching, attempt.joinedTo);
        }
        routed.attempts.push_back(std::move(attempt));
    }
    std::map<std::int32_t, std::vector<std::int32_t>> groups; // by root, which is the group's first piece
    for (std::size_t p = 0; p < net.pieces.size(); ++p) {
        groups[FindGroup(state.groupParent, static_cast<std::int32_t>(p))].push_back(
            static_cast<std::int32_t>(p));
    }
    for (auto& entry : groups) {
        routed.pieces.push_back(std::move(entry.second));
    }
    routed.wiring = WiringOf(net, state.drawn);
    return routed;
}

namespace {

bool TerminalLess(const Terminal& first, const Terminal& second) noexcept
{
    if (first.atNm != second.atNm) {
        return YxLess(first.atNm, second.atNm);
    }
    return first.leave < second.leave;
}

void SortWires(std::vector<WireNm>& wires)
{
    for (WireNm& wire : wires) {
        wire = Normalized(wire);
    }
    std::ranges::sort(wires, WireYxLess);
}

std::int64_t DistanceNm(const PointNm first, const PointNm second) noexcept
{
    return std::abs(first.xNm - second.xNm) + std::abs(first.yNm - second.yNm);
}

// The net's first pin by PinRef, when no label pin is named.
PinRef FirstPin(const NetToRoute& net)
{
    PinRef first = net.pieces.front().pins.front().pin;
    for (const NetPiece& piece : net.pieces) {
        for (const PiecePin& pin : piece.pins) {
            first = std::min(first, pin.pin);
        }
    }
    return first;
}

std::int64_t HalfPerimeterNm(const NetToRoute& net)
{
    std::int64_t minX = std::numeric_limits<std::int64_t>::max();
    std::int64_t minY = minX;
    std::int64_t maxX = std::numeric_limits<std::int64_t>::min();
    std::int64_t maxY = maxX;
    for (const NetPiece& piece : net.pieces) {
        for (const PiecePin& pin : piece.pins) {
            minX = std::min(minX, pin.endNm.xNm);
            maxX = std::max(maxX, pin.endNm.xNm);
            minY = std::min(minY, pin.endNm.yNm);
            maxY = std::max(maxY, pin.endNm.yNm);
        }
    }
    return minX > maxX ? 0 : (maxX - minX) + (maxY - minY);
}

} // namespace

void OrderPieces(NetToRoute& net)
{
    for (NetPiece& piece : net.pieces) {
        PB_PRECONDITION(!piece.pins.empty(), "every piece holds a pin");
        std::ranges::sort(piece.pins);
        SortWires(piece.stubs);
        SortWires(piece.wires);
        std::ranges::sort(piece.terminals, TerminalLess);
    }
    if (net.pieces.empty()) {
        return;
    }
    const PinRef labelPin = net.labelPin.refdes.empty() ? FirstPin(net) : net.labelPin;
    std::optional<PointNm> labelAtNm;
    for (const NetPiece& piece : net.pieces) {
        for (const PiecePin& pin : piece.pins) {
            if (pin.pin == labelPin) {
                labelAtNm = pin.endNm;
            }
        }
    }
    PB_PRECONDITION(labelAtNm.has_value(), "the label pin is a pin of the net");
    const PointNm labelNm = labelAtNm.value_or(PointNm{});
    // The sort key of a piece: not holding the label pin, the distance from it, the first pin.
    const auto key = [&labelPin, labelNm](const NetPiece& piece) {
        std::int64_t nearestNm = std::numeric_limits<std::int64_t>::max();
        bool holdsLabel = false;
        for (const PiecePin& pin : piece.pins) {
            nearestNm = std::min(nearestNm, DistanceNm(pin.endNm, labelNm));
            holdsLabel = holdsLabel || pin.pin == labelPin;
        }
        return std::make_tuple(!holdsLabel, nearestNm, piece.pins.front().pin);
    };
    std::ranges::stable_sort(net.pieces, [&key](const NetPiece& first, const NetPiece& second) {
        return key(first) < key(second);
    });
}

std::vector<RoutedNet> RouteSheet(RoutingGrid& grid, std::vector<NetToRoute>& nets,
                                  const RouterLimits& limits)
{
    // Every net and piece is checked before the grid is touched, so a throw leaves the grid as it was.
    std::set<std::string_view> names;
    for (const NetToRoute& net : nets) {
        if (!names.insert(net.name).second) {
            throw core::EngineException(core::ErrorCode::k_Internal,
                                        std::format("two nets to route are named \"{}\"", net.name));
        }
        for (const NetPiece& piece : net.pieces) {
            RequirePieceWires(piece);
        }
    }
    for (NetToRoute& net : nets) {
        OrderPieces(net);
    }
    std::ranges::sort(nets, [](const NetToRoute& first, const NetToRoute& second) {
        return std::make_tuple(first.group, HalfPerimeterNm(first), std::string_view(first.name)) <
               std::make_tuple(second.group, HalfPerimeterNm(second), std::string_view(second.name));
    });
    WireRouter router(limits);
    std::vector<RoutedNet> routed;
    routed.reserve(nets.size());
    for (const NetToRoute& net : nets) {
        routed.push_back(router.RouteNet(grid, net));
    }
    return routed;
}

} // namespace perfboard::schematic
