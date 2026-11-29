#include "perfboard/schematic/ReadabilityWires.hpp"

#include <algorithm>
#include <cstdlib>
#include <numeric>
#include <optional>
#include <set>

namespace perfboard::schematic {

namespace {

// A product of two lengths passes 64 bits for points about 3 m apart (KiCad's largest page is 3,048 mm), and
// a cross product times a coordinate always can (as PlaneFills.cpp): such sums are kept in 128 bits.
__extension__ using Int128 = __int128;

// (b - a) x (p - a): 0 when p lies on the line through a and b.
Int128 Cross(const PointNm a, const PointNm b, const PointNm p) noexcept
{
    return (Int128{b.xNm - a.xNm} * (p.yNm - a.yNm)) - (Int128{b.yNm - a.yNm} * (p.xNm - a.xNm));
}

bool IsOnWire(const PointNm p, const ScoredWire& wire) noexcept
{
    const PointNm a = wire.aNm;
    const PointNm b = wire.bNm;
    return Cross(a, b, p) == 0 && std::min(a.xNm, b.xNm) <= p.xNm && p.xNm <= std::max(a.xNm, b.xNm) &&
           std::min(a.yNm, b.yNm) <= p.yNm && p.yNm <= std::max(a.yNm, b.yNm);
}

// Whether the crossing point a + t (b - a), t = d3 / (d3 - d4), is exactly `junction`: multiplied through by
// (d3 - d4), in 128 bits.
bool IsCrossingAt(const ScoredWire& first, const Int128 d3, const Int128 d4, const PointNm junction) noexcept
{
    const Int128 den = d3 - d4;
    const Int128 x = (Int128{first.aNm.xNm} * den) + (d3 * (first.bNm.xNm - first.aNm.xNm));
    const Int128 y = (Int128{first.aNm.yNm} * den) + (d3 * (first.bNm.yNm - first.aNm.yNm));
    return x == Int128{junction.xNm} * den && y == Int128{junction.yNm} * den;
}

class Sets
{
public:
    explicit Sets(const std::size_t size) : m_parent(size) { std::iota(m_parent.begin(), m_parent.end(), 0); }
    [[nodiscard]] std::size_t Find(std::size_t item)
    {
        while (m_parent[item] != item) {
            m_parent[item] = m_parent[m_parent[item]];
            item = m_parent[item];
        }
        return item;
    }
    void Join(const std::size_t a, const std::size_t b) { m_parent[Find(a)] = Find(b); }

private:
    std::vector<std::size_t> m_parent;
};

int Sign(const Int128 value) noexcept
{
    if (value == 0) {
        return 0;
    }
    return value > 0 ? 1 : -1;
}

using EndsAt = std::map<PointNm, std::vector<std::size_t>>;

// The wires joined by shared ends and by junctions (every wire through a junction, ends included).
void JoinWires(const std::vector<ScoredWire>& wires, const EndsAt& endsAt, const std::set<PointNm>& junctions,
               Sets& sets)
{
    for (const auto& entry : endsAt) {
        for (const std::size_t id : entry.second) {
            sets.Join(entry.second.front(), id);
        }
    }
    for (const PointNm junction : junctions) {
        std::optional<std::size_t> first;
        for (std::size_t i = 0; i < wires.size(); ++i) {
            if (IsOnWire(junction, wires[i])) {
                sets.Join(first.value_or(i), i);
                first = first.value_or(i);
            }
        }
    }
}

// The wire a pin's point joins: a wire ending there, or with none, a wire through a junction there.
std::optional<std::size_t> WireAt(const PointNm point, const std::vector<ScoredWire>& wires,
                                  const EndsAt& endsAt, const std::set<PointNm>& junctions)
{
    if (const auto ends = endsAt.find(point); ends != endsAt.end()) {
        return ends->second.front();
    }
    if (!junctions.contains(point)) {
        return std::nullopt;
    }
    const auto through =
        std::ranges::find_if(wires, [point](const ScoredWire& wire) { return IsOnWire(point, wire); });
    return through == wires.end()
               ? std::nullopt
               : std::optional<std::size_t>(static_cast<std::size_t>(through - wires.begin()));
}

// Whether two wires ending at `point` go on in one straight line.
bool IsStraightAt(const PointNm point, const ScoredWire& first, const ScoredWire& second) noexcept
{
    const auto away = [point](const ScoredWire& wire) {
        const PointNm other = wire.aNm == point ? wire.bNm : wire.aNm;
        return PointNm{other.xNm - point.xNm, other.yNm - point.yNm};
    };
    const PointNm a = away(first);
    const PointNm b = away(second);
    return (Int128{a.xNm} * b.yNm) - (Int128{a.yNm} * b.xNm) == 0 &&
           (Int128{a.xNm} * b.xNm) + (Int128{a.yNm} * b.yNm) <= 0;
}

} // namespace

std::int64_t ManhattanNm(const ScoredWire& wire) noexcept
{
    return std::abs(wire.aNm.xNm - wire.bNm.xNm) + std::abs(wire.aNm.yNm - wire.bNm.yNm);
}

CrossingCount CountCrossings(const std::vector<ScoredWire>& wires, const std::vector<PointNm>& junctions)
{
    CrossingCount count;
    for (std::size_t i = 0; i < wires.size(); ++i) {
        const ScoredWire& first = wires[i];
        for (std::size_t j = i + 1; j < wires.size(); ++j) {
            const ScoredWire& second = wires[j];
            const Int128 d1 = Cross(first.aNm, first.bNm, second.aNm);
            const Int128 d2 = Cross(first.aNm, first.bNm, second.bNm);
            const Int128 d3 = Cross(second.aNm, second.bNm, first.aNm);
            const Int128 d4 = Cross(second.aNm, second.bNm, first.bNm);
            if (Sign(d1) * Sign(d2) >= 0 || Sign(d3) * Sign(d4) >= 0) {
                continue; // not an inner point of both
            }
            const bool isJoined = std::ranges::any_of(
                junctions, [&](const PointNm junction) { return IsCrossingAt(first, d3, d4, junction); });
            ++(isJoined ? count.withJunction : count.free);
        }
    }
    return count;
}

std::vector<WiredPiece> FindWiredPieces(const std::vector<ScoredWire>& wires,
                                        const std::vector<PointNm>& junctions,
                                        const std::map<PinRef, std::vector<PointNm>>& pins)
{
    Sets sets(wires.size());
    EndsAt endsAt;
    for (std::size_t i = 0; i < wires.size(); ++i) {
        endsAt[wires[i].aNm].push_back(i);
        endsAt[wires[i].bNm].push_back(i);
    }
    const std::set<PointNm> junctionSet(junctions.begin(), junctions.end());
    JoinWires(wires, endsAt, junctionSet, sets);

    std::map<std::size_t, WiredPiece> byRoot;
    for (const auto& [pin, points] : pins) {
        for (const PointNm point : points) {
            if (const auto wire = WireAt(point, wires, endsAt, junctionSet)) {
                byRoot[sets.Find(*wire)].pins[pin].push_back(point);
            }
        }
    }
    std::map<std::size_t, std::size_t> firstWire; // by root: the lowest wire index of the piece
    for (std::size_t i = wires.size(); i-- > 0;) {
        firstWire[sets.Find(i)] = i;
        if (const auto piece = byRoot.find(sets.Find(i)); piece != byRoot.end()) {
            piece->second.wireNm += ManhattanNm(wires[i]);
        }
    }
    for (const auto& [point, ids] : endsAt) {
        const auto piece = byRoot.find(sets.Find(ids.front()));
        if (ids.size() == 2 && !junctionSet.contains(point) && piece != byRoot.end() &&
            !IsStraightAt(point, wires[ids[0]], wires[ids[1]])) {
            ++piece->second.bends;
        }
    }
    std::map<std::size_t, WiredPiece> ordered; // by first wire
    for (auto& [root, piece] : byRoot) {
        ordered.emplace(firstWire.at(root), std::move(piece));
    }
    std::vector<WiredPiece> result;
    result.reserve(ordered.size());
    for (auto& entry : ordered) {
        result.push_back(std::move(entry.second));
    }
    return result;
}

} // namespace perfboard::schematic
