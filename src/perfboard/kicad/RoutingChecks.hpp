// RoutingChecks: what RestoreRouting (D1-T12) checks before it touches the board, and the redo record it
// gives back. Every check reads the board and the record only, so a restore is all-or-nothing: a record that
// fails any of them changes nothing (BoardEditor.hpp, RestoreRouting).
//
// Internal: includes KiCad headers, so only this library's own .cpp files may include it.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/ZoneFills.hpp"

#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

// KiCad's classes, under KiCad's names (not ours, so our naming rule doesn't apply).
class BOARD;
class BOARD_CONNECTED_ITEM; // NOLINT(readability-identifier-naming): KiCad's class name
class BOARD_ITEM;           // NOLINT(readability-identifier-naming): KiCad's class name
class EDA_GROUP;            // NOLINT(readability-identifier-naming): KiCad's class name
class PCB_TRACK;            // NOLINT(readability-identifier-naming): KiCad's class name

namespace perfboard::kicad::routing {

// The plain-data form of saved zone-layer overrides, for a RoutingRecord.
[[nodiscard]] std::vector<ZoneOverrideRecord> OverrideRecords(const std::vector<ZoneOverrideSnapshot>& saved);

// Every generator's and group's direct members, member IDs sorted (the membership is a set). KiCad's file
// writers skip an empty group or an empty tuning-pattern generator (pcb_writer_v10.cpp, "ghost tuning
// patterns"), so a session that strips a tuning pattern of its tracks also takes the generator out of the
// board's text, and the members' own texts carry no membership back: the undo links them again
// (BACKLOG B147).
[[nodiscard]] std::vector<GeneratorMembership> SaveGeneratorMembers(BOARD& board);

// The checks, in RestoreRouting's order. Each throws core::EngineException and changes nothing.
// 1: everything the record takes OFF the board is on it, once, and is a track, arc or via. Returns them by
// ID.
[[nodiscard]] std::map<std::string, PCB_TRACK*> CheckCreatedItems(BOARD& board, const RoutingRecord& record);
// 2: everything the record puts BACK is off the board, once. Returns their IDs.
[[nodiscard]] std::set<std::string> CheckRemovedItems(BOARD& board, const RoutingRecord& record);
// (3 is RemakeItems, RoutingText.hpp: every text parses.)
// 4: the tracks add up: what is on the board, less what goes off, plus what comes back, is the record's
// "before" list, as multisets (identical tracks repeat on a board: the multichannel demo has copies).
void CheckTrackMultiset(BOARD& board, const RoutingRecord& record,
                        const std::map<std::string, PCB_TRACK*>& created);
// 5: every recorded net change names an item that stays and a net the board has. Returns the items in the
// record's order (nullptr for the created ones: their nets go off the board with them).
[[nodiscard]] std::vector<BOARD_CONNECTED_ITEM*>
CheckNetChanges(BOARD& board, const RoutingRecord& record, const std::map<std::string, PCB_TRACK*>& created);
// 6: every zone-layer override is on a copper layer and names a pad or via that is here, or a via that comes
// back (`remade`, RemakeItems; BACKLOG B8). Checked here, so ApplyZoneOverrides can't fail after the commits.
[[nodiscard]] std::vector<ZoneOverrideSnapshot>
CheckOverrides(BOARD& board, const RoutingRecord& record, const std::map<std::string, PCB_TRACK*>& created,
               const std::vector<std::unique_ptr<PCB_TRACK>>& remade);
// 7: the record's "after" fills are the board's fills now.
void CheckEntryFills(const std::vector<ZoneLayerDigest>& digestsAtEntry, const RoutingRecord& record);
// 8: the saved fills name zones that are still on the board.
void CheckSavedFillZones(BOARD& board, const RoutingRecord& record);

// A group (as a board item, for the commit, and as KiCad's group type) and the members it gets back.
struct MemberLink
{
    BOARD_ITEM* item = nullptr;
    EDA_GROUP* group = nullptr;
    const GeneratorMembership* membership = nullptr;
};

// 9: every recorded group is on the board and is a group or a generator, and each member is here or comes
// back in the main commit.
[[nodiscard]] std::vector<MemberLink> CheckMemberships(BOARD& board, const RoutingRecord& record,
                                                       const std::set<std::string>& removedIds);

// What a restore captures before it changes anything, for the redo record it gives back (ADR-0012). The
// memberships come from the routed state: the main commit takes items off, and its push unlinks them from
// their groups (board_commit.cpp), so this list is what the redo puts back.
struct EntryState
{
    std::vector<GeneratorMembership> members;    // every group's direct members, as they are now
    std::vector<std::string> trackOrder;         // every track, arc and via ID, in board order
    std::vector<ZoneOverrideSnapshot> overrides; // every pad's and via's override, as they are now
    std::vector<ZoneLayerDigest> fillDigests;    // what the fills are now (the redo's digests)
    std::shared_ptr<SavedZoneFills> fills;       // the routed state's fill polygons, for a later undo
    std::vector<RoutingItem> takenOff;           // the created items' texts, as they are now
};

[[nodiscard]] EntryState CaptureEntryState(BOARD& board, const RoutingRecord& record,
                                           const std::map<std::string, PCB_TRACK*>& created);

// An item and the net it must end the restore with: the one it had before the edit (BACKLOG B491). The main
// commit puts the board's items back while the edit's own fills are still on it, and KiCad's push gives an
// item the net of the copper it touches when no pad decides otherwise (connectivity_algo.cpp,
// propagateConnections): a via with no track, back where the edit's refill poured another net, takes that
// net. The restore puts each such net back once the fills are back.
struct ItemNet
{
    BOARD_CONNECTED_ITEM* item = nullptr; // never null; on the board from the main commit on
    std::int32_t netCode = 0;
};

// Each of `remade` (RemakeItems) with the net its text gives it (the net it had when the edit took it off),
// before the main commit stages them.
[[nodiscard]] std::vector<ItemNet> RemadeNets(const std::vector<std::unique_ptr<PCB_TRACK>>& remade);

// The nets the restore must leave, each item once, the first claim winning: the record's net changes (an
// item's oldest change, as SwapTracks undoes them newest first), then the re-made items (`remadeNets`), then
// each item KiCad re-netted in the main commit (`changedInMainCommit`: the net it had just before, which the
// edit never changed, or the record would list it).
// NOLINTBEGIN(bugprone-easily-swappable-parameters): the re-made items, then the main commit's, as named
[[nodiscard]] std::vector<ItemNet> NetsToKeep(const RoutingRecord& record,
                                              const std::vector<BOARD_CONNECTED_ITEM*>& netItems,
                                              const std::vector<ItemNet>& remadeNets,
                                              const std::vector<ItemNet>& changedInMainCommit);
// NOLINTEND(bugprone-easily-swappable-parameters)

// How exact the restore was (nets, overrides, fills; all 0 when exact), with the redo record's
// `fillDigestsAfter` and the board's track order after the restore filled in. A net not restored is an item
// of the record's net changes whose net is not its old one; an item of `keep` (NetsToKeep) whose net is not
// the one it must end with; or an item outside `keep` that KiCad re-netted in the last push
// (`changedInFinalPush`): once every net is back, that push must change none.
// NOLINTBEGIN(bugprone-easily-swappable-parameters): the nets to keep, then the last push's, as named
void CountExactness(BOARD& board, const RoutingRecord& record,
                    const std::vector<BOARD_CONNECTED_ITEM*>& netItems, const std::vector<ItemNet>& keep,
                    const std::vector<ItemNet>& changedInFinalPush, RoutingResult& result);
// NOLINTEND(bugprone-easily-swappable-parameters)

// The redo record: the exact inverse of `record`. `entry` is the routed state; `netChanges` are this undo's
// net moves (ours first, then KiCad's own, in the order they came).
[[nodiscard]] RoutingRecord RedoRecord(const RoutingRecord& record, const EntryState& entry,
                                       const std::vector<NetChange>& netChanges);

} // namespace perfboard::kicad::routing
