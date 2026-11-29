// TidyBlockOrder: which blocks a page has and where each goes in A11's order (M8b2-T6a-1, T2.9 A10, A11
// points 1 and 2): the blocks' facts, the order of the chips' blocks, the connectors' columns and a
// connector's mirroring. Shared by the layout's files, used nowhere else (not API). TidyPage.cpp places what
// this orders.
#pragma once

#include "perfboard/schematic/TidyBlocks.hpp"

#include <cstddef>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::schematic::tidy_detail {

// One block before it is built: its anchor, its small parts, the signal nets of all of them, the anchor's pin
// count.
struct BlockFacts
{
    std::string anchor;
    std::vector<const SmallPart*> members;
    std::set<std::string> signalNets;
    std::size_t pins = 0;
};

// A column of connector blocks: each with its place in the order of the block it leads to.
using Column = std::vector<std::pair<const BlockFacts*, std::size_t>>;

// The blocks of the sheet (A8): each anchor with the small parts whose home it is.
[[nodiscard]] std::vector<BlockFacts> FactsOfBlocks(const SheetInputs& inputs);
// A11 point 1: the order of the blocks whose anchor is not a connector.
[[nodiscard]] std::vector<const BlockFacts*> OrderBlocks(const std::vector<const BlockFacts*>& blocks);
// A10: each connector to the left or the right column, each column in the order of the blocks they lead to.
[[nodiscard]] std::pair<Column, Column> ConnectorColumns(const std::vector<const BlockFacts*>& connectors,
                                                         const std::vector<const BlockFacts*>& order);
// A10: a connector is mirrored when its other side then faces the page's inside with more pins.
[[nodiscard]] SymbolTurn ConnectorTurn(const SheetInputs& inputs, const std::string& anchor,
                                       bool isLeftColumn);

} // namespace perfboard::schematic::tidy_detail
