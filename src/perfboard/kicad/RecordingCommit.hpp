// RecordingCommit: a BOARD_COMMIT that keeps what a journal needs out of one Push:
// - the nets KiCad changed by itself (for exact undo, ADR-0012): when connectivity is rebuilt, KiCad
//   gives floating tracks and vias the net of what they now touch: it stages the item into the commit
//   and then changes its net (CN_CONNECTIVITY_ALGO::propagateConnections, connectivity_algo.cpp; and, by
//   patch 0006, searchConnections when a via left touching only a zone takes the zone's net: B241).
//   With SKIP_UNDO (ADR-0011) those entries are thrown away, so this commit keeps each such item and
//   the net it had when KiCad staged it. Undo puts those nets back (ADR-0012). KiCad stages them in its
//   connectivity's item order, which a full rebuild of the connectivity (every DRC runs one) changes, so
//   the list is sorted by item ID after Push: the same edit then gives the same journal entry, with or
//   without a DRC before it (B173). Each item is staged once per commit, so the order doesn't change the
//   nets undo puts back.
// - the items the commit stages for adding or removing (the routing import stages both, D1-T12).
// - a caller-set ID maker: when set, every item staged for adding gets the ID the maker returns
//   BEFORE the base class records the entry. The routing import arms it, so every created item gets
//   an engine ID (a name-derived KIID, ADR-0016 point 8) instead of one drawn from KiCad's seeded ID
//   generator: a DRC between edits, or a previous route, would else shift every later ID (B10).
//
// Limit of the added and removed lists: KiCad cancels an add and a remove of the same item within one commit
// without telling makeEntry (commit.cpp, Stage), so the lists can name an item that isn't pushed. No caller
// stages both for one item; whoever frees the removed items checks each is off the board first.
//
// Limit: it only sees items KiCad stages for the FIRST time during Push. An item we staged ourselves
// is not staged again (commit.cpp:125-127), so its net change is not seen here; BoardEditor checks
// those items itself after Push.
//
// Internal: includes KiCad headers, so only this library's own .cpp files may include it.
// Overrides keep KiCad's names.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <algorithm>
#include <board_commit.h>
#include <board_connected_item.h>
#include <functional>
#include <utility>
#include <vector>

namespace perfboard::kicad {

// Items whose net KiCad changed by itself during a Push, with the net code each had before.
using NetSideEffects = std::vector<std::pair<BOARD_CONNECTED_ITEM*, int>>;

class RecordingCommit : public BOARD_COMMIT
{
public:
    // Board-editor mode: only then does Push update the ratsnest (ADR-0011).
    explicit RecordingCommit(TOOL_MANAGER* toolManager)
        : BOARD_COMMIT(toolManager, /* aIsBoardEditor */ true, /* aIsFootprintEditor */ false)
    {
    }

    void Push(const wxString& aMessage = wxEmptyString, int aCommitFlags = 0) override
    {
        // Reset the flag even if Push throws.
        struct PushingFlag
        {
            bool& flag;
            explicit PushingFlag(bool& isPushing) : flag(isPushing) { flag = true; }
            ~PushingFlag() { flag = false; }
            PushingFlag(const PushingFlag&) = delete;
            PushingFlag& operator=(const PushingFlag&) = delete;
            PushingFlag(PushingFlag&&) = delete;
            PushingFlag& operator=(PushingFlag&&) = delete;
        };
        const PushingFlag pushing(m_isPushing);
        BOARD_COMMIT::Push(aMessage, aCommitFlags);
        std::sort(m_netSideEffects.begin(), m_netSideEffects.end(),
                  [](const auto& a, const auto& b) { return a.first->m_Uuid < b.first->m_Uuid; });
    }

    // Arms the ID maker for this commit: every item then staged for adding gets `make(id)`. An item is
    // staged only once (board_commit.cpp dedups its change queue), so `make` is called once per item.
    void ArmEngineIds(const std::function<KIID(const BOARD_ITEM&)>& make) { m_idMaker = make; }

    [[nodiscard]] const NetSideEffects& GetNetSideEffectsConst() const { return m_netSideEffects; }
    [[nodiscard]] const std::vector<BOARD_ITEM*>& GetAddedConst() const { return m_added; }
    [[nodiscard]] const std::vector<BOARD_ITEM*>& GetRemovedConst() const { return m_removed; }

protected:
    void makeEntry(EDA_ITEM* aItem, CHANGE_TYPE aType, EDA_ITEM* aCopy, BASE_SCREEN* aScreen) override
    {
        // KiCad's own idiom: type checked with IsBOARD_ITEM() / IsConnected(), then static_cast
        // (CODING_STANDARD §9.1).
        // NOLINTBEGIN(cppcoreguidelines-pro-type-static-cast-downcast): types checked as KiCad does.
        const bool isBoardItem = aItem->IsBOARD_ITEM();
        if (isBoardItem) {
            auto* item = static_cast<BOARD_ITEM*>(aItem);
            if ((aType & CHT_TYPE) == CHT_ADD) {
                if (m_idMaker) {
                    item->SetUuid(m_idMaker(*item)); // sets the board's ID index back in step with us
                }
                m_added.push_back(item);
            } else if ((aType & CHT_TYPE) == CHT_REMOVE) {
                m_removed.push_back(item);
            } else if (m_isPushing && (aType & CHT_TYPE) == CHT_MODIFY && item->IsConnected()) {
                // Only modifications count as net changes: an item KiCad adds or removes during Push is none.
                auto* connected = static_cast<BOARD_CONNECTED_ITEM*>(aItem);
                m_netSideEffects.emplace_back(connected, connected->GetNetCode());
            }
        }
        // NOLINTEND(cppcoreguidelines-pro-type-static-cast-downcast)
        BOARD_COMMIT::makeEntry(aItem, aType, aCopy, aScreen);
    }

private:
    bool m_isPushing = false;
    NetSideEffects m_netSideEffects;
    std::vector<BOARD_ITEM*> m_added;
    std::vector<BOARD_ITEM*> m_removed;
    std::function<KIID(const BOARD_ITEM&)> m_idMaker;
};

} // namespace perfboard::kicad
