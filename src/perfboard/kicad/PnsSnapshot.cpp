// License: GPL-3.0-or-later (links KiCad).
//
// PnsSnapshot (M7-T12c): a copy of the drawing in PNS's copy of the board, and putting it back.
// PnsSnapshot.hpp says what and why.

#include "perfboard/kicad/PnsSnapshot.hpp"

#include "perfboard/core/Contracts.hpp"

#include <algorithm>
#include <board.h>
#include <iterator>
#include <memory>
#include <netinfo.h>
#include <pns_arc.h>
#include <pns_item.h>
#include <pns_node.h>
#include <pns_segment.h>
#include <pns_via.h>
#include <set>
#include <span>
#include <utility>
#include <vector>

namespace perfboard::kicad {

namespace {

constexpr int k_copperKinds = PNS::ITEM::SEGMENT_T | PNS::ITEM::ARC_T | PNS::ITEM::VIA_T;

bool IsDrawn(const PNS::ITEM& item)
{
    return !item.IsVirtual() && item.Parent() == nullptr;
}

// The drawn items of one net in `world`, added to `items`.
void AddDrawn(PNS::NODE& world, NETINFO_ITEM* net, std::vector<PNS::ITEM*>& items)
{
    // Only gathered here; the caller sorts them, so the set's address order doesn't count.
    std::set<PNS::ITEM*> found;
    world.AllItemsInNet(net, found, k_copperKinds);
    std::ranges::copy_if(found, std::back_inserter(items),
                         [](const PNS::ITEM* item) { return IsDrawn(*item); });
}

// The drawn items of `nets`, in the order PNS made them.
std::vector<PNS::ITEM*> DrawnOf(PNS::NODE& world, const std::span<NETINFO_ITEM* const> nets)
{
    std::vector<PNS::ITEM*> items;
    for (NETINFO_ITEM* net : nets) {
        AddDrawn(world, net, items);
    }
    std::ranges::sort(items, PNS::ITEM_SERIAL_LESS());
    return items;
}

// Every net of the board but "no net" (net code 0).
std::vector<NETINFO_ITEM*> BoardNets(const BOARD& board)
{
    std::vector<NETINFO_ITEM*> nets;
    for (NETINFO_ITEM* net : board.GetNetInfo()) {
        if (net->GetNetCode() > 0) {
            nets.push_back(net);
        }
    }
    return nets;
}

// Takes `items` out of `world` (each a segment, arc or via), in their order.
void TakeOut(PNS::NODE& world, const std::vector<PNS::ITEM*>& items)
{
    for (PNS::ITEM* item : items) {
        world.Remove(item);
    }
}

} // namespace

std::vector<std::unique_ptr<PNS::ITEM>> CopyDrawn(PNS::NODE& world, const BOARD& board)
{
    std::vector<std::unique_ptr<PNS::ITEM>> copies;
    for (const PNS::ITEM* item : DrawnOf(world, BoardNets(board))) {
        copies.emplace_back(item->Clone());
    }
    return copies;
}

// NOLINTBEGIN(cppcoreguidelines-pro-type-static-cast-downcast): the kind is checked first, as KiCad does.
void PutBackDrawn(PNS::NODE& world, const BOARD& board, std::vector<std::unique_ptr<PNS::ITEM>> saved)
{
    TakeOut(world, DrawnOf(world, BoardNets(board)));
    // Redundant segments and arcs are allowed back: they were in the copy, so they are put back as they were.
    constexpr bool k_isRedundantAllowed = true;
    for (std::unique_ptr<PNS::ITEM>& item : saved) {
        // KiCad refuses a track of no length; a saved one never is, but a refusal would put the drawing back
        // short, so it stops loudly.
        switch (item->Kind()) {
        case PNS::ITEM::SEGMENT_T: {
            const bool isAdded =
                world.Add(std::unique_ptr<PNS::SEGMENT>(static_cast<PNS::SEGMENT*>(item.release())),
                          k_isRedundantAllowed);
            PB_ASSERT_ALWAYS(isAdded, "PutBackDrawn: a saved track wasn't put back");
            break;
        }
        case PNS::ITEM::ARC_T: {
            const bool isAdded = world.Add(std::unique_ptr<PNS::ARC>(static_cast<PNS::ARC*>(item.release())),
                                           k_isRedundantAllowed);
            PB_ASSERT_ALWAYS(isAdded, "PutBackDrawn: a saved arc wasn't put back");
            break;
        }
        case PNS::ITEM::VIA_T:
            world.Add(std::unique_ptr<PNS::VIA>(static_cast<PNS::VIA*>(item.release())));
            break;
        default:
            // CopyDrawn copies only these three kinds; any other would leave the drawing put back short.
            PB_ASSERT_ALWAYS(false, "PutBackDrawn: an item that isn't a track, arc or via");
        }
    }
}
// NOLINTEND(cppcoreguidelines-pro-type-static-cast-downcast)

} // namespace perfboard::kicad
