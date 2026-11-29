// PnsCopyItems (internal, M7b-T7): a copy of a board in KiCad's push-and-shove router (PNS), made as
// DetailRouter makes its own (SyncWorld on our screen-free interface) but into a branch of an empty copy, so
// every item it made can be listed, in the order PNS made them (NODE::GetUpdatedItems, KiCad patch 0009). The
// walls' reader and its check use it.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/KicadErrorText.hpp"
#include "perfboard/kicad/PnsHeadless.hpp"

#include <ki_exception.h>
#include <pns_item.h>
#include <pns_node.h>
#include <vector>

class BOARD;

namespace perfboard::kicad {

class PnsCopyItems
{
public:
    // Throws core::EngineException k_Internal if KiCad fails to copy the board.
    explicit PnsCopyItems(BOARD& board) : m_copy(m_root.Branch())
    {
        m_iface.SetBoard(&board);
        try {
            m_iface.SyncWorld(m_copy);
        } catch (const IO_ERROR& error) {
            m_root.KillChildren();
            throw core::EngineException(core::ErrorCode::k_Internal,
                                        "KiCad's router failed to copy the board: " + KicadErrorText(error));
        }
        PNS::NODE::ITEM_VECTOR removed;
        m_copy->GetUpdatedItems(removed, m_items);
    }

    ~PnsCopyItems() { m_root.KillChildren(); }

    PnsCopyItems(const PnsCopyItems&) = delete;
    PnsCopyItems& operator=(const PnsCopyItems&) = delete;
    PnsCopyItems(PnsCopyItems&&) = delete;
    PnsCopyItems& operator=(PnsCopyItems&&) = delete;

    // Every item of the copy, in the order PNS made them.
    [[nodiscard]] const std::vector<PNS::ITEM*>& GetItemsConst() const noexcept { return m_items; }
    [[nodiscard]] ScreenFreeIface& GetIface() noexcept { return m_iface; }
    // The copy's rules (KiCad's rule resolver, set by SyncWorld): never null.
    [[nodiscard]] PNS::RULE_RESOLVER* GetRuleResolver() const noexcept { return m_copy->GetRuleResolver(); }

private:
    ScreenFreeIface m_iface; // first: the copy's rule resolver is the interface's, so it goes last
    PNS::NODE m_root;
    PNS::NODE* m_copy = nullptr; // m_root's child
    std::vector<PNS::ITEM*> m_items;
};

} // namespace perfboard::kicad
