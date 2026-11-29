// License: GPL-3.0-or-later (links KiCad).
//
// Over the usual ~400 lines on purpose: one class, and its helpers (snapshots, checks, stale-zone damage)
// only make sense next to it. Moving them out would need another internal header of KiCad types.

#include "perfboard/kicad/BoardEditor.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/FootprintRead.hpp"
#include "perfboard/kicad/KicadErrorText.hpp"
#include "perfboard/kicad/KicadIds.hpp"
#include "perfboard/kicad/RecordingCommit.hpp"
#include "perfboard/kicad/ZoneFills.hpp"

#include <algorithm>
#include <board.h>
#include <chrono>
#include <cmath>
#include <connectivity/connectivity_data.h>
#include <eda_group.h>
#include <footprint.h>
#include <functional>
#include <ki_exception.h>
#include <lset.h>
#include <map>
#include <memory>
#include <pcb_text.h>
#include <pcb_track.h>
#include <ratsnest/ratsnest_data.h>
#include <set>
#include <tool/tool_event.h>
#include <tool/tool_manager.h>
#include <zone.h>

namespace perfboard::kicad {

namespace {

using Clock = std::chrono::steady_clock;

double MsSince(const Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// Only called after the range check, so both values fit KiCad's 32-bit coordinates.
VECTOR2I ToVector(const PointNm& point)
{
    return {static_cast<int>(point.x.GetValue()), static_cast<int>(point.y.GetValue())};
}

std::string ErrorPrefix(const std::string& footprintId)
{
    return "footprint " + footprintId + ": ";
}

// Fields (reference, value, ...) and texts of a footprint: the items whose angle, alignments and
// mirror flag KiCad changes as a side effect (ADR-0012).
std::vector<PCB_TEXT*> TextsOf(FOOTPRINT& footprint)
{
    std::vector<PCB_TEXT*> texts;
    footprint.RunOnChildren(
        [&texts](BOARD_ITEM* child) {
            if (child->Type() == PCB_FIELD_T || child->Type() == PCB_TEXT_T) {
                // KiCad's own idiom: Type() checked above, then static_cast (CODING_STANDARD §9.1).
                texts.push_back(
                    static_cast<PCB_TEXT*>(child)); // NOLINT(cppcoreguidelines-pro-type-static-cast-downcast)
            }
        },
        RECURSE_MODE::NO_RECURSE);
    return texts;
}

// KiCad reports a footprint inside a locked group as locked, whatever its own flag says
// (BOARD_ITEM::IsLocked, board_item.cpp; since KiCad master 240efade, M3-T1). Snapshots keep that
// reported state, so a lock is only set when the reported state differs: otherwise an undo would write
// the group's lock into the footprint's own flag. For a part of a locked group the reported state is
// always "locked", and both ways to ask for "unlocked" (a change, an undo record) are refused before
// anything changes (CheckChanges, CheckSnapshot), so its own flag is never touched. (No test can see
// the own flag: KiCad saves and reports only the group-aware state.)
void SetLockedIfDifferent(FOOTPRINT& footprint, const bool isLocked)
{
    if (footprint.IsLocked() != isLocked) {
        footprint.SetLocked(isLocked);
    }
}

FootprintSnapshot TakeSnapshot(FOOTPRINT& footprint)
{
    FootprintSnapshot snapshot{IdText(footprint.m_Uuid),
                               ToPoint(footprint.GetPosition()),
                               footprint.GetOrientation().AsDegrees(),
                               footprint.IsFlipped(),
                               footprint.IsLocked(),
                               {}};
    for (const PCB_TEXT* text : TextsOf(footprint)) {
        snapshot.texts.push_back({IdText(text->m_Uuid), text->GetTextAngle().AsDegrees(),
                                  static_cast<std::int8_t>(text->GetHorizJustify()),
                                  static_cast<std::int8_t>(text->GetVertJustify()), text->IsMirrored()});
    }
    return snapshot;
}

// The order matters (ADR-0012): side, exact angle, position, lock, then the texts' own state.
void RestoreSnapshot(FOOTPRINT& footprint, const FootprintSnapshot& snapshot)
{
    if (footprint.IsFlipped() != snapshot.isOnBottom) {
        footprint.Flip(footprint.GetPosition(), FLIP_DIRECTION::LEFT_RIGHT);
    }
    footprint.SetOrientation(EDA_ANGLE(snapshot.angleDegrees, DEGREES_T));
    footprint.SetPosition(ToVector(snapshot.anchor));
    SetLockedIfDifferent(footprint, snapshot.isLocked);
    std::map<std::string, PCB_TEXT*> textsById;
    for (PCB_TEXT* text : TextsOf(footprint)) {
        textsById.emplace(IdText(text->m_Uuid), text);
    }
    for (const TextSnapshot& state : snapshot.texts) {
        const auto it = textsById.find(state.id);
        if (it == textsById.end()) {
            throw core::EngineException(core::ErrorCode::k_Internal,
                                        ErrorPrefix(snapshot.id) + "text " + state.id + " is gone");
        }
        it->second->SetTextAngle(EDA_ANGLE(state.angleDegrees, DEGREES_T));
        it->second->SetHorizJustify(static_cast<GR_TEXT_H_ALIGN_T>(state.horizontalAlign));
        it->second->SetVertJustify(static_cast<GR_TEXT_V_ALIGN_T>(state.verticalAlign));
        it->second->SetMirrored(state.isMirrored);
    }
}

void ApplyChange(FOOTPRINT& footprint, const PlacementChange& change)
{
    if (change.isOnBottom && *change.isOnBottom != footprint.IsFlipped()) {
        footprint.Flip(footprint.GetPosition(), FLIP_DIRECTION::LEFT_RIGHT);
    }
    // Through Rotate (not SetOrientation): it also turns texts upright, as KiCad's editor does.
    if (change.angle) {
        const EDA_ANGLE target(static_cast<double>(change.angle->GetValue()), TENTHS_OF_A_DEGREE_T);
        footprint.Rotate(footprint.GetPosition(), target - footprint.GetOrientation());
    }
    if (change.rotateBy) {
        footprint.Rotate(footprint.GetPosition(),
                         EDA_ANGLE(static_cast<double>(change.rotateBy->GetValue()), TENTHS_OF_A_DEGREE_T));
    }
    if (change.anchor) {
        footprint.SetPosition(ToVector(*change.anchor));
    }
    if (change.isLocked) {
        SetLockedIfDifferent(footprint, *change.isLocked);
    }
}

// Throws k_OutOfRange if the footprint, with its anchor at `anchor`, would reach past k_maxReachNm from the
// board origin (its reach: ReachNm in FootprintRead.hpp).
void CheckReach(const FOOTPRINT& footprint, const PointNm& anchor, const std::string& id)
{
    // Written so no sum can overflow, whatever the input (it comes from the API).
    const std::int64_t limit = BoardEditor::k_maxReachNm.GetValue() - ReachNm(footprint).GetValue();
    const auto isInside = [limit](const core::Nm coordinate) {
        return limit >= 0 && coordinate.GetValue() >= -limit && coordinate.GetValue() <= limit;
    };
    if (!isInside(anchor.x) || !isInside(anchor.y)) {
        throw core::EngineException(
            core::ErrorCode::k_OutOfRange,
            ErrorPrefix(id) + "would reach more than " +
                std::to_string(BoardEditor::k_maxReachNm.GetValue() / core::k_nmPerMm) +
                " mm from the board origin");
    }
}

// A place where an edit may have changed copper: a bounding box and its layers.
struct Damage
{
    BOX2I box;
    LSET layers;
};

// The item and every item in it (a footprint's pads, texts, ...), as KiCad's
// BOARD_COMMIT::propagateDamage sees them (board_commit.cpp:174-215): copper layers, or every physical
// layer for Edge.Cuts / Margin items.
void AddDamage(const BOARD_ITEM& footprint, std::vector<Damage>& damage)
{
    const auto add = [&damage](const BOARD_ITEM& item) {
        const LSET itemLayers = item.GetLayerSet();
        const LSET layers = (itemLayers.test(Edge_Cuts) || itemLayers.test(Margin))
                                ? LSET::PhysicalLayersMask()
                                : LSET(itemLayers & LSET::AllCuMask());
        if (layers.any()) {
            damage.push_back({item.GetBoundingBox(), layers});
        }
    };
    add(footprint);
    footprint.RunOnChildren([&add](BOARD_ITEM* child) { add(*child); }, RECURSE_MODE::RECURSE);
}

// Zones KiCad would mark stale (not rule areas; a shared layer and overlapping boxes), sorted by ID.
// M2-T3 showed KiCad's test misses some zones, so this is "at least these".
std::vector<std::string> StaleZoneIds(BOARD& board, const std::vector<Damage>& damage)
{
    std::set<std::string> ids;
    for (const ZONE* zone : board.Zones()) {
        if (zone->GetIsRuleArea()) {
            continue;
        }
        const BOX2I zoneBox = zone->GetBoundingBox();
        const LSET zoneLayers = zone->GetLayerSet();
        const bool isHit = std::any_of(damage.begin(), damage.end(), [&](const Damage& d) {
            return (zoneLayers & d.layers).any() && zoneBox.Intersects(d.box);
        });
        if (isHit) {
            ids.insert(IdText(zone->m_Uuid));
        }
    }
    return {ids.begin(), ids.end()};
}

PartBox BoxOf(const std::string& id, const FOOTPRINT& footprint)
{
    const BOX2I box = footprint.GetBoundingBox();
    return {.footprintId = id, .min = ToPoint(box.GetOrigin()), .max = ToPoint(box.GetEnd())};
}

std::vector<NetChange> ToNetChanges(const NetSideEffects& sideEffects)
{
    std::vector<NetChange> changes;
    for (const auto& [item, netCode] : sideEffects) {
        changes.push_back({IdText(item->m_Uuid), netCode});
    }
    return changes;
}

// M5-T10 (B477): the fills of the copper zones inside `footprints` into `undo`, before the commit changes
// them (a transform empties them, ZoneFills.hpp); nothing when the parts have no copper zone.
void SavePartFills(const std::vector<FOOTPRINT*>& footprints, UndoRecord& undo)
{
    SavedZoneFills saved = SavePartZoneFills(footprints);
    if (saved.zones.empty()) {
        return;
    }
    undo.partFillsBytes = SavedFillBytes(saved);
    undo.partFills.push_back(std::make_shared<const SavedZoneFills>(std::move(saved)));
}

} // namespace

BoardEditor::BoardEditor(BOARD& board) : m_board(&board), m_toolManager(std::make_unique<TOOL_MANAGER>())
{
    m_toolManager->SetEnvironment(&board, nullptr, nullptr, nullptr, nullptr);
    for (FOOTPRINT* footprint : board.Footprints()) {
        m_footprintsById.emplace(IdText(footprint->m_Uuid), footprint);
    }
}

BoardEditor::~BoardEditor() = default;

namespace {

FootprintInfo MakeInfo(const std::string& id, const FOOTPRINT& footprint)
{
    const VECTOR2I anchor = footprint.GetPosition();
    const BOX2I box = footprint.GetBoundingBox();
    return {id,
            std::string(footprint.GetReference().ToUTF8()),
            ReadPlacement(footprint),
            ToPoint(box.GetOrigin() - anchor),
            ToPoint(box.GetEnd() - anchor),
            ReachNm(footprint),
            IsLockedByGroup(footprint)};
}

} // namespace

std::vector<FootprintInfo> BoardEditor::ListFootprints() const
{
    std::vector<FootprintInfo> infos;
    infos.reserve(m_footprintsById.size());
    for (const auto& [id, footprint] : m_footprintsById) {
        infos.push_back(MakeInfo(id, *footprint));
    }
    return infos;
}

FootprintInfo BoardEditor::GetFootprintInfo(const std::string& id) const
{
    return MakeInfo(id, FindFootprint(id));
}

std::vector<std::string> BoardEditor::FindFootprintsByReference(const std::string& refdes) const
{
    std::vector<std::string> ids;
    for (const auto& [id, footprint] : m_footprintsById) {
        if (footprint->GetReference().ToUTF8() == refdes) {
            ids.push_back(id);
        }
    }
    return ids;
}

BoardMetrics BoardEditor::ComputeMetrics() const
{
    const std::shared_ptr<CONNECTIVITY_DATA> connectivity = m_board->GetConnectivity();
    std::int64_t lengthNm = 0;
    for (int net = 1; net < connectivity->GetNetCount(); ++net) {
        if (const RN_NET* ratsnest = connectivity->GetRatsnestForNet(net); ratsnest != nullptr) {
            lengthNm += ratsnest->GetTotalAirlineLength();
        }
    }
    std::int64_t routedNm = 0; // each track rounded to whole nm: the same total in any order
    std::int64_t vias = 0;
    for (const PCB_TRACK* track : m_board->Tracks()) {
        if (track->Type() == PCB_VIA_T) {
            ++vias;
        } else {
            routedNm += std::llround(track->GetLength());
        }
    }
    return {static_cast<std::int64_t>(connectivity->GetUnconnectedCount(/* aVisibleOnly */ false)),
            core::Nm(lengthNm), core::Nm(routedNm), vias};
}

void BoardEditor::CheckUsable() const
{
    if (m_isBroken) {
        throw core::EngineException(core::ErrorCode::k_Internal,
                                    "an earlier commit failed inside KiCad; the board's state is unknown");
    }
}

namespace {

using FootprintMap = std::map<std::string, FOOTPRINT*>;

FOOTPRINT& Find(const FootprintMap& footprints, const std::string& id)
{
    const auto it = footprints.find(id);
    if (it == footprints.end()) {
        throw core::EngineException(core::ErrorCode::k_NotFound, "no footprint with ID " + id);
    }
    return *it->second;
}

// Checks every change before anything is touched (all-or-nothing).
void CheckChanges(const std::vector<PlacementChange>& changes, const FootprintMap& footprints)
{
    if (changes.empty()) {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument, "no changes");
    }
    std::map<std::string, PointNm> anchors; // where each footprint is after the changes so far
    for (const PlacementChange& change : changes) {
        const std::string& id = change.footprintId;
        if (!change.anchor && !change.angle && !change.rotateBy && !change.isOnBottom && !change.isLocked) {
            throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                        ErrorPrefix(id) + "nothing to change");
        }
        if (change.angle && change.rotateBy) {
            throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                        ErrorPrefix(id) + "angle and rotateBy can't both be set");
        }
        const FOOTPRINT& footprint = Find(footprints, id);
        if (change.isLocked && !*change.isLocked && IsLockedByGroup(footprint)) {
            throw core::EngineException(core::ErrorCode::k_Conflict,
                                        ErrorPrefix(id) + "locked by its group; unlock the group instead");
        }
        // Turning and flipping happen about the anchor, so only a new anchor moves the footprint.
        const auto it = anchors.try_emplace(id, ToPoint(footprint.GetPosition())).first;
        it->second = change.anchor.value_or(it->second);
        CheckReach(footprint, it->second, id);
    }
}

bool IsAlignment(const std::int8_t value)
{
    return value >= -1 && value <= 1; // KiCad's LEFT/TOP = -1, CENTER = 0, RIGHT/BOTTOM = 1
}

// An UndoRecord comes back from the journal, so every field is checked before anything is touched.
void CheckSnapshot(const FootprintSnapshot& snapshot, FOOTPRINT& footprint)
{
    CheckReach(footprint, snapshot.anchor, snapshot.id);
    if (!snapshot.isLocked && IsLockedByGroup(footprint)) {
        throw core::EngineException(core::ErrorCode::k_Conflict,
                                    ErrorPrefix(snapshot.id) +
                                        "locked by its group, the record says unlocked");
    }
    if (!std::isfinite(snapshot.angleDegrees)) {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    ErrorPrefix(snapshot.id) + "bad angle");
    }
    std::set<std::string> textIds;
    for (const PCB_TEXT* text : TextsOf(footprint)) {
        textIds.insert(IdText(text->m_Uuid));
    }
    for (const TextSnapshot& text : snapshot.texts) {
        if (!textIds.contains(text.id)) {
            throw core::EngineException(core::ErrorCode::k_NotFound,
                                        ErrorPrefix(snapshot.id) + "no text with ID " + text.id);
        }
        if (!std::isfinite(text.angleDegrees) || !IsAlignment(text.horizontalAlign) ||
            !IsAlignment(text.verticalAlign)) {
            throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                        ErrorPrefix(snapshot.id) + "bad state for text " + text.id);
        }
    }
}

BOARD_CONNECTED_ITEM& CheckNetChange(BOARD& board, const NetChange& change)
{
    BOARD_ITEM* item = board.ResolveItem(IdOf(change.itemId), true);
    if (item == nullptr || !item->IsConnected()) {
        throw core::EngineException(core::ErrorCode::k_NotFound,
                                    "no connected item with ID " + change.itemId);
    }
    if (board.FindNet(change.oldNetCode) == nullptr) { // SetNetCode would leave the item with no net
        throw core::EngineException(core::ErrorCode::k_NotFound, "item " + change.itemId + ": no net " +
                                                                     std::to_string(change.oldNetCode));
    }
    // KiCad's own idiom: IsConnected() checked above, then static_cast (CODING_STANDARD §9.1).
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast)
    return static_cast<BOARD_CONNECTED_ITEM&>(*item);
}

// What RestorePlacements changes, each checked first: the record's footprints (CheckSnapshot), the items
// whose nets it sets back (CheckNetChange) and its saved part fills (B477: every zone of one of its
// footprints).
struct RestoreTargets
{
    std::vector<FOOTPRINT*> footprints;          // in the record's order
    std::vector<BOARD_CONNECTED_ITEM*> netItems; // in the record's order
};

RestoreTargets CheckRestore(BOARD& board, const FootprintMap& byId, const UndoRecord& record)
{
    RestoreTargets targets;
    targets.footprints.reserve(record.footprints.size());
    for (const FootprintSnapshot& snapshot : record.footprints) {
        targets.footprints.push_back(&Find(byId, snapshot.id));
        CheckSnapshot(snapshot, *targets.footprints.back());
    }
    targets.netItems.reserve(record.netChanges.size());
    for (const NetChange& change : record.netChanges) {
        targets.netItems.push_back(&CheckNetChange(board, change));
    }
    const std::set<const FOOTPRINT*> parts(targets.footprints.begin(), targets.footprints.end());
    CheckPartZoneFills(record.partFills, parts);
    return targets;
}

} // namespace

FOOTPRINT& BoardEditor::FindFootprint(const std::string& id) const
{
    return Find(m_footprintsById, id);
}

CommitResult BoardEditor::ApplyPlacements(const std::vector<PlacementChange>& changes)
{
    CheckUsable();
    CheckChanges(changes, m_footprintsById);

    const Clock::time_point start = Clock::now();
    CommitResult result;
    std::vector<Damage> damage;
    std::vector<FOOTPRINT*> touched; // each footprint once, in order of its first change
    std::set<const FOOTPRINT*> isTouched;
    for (const PlacementChange& change : changes) {
        FOOTPRINT& footprint = FindFootprint(change.footprintId);
        if (isTouched.insert(&footprint).second) {
            touched.push_back(&footprint);
            result.undo.footprints.push_back(TakeSnapshot(footprint)); // before its first change
            result.boxesBefore.push_back(BoxOf(change.footprintId, footprint));
            AddDamage(footprint, damage);
        }
    }
    SavePartFills(touched, result.undo);
    RecordingCommit commit(m_toolManager.get());
    Commit(commit, [&] {
        for (const PlacementChange& change : changes) {
            FOOTPRINT& footprint = FindFootprint(change.footprintId);
            commit.Modify(&footprint);
            ApplyChange(footprint, change);
        }
    });
    m_board->IncrementTimeStamp(); // every box read from here on is of the shapes now (see the header)
    result.undo.netChanges = ToNetChanges(commit.GetNetSideEffectsConst());
    for (FOOTPRINT* footprint : touched) {
        AddDamage(*footprint, damage);
        result.after.push_back(TakeSnapshot(*footprint));
    }
    for (const auto& [item, oldNetCode] : commit.GetNetSideEffectsConst()) { // a re-netted via changes fills
        AddDamage(*item, damage);
    }
    result.staleZoneIds = StaleZoneIds(*m_board, damage);
    result.metrics = ComputeMetrics();
    result.durationMs = MsSince(start);
    return result;
}

CommitResult BoardEditor::RestorePlacements(const UndoRecord& record)
{
    CheckUsable();
    // Check everything first, so a bad record changes nothing.
    const RestoreTargets targets = CheckRestore(*m_board, m_footprintsById, record);
    const std::vector<FOOTPRINT*>& footprints = targets.footprints;
    const std::vector<BOARD_CONNECTED_ITEM*>& netItems = targets.netItems;

    const Clock::time_point start = Clock::now();
    CommitResult result;
    std::vector<Damage> damage;
    for (std::size_t i = 0; i < footprints.size(); ++i) {
        result.undo.footprints.push_back(TakeSnapshot(*footprints[i]));
        result.boxesBefore.push_back(BoxOf(record.footprints[i].id, *footprints[i]));
        AddDamage(*footprints[i], damage);
    }
    SavePartFills(footprints, result.undo); // for the redo record: the parts' zones as they are now
    std::vector<NetChange> ownNetChanges;   // the nets we replace here, in the order we replace them
    RecordingCommit commit(m_toolManager.get());
    Commit(commit, [&] {
        for (std::size_t i = 0; i < footprints.size(); ++i) {
            commit.Modify(footprints[i]);
            RestoreSnapshot(*footprints[i], record.footprints[i]);
        }
        WritePartZoneFills(
            record.partFills); // B477: after the parts are back (putting them back empties them)
        for (std::size_t i = netItems.size(); i-- > 0;) { // newest change first
            ownNetChanges.push_back({record.netChanges[i].itemId, netItems[i]->GetNetCode()});
            commit.Modify(netItems[i]);
            netItems[i]->SetNetCode(record.netChanges[i].oldNetCode);
        }
    });
    m_board->IncrementTimeStamp(); // every box read from here on is of the shapes now (see the header)
    // The redo record lists ours (made while staging) before KiCad's (made during Push, sorted by item ID:
    // each item once, so their order doesn't matter). Undone newest first, it is exact by construction.
    result.undo.netChanges = ownNetChanges;
    const std::vector<NetChange> kicadChanges = ToNetChanges(commit.GetNetSideEffectsConst());
    result.undo.netChanges.insert(result.undo.netChanges.end(), kicadChanges.begin(), kicadChanges.end());
    // KiCad may give an item we set back another net again during Push (RecordingCommit can't see
    // items we staged ourselves). Then this undo was NOT exact: report it.
    for (std::size_t i = 0; i < netItems.size(); ++i) {
        if (netItems[i]->GetNetCode() != record.netChanges[i].oldNetCode) {
            ++result.netsNotRestored;
        }
        AddDamage(*netItems[i], damage);
    }
    for (FOOTPRINT* footprint : footprints) {
        AddDamage(*footprint, damage);
        result.after.push_back(TakeSnapshot(*footprint));
    }
    result.staleZoneIds = StaleZoneIds(*m_board, damage);
    result.metrics = ComputeMetrics();
    result.durationMs = MsSince(start);
    return result;
}

void BoardEditor::Commit(BOARD_COMMIT& commit, const std::function<void()>& stage, int extraCommitFlags)
{
    // Staged changes are made to the items at once, so a failure while staging leaves the board as
    // unknown as a failure inside Push.
    try {
        stage();
        commit.Push(wxEmptyString, SKIP_UNDO | SKIP_TEARDROPS | extraCommitFlags); // ADR-0011 rule 3
    } catch (const IO_ERROR& error) {
        m_isBroken = true;
        throw core::EngineException(core::ErrorCode::k_Internal,
                                    "KiCad failed in a commit: " + KicadErrorText(error));
    } catch (const core::EngineException&) {
        m_isBroken = true;
        throw;
    } catch (const std::exception& error) {
        m_isBroken = true;
        throw core::EngineException(core::ErrorCode::k_Internal,
                                    std::string("KiCad failed in a commit: ") + error.what());
    } catch (...) {
        m_isBroken = true;
        throw;
    }
    // ADR-0011 rule 4: every Push posts an event, and headless nothing else empties the queue.
    m_toolManager->ProcessEvent(TOOL_EVENT(TC_MESSAGE, TA_MODEL_CHANGE, AS_GLOBAL));
}

} // namespace perfboard::kicad
