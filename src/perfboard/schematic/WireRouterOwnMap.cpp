// WireRouter: the map of the net's own points that one search reads (T2.8 rules 7 to 9: every point of its
// own net is a goal or closed). See WireRouter.hpp.

#include "perfboard/schematic/WireRouter.hpp"
#include "perfboard/schematic/WireRouterState.hpp"

#include <algorithm>
#include <bit>
#include <cstddef>

namespace perfboard::schematic {

namespace {

// The own map's flags of a point.
constexpr std::uint8_t k_ownPin = 1;      // a pin end of the net: closed
constexpr std::uint8_t k_ownClosed = 2;   // a point of a stub (or a used terminal) of a piece before
constexpr std::uint8_t k_ownTerminal = 4; // an unused terminal of a piece before the one searching
// A point of the piece searching or of a later piece, or a lane point of a later piece's room: closed, even
// where a piece before touches it (two pieces that touch are one).
constexpr std::uint8_t k_ownLater = 8;

std::size_t At(const std::int32_t index) noexcept
{
    return RouterAt(index);
}

// Each grid point of a wire along x or y on `grid`, with the ways the wire's steps leave it.
template <typename TVisit> void ForEachWirePoint(const RoutingGrid& grid, const WireNm& given, TVisit visit)
{
    const WireNm wire = Normalized(given);
    const Direction forward = wire.aNm.yNm == wire.bNm.yNm ? Direction::k_Right : Direction::k_Down;
    for (PointNm at = wire.aNm;; at = Step(at, forward, k_gridNm)) {
        std::uint8_t ways = 0;
        if (at != wire.aNm) {
            ways |= WayBit(Opposite(forward));
        }
        if (at != wire.bNm) {
            ways |= WayBit(forward);
        }
        if (const std::optional<std::int32_t> index = grid.IndexOf(at)) {
            visit(*index, ways);
        }
        if (at == wire.bNm) {
            break;
        }
    }
}

} // namespace

void WireRouter::MarkOwnPoint(const std::int32_t index)
{
    OwnRecord& own = m_own[At(index)];
    if (own.stamp == m_ownMap) {
        return;
    }
    own = OwnRecord{};
    own.stamp = m_ownMap;
    m_ownPoints.push_back(index);
}

void WireRouter::MarkWireWays(const WireNm& wire, const std::int32_t piece)
{
    ForEachWirePoint(*m_grid, wire, [this, piece](const std::int32_t index, const std::uint8_t ways) {
        MarkOwnPoint(index);
        OwnRecord& own = m_own[At(index)];
        own.ways |= ways;
        if (own.goalPiece < 0) {
            own.goalPiece = piece;
        }
    });
}

void WireRouter::MarkWireClosed(const WireNm& wire, const std::uint8_t flag)
{
    ForEachWirePoint(*m_grid, wire, [this, flag](const std::int32_t index, std::uint8_t) {
        MarkOwnPoint(index);
        m_own[At(index)].flags |= flag;
    });
}

void WireRouter::MarkPiece(const NetState& state, const std::size_t piece, const bool isGoalSide)
{
    const NetPiece& items = state.net->pieces[piece];
    const auto pieceIndex = static_cast<std::int32_t>(piece);
    const std::uint8_t closedFlag = isGoalSide ? k_ownClosed : k_ownLater;
    for (const PiecePin& pin : items.pins) {
        if (const std::optional<std::int32_t> index = m_grid->IndexOf(pin.endNm)) {
            MarkOwnPoint(*index);
            m_own[At(*index)].flags |= k_ownPin;
        }
    }
    for (const WireNm& stub : items.stubs) {
        MarkWireClosed(stub, closedFlag);
    }
    for (const WireNm& wire : items.wires) {
        if (isGoalSide) {
            MarkWireWays(wire, pieceIndex);
        } else {
            MarkWireClosed(wire, closedFlag);
        }
    }
    for (std::size_t t = 0; t < items.terminals.size(); ++t) {
        const Terminal& terminal = items.terminals[t];
        const std::optional<std::int32_t> index = m_grid->IndexOf(terminal.atNm);
        if (!index) {
            continue;
        }
        MarkOwnPoint(*index);
        OwnRecord& own = m_own[At(*index)];
        if (isGoalSide && state.usedTerminals[piece][t] == 0) {
            // Any way in but from behind, where the piece's own wire lies.
            own.flags |= k_ownTerminal;
            own.terminalWays |= static_cast<std::uint8_t>(k_allWays & ~WayBit(terminal.leave));
            if (own.goalPiece < 0) {
                own.goalPiece = pieceIndex;
            }
        } else {
            own.flags |= closedFlag;
        }
    }
}

void WireRouter::BuildOwnMap(const NetState& state, const std::int32_t searching)
{
    ++m_ownMap;
    m_ownPoints.clear();
    for (std::size_t piece = 0; piece < state.net->pieces.size(); ++piece) {
        MarkPiece(state, piece, static_cast<std::int32_t>(piece) < searching);
        if (static_cast<std::int32_t>(piece) > searching) {
            // The lead's decision of 2026-11-22: a later piece's lanes stay free for its own pins' wires.
            for (const PointNm point : state.net->pieces[piece].roomPoints) {
                if (const std::optional<std::int32_t> index = m_grid->IndexOf(point)) {
                    MarkOwnPoint(*index);
                    m_own[At(*index)].flags |= k_ownLater;
                }
            }
        }
    }
    for (const auto& [piece, wire] : state.drawn) {
        MarkWireWays(wire, piece);
    }
    m_goalBox = Box{};
    for (const std::int32_t index : m_ownPoints) {
        m_own[At(index)].goalWays = GoalWaysAt(index);
        AddToGoalBox(index);
    }
}

std::uint8_t WireRouter::GoalWaysAt(const std::int32_t index) const
{
    const OwnRecord& own = m_own[At(index)];
    if ((own.flags & (k_ownPin | k_ownLater)) != 0) {
        return 0; // rule 8: every pin end; the piece searching and the pieces after it
    }
    if ((own.flags & k_ownTerminal) != 0) {
        return own.terminalWays;
    }
    if ((own.flags & k_ownClosed) != 0 || own.ways == 0) {
        return 0; // a stub, a used terminal
    }
    if (m_grid->RoomNet(index) != k_gridNoNet || IsOtherNet(m_grid->ConnectionNet(index), m_netId) ||
        HasOtherWire(index) || std::popcount(own.ways) >= 3) {
        return 0; // a wire in a room; another net there; a point with 3 exits (rules 7, 8)
    }
    if (own.ways == (WayBit(Direction::k_Left) | WayBit(Direction::k_Right))) {
        return WayBit(Direction::k_Up) | WayBit(Direction::k_Down); // a tee, at right angles
    }
    if (own.ways == (WayBit(Direction::k_Up) | WayBit(Direction::k_Down))) {
        return WayBit(Direction::k_Left) | WayBit(Direction::k_Right);
    }
    // A bend or a free end: any way in whose new exit (the way back) is not one of its exits.
    std::uint8_t goal = 0;
    for (std::uint32_t way = 0; way < 4; ++way) {
        if ((own.ways & WayBit(Opposite(static_cast<Direction>(way)))) == 0) {
            goal |= WayBit(static_cast<Direction>(way));
        }
    }
    return goal;
}

void WireRouter::AddToGoalBox(const std::int32_t index) noexcept
{
    if (m_own[At(index)].goalWays == 0) {
        return;
    }
    const std::int32_t column = index % m_grid->Columns();
    const std::int32_t row = index / m_grid->Columns();
    if (m_goalBox.maxColumn < m_goalBox.minColumn) {
        m_goalBox = {column, column, row, row};
        return;
    }
    m_goalBox = {std::min(m_goalBox.minColumn, column), std::max(m_goalBox.maxColumn, column),
                 std::min(m_goalBox.minRow, row), std::max(m_goalBox.maxRow, row)};
}

} // namespace perfboard::schematic
