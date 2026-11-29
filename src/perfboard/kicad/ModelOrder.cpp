// License: GPL-3.0-or-later (links KiCad).
//
// ModelOrder (M7-T4): the board's footprints and pads in the order our model holds them (ModelOrder.hpp).

#include "perfboard/kicad/ModelOrder.hpp"

#include "perfboard/core/NaturalOrder.hpp"

#include <algorithm>
#include <board.h>
#include <footprint.h>
#include <pad.h>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::kicad {

std::vector<FOOTPRINT*> SortedFootprints(BOARD& board)
{
    std::vector<FOOTPRINT*> footprints(board.Footprints().begin(), board.Footprints().end());
    std::ranges::sort(footprints,
                      [](const FOOTPRINT* a, const FOOTPRINT* b) { return a->m_Uuid < b->m_Uuid; });
    return footprints;
}

// Pad numbers are converted once each, not in every comparison (a model refresh sorts a part's pads each
// time).
std::vector<const PAD*> SortedPads(const FOOTPRINT& footprint)
{
    std::vector<std::pair<std::string, const PAD*>> numbered;
    numbered.reserve(footprint.Pads().size());
    for (const PAD* pad : footprint.Pads()) {
        numbered.emplace_back(pad->GetNumber().utf8_string(), pad);
    }
    std::ranges::sort(numbered, [](const auto& a, const auto& b) {
        if (a.first != b.first) {
            return core::NaturalLess(a.first, b.first);
        }
        return a.second->m_Uuid < b.second->m_Uuid;
    });
    std::vector<const PAD*> pads;
    pads.reserve(numbered.size());
    for (const auto& [number, pad] : numbered) {
        pads.push_back(pad);
    }
    return pads;
}

std::vector<const PAD*> PadsInModelOrder(BOARD& board)
{
    std::vector<const PAD*> pads;
    for (const FOOTPRINT* footprint : SortedFootprints(board)) {
        const std::vector<const PAD*> sorted = SortedPads(*footprint);
        pads.insert(pads.end(), sorted.begin(), sorted.end());
    }
    return pads;
}

} // namespace perfboard::kicad
