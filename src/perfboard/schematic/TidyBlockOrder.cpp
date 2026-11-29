// Which blocks a page has and their order (M8b2-T6a-1, T2.9 A10, A11 points 1 and 2). See TidyBlockOrder.hpp.

#include "perfboard/schematic/TidyBlockOrder.hpp"

#include <algorithm>
#include <cstdint>
#include <deque>
#include <optional>

namespace perfboard::schematic::tidy_detail {

namespace {

std::int32_t Weight(const BlockFacts& first, const BlockFacts& second)
{
    return static_cast<std::int32_t>(std::ranges::count_if(
        first.signalNets, [&second](const std::string& net) { return second.signalNets.contains(net); }));
}

// More pins first, then the lower reference.
bool TieBefore(const BlockFacts& first, const BlockFacts& second)
{
    if (first.pins != second.pins) {
        return first.pins > second.pins;
    }
    return NaturalRefLess(first.anchor, second.anchor);
}

} // namespace

// A11 point 1: the order of the blocks whose anchor is not a connector.
std::vector<const BlockFacts*> OrderBlocks(const std::vector<const BlockFacts*>& blocks)
{
    std::deque<const BlockFacts*> order; // grows at both ends
    std::vector<const BlockFacts*> left = blocks;
    while (!left.empty()) {
        const auto score = [&order](const BlockFacts* block) {
            if (order.empty()) {
                return static_cast<std::int64_t>(block->signalNets.size());
            }
            std::int64_t sum = 0;
            for (const BlockFacts* placed : order) {
                sum += Weight(*block, *placed);
            }
            return sum;
        };
        const auto best = std::ranges::min_element(left, [&score](const BlockFacts* a, const BlockFacts* b) {
            const std::int64_t first = score(a);
            const std::int64_t second = score(b);
            return first != second ? first > second : TieBefore(*a, *b);
        });
        const BlockFacts* next = *best;
        left.erase(best);
        std::int64_t atLeft = 0;
        std::int64_t atRight = 0;
        for (std::size_t index = 0; index < order.size(); ++index) {
            const std::int64_t weight = Weight(*next, *order[index]);
            atLeft += weight * static_cast<std::int64_t>(index + 1);
            atRight += weight * static_cast<std::int64_t>(order.size() - index);
        }
        if (atLeft < atRight) {
            order.push_front(next);
        } else {
            order.push_back(next);
        }
    }
    return {order.begin(), order.end()};
}

// A10: a connector is mirrored when its other side then faces the page's inside with more pins.
SymbolTurn ConnectorTurn(const SheetInputs& inputs, const std::string& anchor, const bool isLeftColumn)
{
    const SymbolGeometry& geometry = inputs.geometries.at(anchor);
    std::int32_t inward = 0;
    std::int32_t outward = 0;
    for (const std::int32_t unit : geometry.units) {
        for (const TurnedPin& pin : PinsOfUnit(geometry, unit, SymbolTurn{})) {
            if (pin.outward == (isLeftColumn ? Direction::k_Right : Direction::k_Left)) {
                ++inward;
            } else if (pin.outward == (isLeftColumn ? Direction::k_Left : Direction::k_Right)) {
                ++outward;
            }
        }
    }
    return SymbolTurn{0, outward > inward};
}

// The blocks of the sheet (A8): each anchor with the small parts whose home it is.
std::vector<BlockFacts> FactsOfBlocks(const SheetInputs& inputs)
{
    std::set<std::string> signalNets;
    for (const RoleNet& net : inputs.roles->nets) {
        if (net.kind == NetKind::k_Signal) {
            signalNets.insert(net.name);
        }
    }
    const auto netsOf = [&inputs, &signalNets](const std::string& refdes, std::set<std::string>& into) {
        for (const Pin& pin : inputs.parts.at(refdes)->pins) {
            const auto net = inputs.facts->netOf.find(PinRef{refdes, pin.number});
            if (net != inputs.facts->netOf.end() && signalNets.contains(net->second)) {
                into.insert(net->second);
            }
        }
    };
    std::vector<BlockFacts> facts;
    for (const std::string& anchor : inputs.roles->anchors) {
        BlockFacts block;
        block.anchor = anchor;
        block.pins = inputs.parts.at(anchor)->pins.size();
        netsOf(anchor, block.signalNets);
        for (const SmallPart& small : inputs.roles->small) {
            if (small.home == anchor) {
                block.members.push_back(&small);
                netsOf(small.refdes, block.signalNets);
            }
        }
        facts.push_back(std::move(block));
    }
    return facts;
}

// A10: each connector to the edge of the block it shares the most signal nets with (left when that block is
// in the first half of the order, or none), each column in the order of the blocks they lead to, then by
// reference.
// NOLINTBEGIN(bugprone-easily-swappable-parameters): connectors, then the order, named at the one call.
std::pair<Column, Column> ConnectorColumns(const std::vector<const BlockFacts*>& connectors,
                                           const std::vector<const BlockFacts*>& order)
{
    Column left;
    Column right;
    for (const BlockFacts* connector : connectors) {
        std::optional<std::size_t> leadsTo;
        std::int32_t most = 0;
        for (std::size_t index = 0; index < order.size(); ++index) {
            const std::int32_t weight = Weight(*connector, *order[index]);
            if (weight > most) {
                most = weight;
                leadsTo = index;
            }
        }
        const std::size_t place = leadsTo.value_or(0);
        (!leadsTo || place * 2 < order.size() ? left : right).emplace_back(connector, place);
    }
    for (Column* column : {&left, &right}) {
        std::ranges::stable_sort(*column, [](const auto& a, const auto& b) {
            return a.second != b.second ? a.second < b.second
                                        : NaturalRefLess(a.first->anchor, b.first->anchor);
        });
    }
    return {std::move(left), std::move(right)};
}
// NOLINTEND(bugprone-easily-swappable-parameters)

} // namespace perfboard::schematic::tidy_detail
