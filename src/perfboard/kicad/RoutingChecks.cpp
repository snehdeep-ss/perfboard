// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/RoutingChecks.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/KicadIds.hpp"
#include "perfboard/kicad/RoutingText.hpp"

#include <algorithm>
#include <board.h>
#include <layer_ids.h>
#include <pad.h>
#include <pcb_generator.h>
#include <pcb_group.h>
#include <pcb_track.h>
#include <utility>
#include <zone.h>

namespace perfboard::kicad::routing {

namespace {

// How many zone+layer fill digests differ between `have` and `want`, in order; a missing or extra one counts.
std::int64_t CountDigestDiffs(const std::vector<ZoneLayerDigest>& have,
                              const std::vector<ZoneLayerDigest>& want)
{
    const std::size_t common = std::min(have.size(), want.size());
    std::int64_t mismatches = 0;
    for (std::size_t i = 0; i < common; ++i) {
        if (!(have[i] == want[i])) {
            ++mismatches;
        }
    }
    return mismatches + static_cast<std::int64_t>((have.size() - common) + (want.size() - common));
}

// Whether `have` and `want` hold the same IDs the same number of times (identical tracks repeat on a board:
// the multichannel demo has copies).
// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): same type by design (a multiset compare).
bool SameMultiset(const std::vector<std::string>& have, const std::vector<std::string>& want)
{
    std::map<std::string, int> counts;
    for (const std::string& id : want) {
        --counts[id];
    }
    for (const std::string& id : have) {
        ++counts[id];
    }
    return std::all_of(counts.begin(), counts.end(), [](const auto& entry) { return entry.second == 0; });
}

// How many of `want`'s zone-layer overrides the board's pads and vias differ from (an item gone counts). Pads
// and vias are told apart by Type(), never as "not a pad, so a via".
std::int64_t CountOverrideDiffs(BOARD& board, const std::vector<ZoneOverrideRecord>& want)
{
    // KiCad's own idiom: type checked with Type(), then static_cast (CODING_STANDARD §9.1).
    // NOLINTBEGIN(cppcoreguidelines-pro-type-static-cast-downcast): types checked as KiCad does.
    std::int64_t mismatches = 0;
    for (const ZoneOverrideRecord& entry : want) {
        BOARD_ITEM* item = board.ResolveItem(IdOf(entry.itemId), true);
        if (item == nullptr) {
            ++mismatches;
            continue;
        }
        switch (item->Type()) {
        case PCB_PAD_T:
            if (static_cast<std::int32_t>(static_cast<PAD*>(item)->GetZoneLayerOverride(
                    static_cast<PCB_LAYER_ID>(entry.layer))) != entry.value) {
                ++mismatches;
            }
            break;
        case PCB_VIA_T:
            if (static_cast<std::int32_t>(static_cast<PCB_VIA*>(item)->GetZoneLayerOverride(
                    static_cast<PCB_LAYER_ID>(entry.layer))) != entry.value) {
                ++mismatches;
            }
            break;
        default:
            ++mismatches;
            break;
        }
    }
    return mismatches;
    // NOLINTEND(cppcoreguidelines-pro-type-static-cast-downcast)
}

} // namespace

std::vector<ZoneOverrideRecord> OverrideRecords(const std::vector<ZoneOverrideSnapshot>& saved)
{
    std::vector<ZoneOverrideRecord> records;
    records.reserve(saved.size());
    for (const ZoneOverrideSnapshot& snapshot : saved) {
        records.push_back({snapshot.itemId, static_cast<std::int32_t>(snapshot.layer),
                           static_cast<std::int32_t>(snapshot.value)});
    }
    return records;
}

std::vector<GeneratorMembership> SaveGeneratorMembers(BOARD& board)
{
    std::vector<GeneratorMembership> saved;
    std::map<std::string, EDA_GROUP*> groups; // keyed by ID text; both maps iterate deterministically
    for (PCB_GENERATOR* generator : board.Generators()) {
        if (generator == nullptr) {
            continue;
        }
        const std::string id = IdText(generator->m_Uuid);
        PB_ASSERT_ALWAYS(!groups.contains(id), "no generator ID twice over");
        groups.emplace(id, generator);
    }
    for (PCB_GROUP* group : board.Groups()) {
        if (group == nullptr) {
            continue;
        }
        const std::string id = IdText(group->m_Uuid);
        PB_ASSERT_ALWAYS(!groups.contains(id), "no group ID twice over");
        groups.emplace(id, group);
    }
    for (const auto& [id, group] : groups) {
        std::vector<std::string> memberIds;
        memberIds.reserve(group->GetItems().size());
        for (EDA_ITEM* member : group->GetItems()) {
            memberIds.push_back(IdText(member->m_Uuid));
        }
        std::sort(memberIds.begin(), memberIds.end());
        if (!memberIds.empty()) {
            saved.push_back({id, std::move(memberIds)});
        }
    }
    return saved;
}

std::map<std::string, PCB_TRACK*> CheckCreatedItems(BOARD& board, const RoutingRecord& record)
{
    std::map<std::string, PCB_TRACK*> created;
    for (const RoutingItem& item : record.created) {
        if (!created.emplace(item.id, nullptr).second) {
            throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                        "item " + item.id + " twice in the record");
        }
        BOARD_ITEM* found = board.ResolveItem(IdOf(item.id), true);
        if (found == nullptr) {
            throw core::EngineException(core::ErrorCode::k_Conflict,
                                        "item " + item.id + " is gone, but the record takes it off");
        }
        if (found->Type() != PCB_TRACE_T && found->Type() != PCB_ARC_T && found->Type() != PCB_VIA_T) {
            throw core::EngineException(core::ErrorCode::k_Conflict,
                                        "item " + item.id + " is no track, arc or via");
        }
        // KiCad's own idiom: type checked with Type(), then static_cast (CODING_STANDARD §9.1).
        created[item.id] =
            static_cast<PCB_TRACK*>(found); // NOLINT(cppcoreguidelines-pro-type-static-cast-downcast)
    }
    return created;
}

std::set<std::string> CheckRemovedItems(BOARD& board, const RoutingRecord& record)
{
    std::set<std::string> ids;
    for (const RoutingItem& item : record.removed) {
        if (board.ResolveItem(IdOf(item.id), true) != nullptr) {
            throw core::EngineException(core::ErrorCode::k_Conflict,
                                        "item " + item.id + " is on the board, but the record put it off");
        }
        if (!ids.insert(item.id).second) {
            throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                        "item " + item.id + " twice in the record");
        }
    }
    return ids;
}

void CheckTrackMultiset(BOARD& board, const RoutingRecord& record,
                        const std::map<std::string, PCB_TRACK*>& created)
{
    std::vector<std::string> have;
    have.reserve(board.Tracks().size() + record.removed.size());
    for (PCB_TRACK* track : board.Tracks()) {
        const std::string id = IdText(track->m_Uuid);
        if (!created.contains(id)) {
            have.push_back(id);
        }
    }
    for (const RoutingItem& item : record.removed) {
        have.push_back(item.id);
    }
    if (!SameMultiset(have, record.trackOrderBefore)) {
        throw core::EngineException(core::ErrorCode::k_Conflict, "the board's tracks don't match the record");
    }
}

std::vector<BOARD_CONNECTED_ITEM*> CheckNetChanges(BOARD& board, const RoutingRecord& record,
                                                   const std::map<std::string, PCB_TRACK*>& created)
{
    std::vector<BOARD_CONNECTED_ITEM*> netItems(record.netChanges.size(), nullptr);
    for (std::size_t i = 0; i < record.netChanges.size(); ++i) {
        const NetChange& change = record.netChanges[i];
        if (created.contains(change.itemId)) {
            continue;
        }
        BOARD_ITEM* found = board.ResolveItem(IdOf(change.itemId), true);
        if (found == nullptr || !found->IsConnected()) {
            throw core::EngineException(core::ErrorCode::k_NotFound,
                                        "no connected item with ID " + change.itemId);
        }
        if (board.FindNet(change.oldNetCode) == nullptr) { // SetNetCode would leave the item no net
            throw core::EngineException(core::ErrorCode::k_NotFound, "item " + change.itemId + ": no net " +
                                                                         std::to_string(change.oldNetCode));
        }
        // KiCad's own idiom: type checked with Type(), then static_cast (CODING_STANDARD §9.1).
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast)
        netItems[i] = static_cast<BOARD_CONNECTED_ITEM*>(found);
    }
    return netItems;
}

std::vector<ZoneOverrideSnapshot> CheckOverrides(BOARD& board, const RoutingRecord& record,
                                                 const std::map<std::string, PCB_TRACK*>& created,
                                                 const std::vector<std::unique_ptr<PCB_TRACK>>& remade)
{
    std::map<std::string, const PCB_TRACK*> comingBack;
    for (const std::unique_ptr<PCB_TRACK>& made : remade) {
        comingBack.emplace(IdText(made->m_Uuid), made.get());
    }
    std::vector<ZoneOverrideSnapshot> apply;
    apply.reserve(record.zoneOverridesBefore.size());
    for (const ZoneOverrideRecord& entry : record.zoneOverridesBefore) {
        if (created.contains(entry.itemId)) {
            throw core::EngineException(core::ErrorCode::k_Conflict,
                                        "item " + entry.itemId +
                                            " is in the record twice: its override and its item");
        }
        if (!IsCopperLayer(entry.layer)) {
            throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                        "item " + entry.itemId + ": an override on layer " +
                                            std::to_string(entry.layer) + ", which is no copper layer");
        }
        BOARD_ITEM* found = board.ResolveItem(IdOf(entry.itemId), true);
        if (found != nullptr && found->Type() != PCB_PAD_T && found->Type() != PCB_VIA_T) {
            throw core::EngineException(core::ErrorCode::k_Conflict,
                                        "item " + entry.itemId + " has an override but is no pad and no via");
        }
        if (found == nullptr) {
            const auto back = comingBack.find(entry.itemId);
            if (back == comingBack.end()) {
                throw core::EngineException(core::ErrorCode::k_NotFound, "no item with ID " + entry.itemId);
            }
            if (back->second->Type() != PCB_VIA_T) {
                throw core::EngineException(core::ErrorCode::k_Conflict,
                                            "item " + entry.itemId +
                                                " has an override but comes back as no via");
            }
        }
        apply.push_back({found, entry.itemId, static_cast<PCB_LAYER_ID>(entry.layer),
                         static_cast<ZONE_LAYER_OVERRIDE>(entry.value)});
    }
    return apply;
}

void CheckEntryFills(const std::vector<ZoneLayerDigest>& digestsAtEntry, const RoutingRecord& record)
{
    if (CountDigestDiffs(digestsAtEntry, record.fillDigestsAfter) > 0) {
        throw core::EngineException(core::ErrorCode::k_Conflict,
                                    "the board's zone fills don't match the record");
    }
}

void CheckSavedFillZones(BOARD& board, const RoutingRecord& record)
{
    if (record.fillsBefore == nullptr) {
        return;
    }
    for (const ZoneFillSnapshot& snapshot : record.fillsBefore->zones) {
        if (board.ResolveItem(IdOf(snapshot.zoneId), true) != snapshot.zone) {
            throw core::EngineException(core::ErrorCode::k_Conflict,
                                        "the record's saved fills name a zone that is not here (" +
                                            snapshot.zoneId + ")");
        }
    }
}

std::vector<MemberLink> CheckMemberships(BOARD& board, const RoutingRecord& record,
                                         const std::set<std::string>& removedIds)
{
    std::vector<MemberLink> links;
    links.reserve(record.generatorMembersBefore.size());
    for (const GeneratorMembership& entry : record.generatorMembersBefore) {
        BOARD_ITEM* group = board.ResolveItem(IdOf(entry.generatorId), true);
        if (group == nullptr) {
            throw core::EngineException(core::ErrorCode::k_NotFound, "no group with ID " + entry.generatorId);
        }
        if (group->Type() != PCB_GENERATOR_T && group->Type() != PCB_GROUP_T) {
            throw core::EngineException(core::ErrorCode::k_Conflict,
                                        "ID " + entry.generatorId + " is no generator or group");
        }
        for (const std::string& memberId : entry.memberIds) {
            BOARD_ITEM* member = board.ResolveItem(IdOf(memberId), true);
            if (member == nullptr && !removedIds.contains(memberId)) {
                throw core::EngineException(core::ErrorCode::k_NotFound,
                                            "group " + entry.generatorId + ": no item with ID " + memberId);
            }
        }
        // KiCad's own idiom: type checked with Type(), then static_cast (CODING_STANDARD §9.1).
        // NOLINTBEGIN(cppcoreguidelines-pro-type-static-cast-downcast)
        EDA_GROUP* groupAsGroup = group->Type() == PCB_GENERATOR_T
                                      ? static_cast<EDA_GROUP*>(static_cast<PCB_GENERATOR*>(group))
                                      : static_cast<EDA_GROUP*>(static_cast<PCB_GROUP*>(group));
        // NOLINTEND(cppcoreguidelines-pro-type-static-cast-downcast)
        links.push_back({group, groupAsGroup, &entry});
    }
    return links;
}

EntryState CaptureEntryState(BOARD& board, const RoutingRecord& record,
                             const std::map<std::string, PCB_TRACK*>& created)
{
    EntryState state;
    state.members = SaveGeneratorMembers(board);
    state.trackOrder = TrackOrderIds(board);
    state.overrides = SaveZoneOverrides(board);
    state.fills = std::make_shared<SavedZoneFills>(SaveZoneFills(board));
    state.fillDigests = ZoneFillDigests(*state.fills);
    std::vector<BOARD_ITEM*> takingOff;
    takingOff.reserve(created.size());
    for (const RoutingItem& item : record.created) {
        takingOff.push_back(created.at(item.id));
    }
    state.takenOff = CaptureItems(takingOff); // their texts, as they are now
    return state;
}

std::vector<ItemNet> RemadeNets(const std::vector<std::unique_ptr<PCB_TRACK>>& remade)
{
    std::vector<ItemNet> nets;
    nets.reserve(remade.size());
    for (const std::unique_ptr<PCB_TRACK>& made : remade) {
        nets.push_back({made.get(), made->GetNetCode()});
    }
    return nets;
}

// NOLINTBEGIN(bugprone-easily-swappable-parameters): the re-made items, then the main commit's, as named
std::vector<ItemNet> NetsToKeep(const RoutingRecord& record,
                                const std::vector<BOARD_CONNECTED_ITEM*>& netItems,
                                const std::vector<ItemNet>& remadeNets,
                                const std::vector<ItemNet>& changedInMainCommit)
// NOLINTEND(bugprone-easily-swappable-parameters)
{
    std::vector<ItemNet> keep;
    std::set<const BOARD_CONNECTED_ITEM*> claimed;
    const auto claim = [&](BOARD_CONNECTED_ITEM* item, const std::int32_t netCode) {
        if (item != nullptr && claimed.insert(item).second) {
            keep.push_back({item, netCode});
        }
    };
    for (std::size_t i = 0; i < netItems.size(); ++i) {
        claim(netItems[i], record.netChanges[i].oldNetCode);
    }
    for (const ItemNet& remade : remadeNets) {
        claim(remade.item, remade.netCode);
    }
    for (const ItemNet& changed : changedInMainCommit) {
        claim(changed.item, changed.netCode);
    }
    return keep;
}

// NOLINTBEGIN(bugprone-easily-swappable-parameters): the nets to keep, then the last push's, as named
void CountExactness(BOARD& board, const RoutingRecord& record,
                    const std::vector<BOARD_CONNECTED_ITEM*>& netItems, const std::vector<ItemNet>& keep,
                    const std::vector<ItemNet>& changedInFinalPush, RoutingResult& result)
// NOLINTEND(bugprone-easily-swappable-parameters)
{
    for (std::size_t i = 0; i < netItems.size(); ++i) {
        if (netItems[i] != nullptr && netItems[i]->GetNetCode() != record.netChanges[i].oldNetCode) {
            ++result.netsNotRestored;
        }
    }
    // The record's own items were counted above, each change once, as before B491.
    const std::set<const BOARD_CONNECTED_ITEM*> recorded(netItems.begin(), netItems.end());
    std::set<const BOARD_CONNECTED_ITEM*> kept;
    for (const ItemNet& entry : keep) {
        kept.insert(entry.item);
        if (!recorded.contains(entry.item) && entry.item->GetNetCode() != entry.netCode) {
            ++result.netsNotRestored;
        }
    }
    std::set<const BOARD_CONNECTED_ITEM*> moved; // each item once, however often the push changed it
    for (const ItemNet& changed : changedInFinalPush) {
        if (!kept.contains(changed.item) && moved.insert(changed.item).second) {
            ++result.netsNotRestored;
        }
    }
    result.overrideMismatches = CountOverrideDiffs(board, record.zoneOverridesBefore);
    result.trackOrderAfter = TrackOrderIds(board);
    const SavedZoneFills fillsNow = SaveZoneFills(board);
    result.record.fillDigestsAfter = ZoneFillDigests(fillsNow);
    result.fillDigestMismatches = CountDigestDiffs(result.record.fillDigestsAfter, record.fillDigestsBefore);
}

RoutingRecord RedoRecord(const RoutingRecord& record, const EntryState& entry,
                         const std::vector<NetChange>& netChanges)
{
    RoutingRecord redo;
    redo.created = record.removed; // the re-made items, with their texts unchanged
    redo.removed = entry.takenOff;
    redo.trackOrderBefore = entry.trackOrder;
    redo.fillDigestsBefore = entry.fillDigests;
    redo.zoneOverridesBefore = OverrideRecords(entry.overrides);
    redo.generatorMembersBefore = entry.members;
    redo.fillsBefore = entry.fills;
    redo.fillsBeforeBytes = entry.fills ? SavedFillBytes(*entry.fills) : 0;
    redo.netChanges = netChanges;
    return redo;
}

} // namespace perfboard::kicad::routing
