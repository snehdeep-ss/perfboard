// License: GPL-3.0-or-later (links KiCad).
//
// BoardEditor's routing edits (D1-T12): ImportRouting takes a routing session into the board, and
// RestoreRouting undoes it. ImportStaged, the staging both imports share, is here too: ImportTracks
// (BoardEditorTracks.cpp, M7-T3) uses it for tracks given as plain data. RefillAllZones (M5-T10), the refill
// alone, shares the refill with them. The texts it keeps are in
// RoutingText.*; the restore's checks and its redo record are in RoutingChecks.*.
//
// The undo is exact the same way a placement edit's is (ADR-0012): everything the edit may change is saved
// before it, every change goes through BoardEditor::Commit, and the record an undo returns is an undo record
// itself: applying it puts the routed state back (it removes what the undo made again, and makes again what
// the undo took off, from the texts the record kept).
//
// Over STRUCTURE.md's ~400 lines: ImportRouting and RestoreRouting share the staging helpers here; the texts
// and the checks are already apart.

#include "perfboard/core/Contracts.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/KicadErrorText.hpp"
#include "perfboard/kicad/KicadIds.hpp"
#include "perfboard/kicad/KicadThreads.hpp"
#include "perfboard/kicad/RecordingCommit.hpp"
#include "perfboard/kicad/RoutingChecks.hpp"
#include "perfboard/kicad/RoutingText.hpp"
#include "perfboard/kicad/ScratchFolder.hpp"
#include "perfboard/kicad/TrackLocks.hpp"
#include "perfboard/kicad/ZoneFills.hpp"
#include "perfboard/kicad/ZoneTies.hpp"

#include <board.h>
#include <board_commit.h>
#include <chrono>
#include <filesystem>
#include <footprint.h>
#include <format>
#include <functional>
#include <ki_exception.h>
#include <kiid.h>
#include <locale_io.h>
#include <map>
#include <memory>
#include <pcb_generator.h>
#include <pcb_group.h>
#include <pcb_track.h>
#include <set>
#include <specctra_import_export/specctra.h>
#include <string>
#include <tool/tool_manager.h>
#include <utility>
#include <vector>
#include <zone.h>
#include <zone_filler.h>

namespace perfboard::kicad {

namespace {

using Clock = std::chrono::steady_clock;

double MsSince(const Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// The items KiCad changed by itself during a push, with the net code each had (B491: the restore puts them
// back).
std::vector<routing::ItemNet> ToItemNets(const NetSideEffects& sideEffects)
{
    std::vector<routing::ItemNet> changed;
    changed.reserve(sideEffects.size());
    for (const auto& [item, netCode] : sideEffects) {
        changed.push_back({item, netCode});
    }
    return changed;
}

// The nets KiCad changed by itself during a push, as plain data (ID and the net code it had).
std::vector<NetChange> ToNetChanges(const NetSideEffects& sideEffects)
{
    std::vector<NetChange> changes;
    for (const auto& [item, netCode] : sideEffects) {
        changes.push_back({IdText(item->m_Uuid), netCode});
    }
    return changes;
}

// The session text read into `db`, refused before anything is staged if it is bad (k_InvalidArgument). Its
// placement part is stripped first (our placement edits are never part of a routing session). KiCad's own
// check of the routes part comes only after its commit has begun (specctra_import.cpp, FromSESSION), where a
// throw would leave the editor unusable, so it is checked here first. KiCad's session reader takes a file
// name (specctra.h LoadSESSION), so the text goes through a scratch file; LOCALE_IO as
// ImportSpecctraSession wraps the reading in.
void ReadSession(const std::string& sessionText, DSN::SPECCTRA_DB& db)
{
    std::string session = sessionText;
    static_cast<void>(routing::StripPlacement(session));
    if (!routing::HasRoutesPart(session)) {
        throw core::EngineException(
            core::ErrorCode::k_InvalidArgument,
            "the routing session has no (routes ...) part with a (library_out ...) in it");
    }
    // KiCad's session reader reads a file, not a text (specctra.h LoadSESSION).
    const ScratchFolder scratch("routing");
    const std::filesystem::path file = scratch.WriteFile("session.ses", session);
    const LOCALE_IO locale;
    try {
        db.LoadSESSION(wxString::FromUTF8(file.string()));
    } catch (const IO_ERROR& error) {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    "can't read the routing session: " + KicadErrorText(error));
    }
}

// Everything the edit may change, saved first (ADR-0012): the zone fills, the tracks' order, the zone-layer
// overrides and every group's direct members (the import strips tuning patterns of their tracks, B147).
void SaveEditBeforeState(RoutingRecord& record, BOARD& board)
{
    const std::shared_ptr<SavedZoneFills> fillsBefore =
        std::make_shared<SavedZoneFills>(SaveZoneFills(board));
    record.fillDigestsBefore = ZoneFillDigests(*fillsBefore);
    record.trackOrderBefore = routing::TrackOrderIds(board);
    record.zoneOverridesBefore = routing::OverrideRecords(SaveZoneOverrides(board));
    record.generatorMembersBefore = routing::SaveGeneratorMembers(board);
    record.fillsBefore = fillsBefore;
    record.fillsBeforeBytes = SavedFillBytes(*fillsBefore);
}

// The pushed commit's net side effects and its created and removed items, into the record. The removed items
// are ours to free: KiCad hands them over with SKIP_UNDO (board_commit.cpp); their texts are kept first.
void RecordEditChanges(RecordingCommit& commit, RoutingResult& result)
{
    const std::vector<BOARD_ITEM*>& created = commit.GetAddedConst();
    const std::vector<BOARD_ITEM*>& removed = commit.GetRemovedConst();
    result.createdItems = static_cast<std::int64_t>(created.size());
    result.removedItems = static_cast<std::int64_t>(removed.size());
    result.record.netChanges = ToNetChanges(commit.GetNetSideEffectsConst());
    result.record.created = routing::CaptureItems(created);
    result.record.removed = routing::CaptureItems(removed);
    for (BOARD_ITEM* item : removed) {
        PB_ASSERT_ALWAYS(item->GetBoard() == nullptr || !item->GetBoard()->IsItemIndexedById(item),
                         "a removed item is off the board");
        delete item; // NOLINT(cppcoreguidelines-owning-memory): see above
    }
}

// B601's refusal: the zones KiCad's fill can't put in an order, named.
std::string TiedZonesRefusal(const std::vector<ZoneTie>& ties)
{
    return "zone fill refused: zones of the same priority share an ID, so KiCad's fill would wait forever (" +
           ZoneTiesText(ties) + ")";
}

// The copper zones refilled as a commit's staging step (KiCad's own headless refill, api_handler_pcb.cpp,
// as M2-T3's zone spike found). B601: a board with zones KiCad's fill can't put in an order (ZoneTies.hpp) is
// refused before KiCad's fill is called, which would wait forever.
void RefillZones(BOARD& board, const std::vector<ZONE*>& zones, BOARD_COMMIT& commit)
{
    if (const std::vector<ZoneTie> ties = FindZoneTies(board); !ties.empty()) {
        throw core::EngineException(core::ErrorCode::k_Internal, TiedZonesRefusal(ties));
    }
    SizeKicadThreadPool(ThreadUse::k_All); // M5-T7a: a scoped DRC may have left the pool at its own size
    ZONE_FILLER filler(&board, &commit);
    if (!filler.Fill(zones)) {
        throw core::EngineException(core::ErrorCode::k_Internal, "zone fill failed");
    }
}

// Gives each item a commit stages for adding the next free engine ID (EngineItemId): number 0, 1, 2, ... of
// this revision, skipping a number whose ID the board already has. Deterministic for one board and revision.
struct EngineIdMaker
{
    BOARD* board = nullptr; // never null
    std::uint64_t loadFingerprint = 0;
    std::uint64_t revision = 0;
    std::uint64_t next = 0; // the next number to try; every number below is used or burned

    KIID operator()(const BOARD_ITEM& /* forItem */)
    {
        while (true) {
            const KIID id = IdOf(EngineItemId(loadFingerprint, revision, next++));
            if (!board->IsItemIndexedById(id)) {
                return id;
            }
        }
    }
};

} // namespace

std::string EngineItemId(const std::uint64_t loadFingerprint, const std::uint64_t revision,
                         const std::uint64_t number)
{
    // KiCad's name generator (SHA-1 under a fixed namespace, kiid.cpp KIID::FromName): the same name gives
    // the same ID in every process, and no generator or pointer takes part (ADR-0016 point 8, BACKLOG B10).
    return IdText(
        KIID::FromName(std::format("perfboard-route:{:016x}:{}:{}", loadFingerprint, revision, number)));
}

// --- ImportRouting
// ------------------------------------------------------------------------------------------

RoutingResult BoardEditor::ImportRouting(const std::string& sessionText, std::uint64_t loadFingerprint,
                                         std::uint64_t revision, const ExistingTracks existing)
{
    CheckUsable();
    if (sessionText.empty()) {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument, "no session file text");
    }
    // Read first (KiCad's own pairing, specctra.h:4018, split in two so a bad session is refused before
    // anything is staged).
    DSN::SPECCTRA_DB db;
    ReadSession(sessionText, db);

    // KiCad stages the session into a commit, as its own editor does (specctra.h:3746): the session's
    // tracks and vias come in through makeEntry, the board's unlocked tracks and vias go out (kept ones are
    // locked while it stages, so they stay).
    RoutingResult result = ImportStaged(loadFingerprint, revision, [&](RecordingCommit& commit) {
        const LOCALE_IO locale;
        const TrackLocks locks(*m_board, existing == ExistingTracks::k_Keep);
        db.FromSESSION(m_board, commit);
    });
    result.sessionItemsSkipped = db.GetSkippedCount();
    return result;
}

// --- ImportStaged (ImportRouting's and ImportTracks' shared staging)
// --------------------------------------------------------------------

RoutingResult BoardEditor::ImportStaged(const std::uint64_t loadFingerprint, const std::uint64_t revision,
                                        const std::function<void(RecordingCommit&)>& stage)
{
    SizeKicadThreadPool(ThreadUse::k_All); // M5-T7a: a scoped DRC may have left the pool at its own size
    const Clock::time_point start = Clock::now();
    RoutingResult result;

    // Everything the edit may change, saved first (ADR-0012), for the record.
    SaveEditBeforeState(result.record, *m_board);

    // One commit with the engine-ID maker armed. It is armed only here: a restore's items keep the KiCad IDs
    // their texts carry.
    const EngineIdMaker maker{m_board, loadFingerprint, revision};
    const Clock::time_point commitStart = Clock::now();
    RecordingCommit commit(m_toolManager.get());
    commit.ArmEngineIds(maker);
    Commit(commit, [&] { stage(commit); });
    result.commitMs += MsSince(commitStart);
    // KiCad's net side effects and the record's created and removed items; the removed items are freed in
    // there (KiCad hands them over with SKIP_UNDO, board_commit.cpp).
    RecordEditChanges(commit, result);

    // Second commit: refill the copper zones in the same step (KiCad's own headless refill,
    // api_handler_pcb.cpp / M2-T3's zone spike).
    RefillCopperZones(result);

    result.record.fillDigestsAfter = ZoneFillDigests(*m_board);
    result.trackOrderAfter = routing::TrackOrderIds(*m_board);
    result.metrics = ComputeMetrics();
    result.durationMs = MsSince(start);
    return result;
}

void BoardEditor::RefillCopperZones(RoutingResult& into)
{
    // Pushed without a connectivity update: the refill tool doesn't change the ratsnest, so the rebuild
    // follows here.
    const std::vector<ZONE*> zones = CopperZones(*m_board);
    const Clock::time_point fillStart = Clock::now();
    m_board->IncrementTimeStamp(); // clears KiCad's caches, as FillAllZones does
    RecordingCommit fillCommit(m_toolManager.get());
    Commit(fillCommit, [&] { RefillZones(*m_board, zones, fillCommit); }, SKIP_CONNECTIVITY | ZONE_FILL_OP);
    m_board->BuildConnectivity();
    into.zonesRefilled = static_cast<std::int64_t>(zones.size());
    into.zoneFillMs = MsSince(fillStart);
}

// --- RefillAllZones (M5-T10): the refill alone
// ------------------------------------------------------------------------------------------

RoutingResult BoardEditor::RefillAllZones()
{
    CheckUsable();
    // B601: refused here, before anything changes, so the editor stays usable (inside the commit the same
    // refusal would leave it broken, as any throw inside a commit does).
    if (const std::vector<ZoneTie> ties = FindZoneTies(*m_board); !ties.empty()) {
        throw core::EngineException(core::ErrorCode::k_Conflict, TiedZonesRefusal(ties));
    }
    const Clock::time_point start = Clock::now(); // the pool gets all of KiCad's threads in RefillZones
    RoutingResult result;
    // Everything the refill may change, saved first (ADR-0012): the fills and the zone-layer overrides (the
    // tracks' order and the memberships too, unchanged, so the restore checks them as for any routing edit).
    SaveEditBeforeState(result.record, *m_board);
    {
        // KiCad's fill draws throw-away IDs on this thread (each copy of a pad for its thermal spokes,
        // zone_filler.cpp, makes a new item before it takes the pad's ID): with nil IDs here the board
        // thread's seeded generator (BoardLoader) is where it was, so a refill moves no later ID (as the
        // scoped DRC, B447). Nothing the fill keeps has an ID of its own: fills are polygons.
        const KIID_NIL_SET_RESET nilIds;
        RefillCopperZones(result);
    }
    result.record.fillDigestsAfter = ZoneFillDigests(*m_board);
    result.trackOrderAfter = routing::TrackOrderIds(*m_board);
    result.metrics = ComputeMetrics();
    result.durationMs = MsSince(start);
    return result;
}

// The RestoreRouting phases that go through Commit (private members of BoardEditor, declared in
// BoardEditor.hpp), in the order the restore calls them in.

// The main commit: the record's created items off, the re-made ones in, the nets put back. Ours
// first, then KiCad's own.
void BoardEditor::SwapTracks(const RoutingRecord& record, const std::map<std::string, PCB_TRACK*>& created,
                             std::vector<std::unique_ptr<PCB_TRACK>>& remade, const KnownNets& known,
                             RoutingResult& into, std::vector<NetChange>& netChanges,
                             std::vector<routing::ItemNet>& keep)
{
    const std::vector<BOARD_CONNECTED_ITEM*>& netItems = *known.netItems;
    std::vector<NetChange> own;
    const Clock::time_point commitStart = Clock::now();
    RecordingCommit commit(m_toolManager.get());
    Commit(commit, [&] {
        for (const RoutingItem& item : record.created) {
            commit.Remove(created.at(item.id));
        }
        for (auto& made : remade) {
            commit.Add(made.release()); // the board owns the made item from here
        }
        for (std::size_t i = netItems.size(); i-- > 0;) { // the recorded newest change first
            if (netItems[i] == nullptr) {
                continue;
            }
            own.push_back({record.netChanges[i].itemId, netItems[i]->GetNetCode()});
            commit.Modify(netItems[i]);
            netItems[i]->SetNetCode(record.netChanges[i].oldNetCode);
        }
    });
    into.commitMs += MsSince(commitStart);
    netChanges = std::move(own);
    const std::vector<NetChange> kicads = ToNetChanges(commit.GetNetSideEffectsConst());
    netChanges.insert(netChanges.end(), kicads.begin(), kicads.end());
    // B491: every net the restore must leave as it was, claimed while this commit's changes are known.
    keep =
        routing::NetsToKeep(record, netItems, *known.remadeNets, ToItemNets(commit.GetNetSideEffectsConst()));
    // The items taken off are ours to free (SKIP_UNDO), as in ImportRouting.
    for (const auto& [id, item] : created) {
        static_cast<void>(id);
        PB_ASSERT_ALWAYS(!m_board->IsItemIndexedById(item), "a removed item is off the board");
        delete item; // NOLINT(cppcoreguidelines-owning-memory): see above
    }
}

// The tracks back in the recorded order. The import appends its own tracks; the board file sorts them, so
// the fingerprint can't see the order, but KiCad's DSN export walks the board's own order (B108, B148), so an
// exact undo puts it back. Two commits, both without a connectivity update: every track off, then every track
// back in the recorded order (each one just taken off is ours again, and none is deleted here).
void BoardEditor::PutTracksInRecordedOrder(const std::vector<std::string>& order)
{
    std::map<std::string, PCB_TRACK*> tracksToPlace;
    for (PCB_TRACK* track : m_board->Tracks()) {
        tracksToPlace.emplace(IdText(track->m_Uuid), track);
    }
    std::vector<PCB_TRACK*> ordered;
    ordered.reserve(order.size());
    for (const std::string& id : order) {
        const auto found = tracksToPlace.find(id);
        PB_ASSERT_ALWAYS(found != tracksToPlace.end(), "the record's order names a live track");
        ordered.push_back(found->second);
    }
    // Pushed adds go through BOARD_COMMIT::Push as BOARD::Add(ADD_MODE::BULK_INSERT), which
    // board.cpp implements as push_front. Staging last-to-first therefore lands them on the
    // board first-to-last, in the recorded order.
    const std::vector<PCB_TRACK*> stagedReversed(ordered.rbegin(), ordered.rend());
    RecordingCommit removeCommit(m_toolManager.get());
    Commit(
        removeCommit,
        [&] {
            for (PCB_TRACK* track : m_board->Tracks()) {
                removeCommit.Remove(track);
            }
        },
        SKIP_CONNECTIVITY);
    RecordingCommit addCommit(m_toolManager.get());
    Commit(
        addCommit,
        [&] {
            for (PCB_TRACK* track : stagedReversed) {
                addCommit.Add(track);
            }
        },
        SKIP_CONNECTIVITY);
    for (PCB_TRACK* track : ordered) {
        track->ClearFlags(
            UR_TRANSIENT); // set by the remove commit (board_commit.cpp); they are back on the board
    }
    m_board->BuildConnectivity();
}

// The groups back. The main commit's re-made items carry their IDs but no membership (that is only the
// group's own (members ...) list, eda_group.cpp), so each recorded member is linked with its group again, as
// KiCad's loader does after parsing (FinalizeGroupDeserialization). Like every board change here it goes
// through a commit (one Modify per group); no member moves, so no connectivity update. A member that is not
// on the board is gone by design (the redo comes back to the routed state the same way).
void BoardEditor::RelinkMemberships(const std::vector<routing::MemberLink>& links)
{
    if (links.empty()) {
        return;
    }
    RecordingCommit commit(m_toolManager.get());
    Commit(
        commit,
        [&] {
            for (const routing::MemberLink& link : links) {
                commit.Modify(link.item);
                for (const std::string& memberId : link.membership->memberIds) {
                    if (BOARD_ITEM* member = m_board->ResolveItem(IdOf(memberId), true); member != nullptr) {
                        link.group->AddItem(member);
                    }
                }
            }
        },
        SKIP_CONNECTIVITY);
}

// The fills back (from the saved polygons, or a refill after a restart), then the overrides, then
// the connectivity: like KiCad's own refill tool (BACKLOG B8), all in one step.
void BoardEditor::RestoreFillsAndOverrides(const std::shared_ptr<const SavedZoneFills>& fills,
                                           const std::vector<ZoneOverrideSnapshot>& zoneOverrides)
{
    if (fills != nullptr) {
        RecordingCommit fillCommit(m_toolManager.get());
        Commit(
            fillCommit, [&] { StageZoneFillRestore(*fills, fillCommit); }, SKIP_CONNECTIVITY | ZONE_FILL_OP);
    } else {
        // After a process restart the polygons are gone: refill instead (D1-T2 proved it repeatable).
        // B491: on this path the put-back of PushFinalNets may not hold (a refill with the items back may
        // pour round them otherwise than the edit's fills did, and KiCad's last push re-nets by that);
        // CountExactness would count such a net. Not reached today: the Session asserts that a routing undo
        // always has its in-memory record (Session::ApplyUndoStep), whose saved fills are never null.
        const std::vector<ZONE*> zones = CopperZones(*m_board);
        m_board->IncrementTimeStamp(); // clears KiCad's caches, as FillAllZones does
        RecordingCommit fillCommit(m_toolManager.get());
        Commit(
            fillCommit, [&] { RefillZones(*m_board, zones, fillCommit); }, SKIP_CONNECTIVITY | ZONE_FILL_OP);
    }
    ApplyZoneOverrides(*m_board, zoneOverrides);
    m_board->BuildConnectivity();
}

std::vector<NetChange> BoardEditor::PushFinalNets(const std::vector<routing::ItemNet>& keep,
                                                  std::vector<routing::ItemNet>& changedByKicad)
{
    // B491: the main commit put the board's items back while the edit's own fills were still on it, and KiCad
    // may have re-netted some there (routing::ItemNet says how). The fills are back now, so each item of
    // `keep` gets the net it had before the edit again.
    std::vector<routing::ItemNet> moved;
    for (const routing::ItemNet& entry : keep) {
        if (entry.item->GetNetCode() != entry.netCode) {
            moved.push_back(entry);
        }
    }
    // One last recorded commit: those nets put back (ours first), and one footprint staged as it is, so its
    // push makes KiCad re-net the final state; what KiCad changes lands in this undo's redo record too, as
    // the placement undo's does (ADR-0012). With every net back, the push should change none
    // (routing::CountExactness counts any it does).
    std::vector<NetChange> changes;
    changedByKicad.clear();
    if (m_board->Footprints().empty() && moved.empty()) { // a push of nothing does nothing (board_commit.cpp)
        return changes;
    }
    RecordingCommit commit(m_toolManager.get());
    Commit(commit, [&] {
        for (const routing::ItemNet& entry : moved) {
            changes.push_back({IdText(entry.item->m_Uuid), entry.item->GetNetCode()});
            commit.Modify(entry.item);
            entry.item->SetNetCode(entry.netCode);
        }
        if (!m_board->Footprints().empty()) {
            commit.Modify(m_board->Footprints().front());
        }
    });
    const std::vector<NetChange> kicads = ToNetChanges(commit.GetNetSideEffectsConst());
    changes.insert(changes.end(), kicads.begin(), kicads.end());
    changedByKicad = ToItemNets(commit.GetNetSideEffectsConst());
    return changes;
}

// -----------------------------------------------------------------------------------------

RoutingResult BoardEditor::RestoreRouting(const RoutingRecord& record)
{
    CheckUsable();
    const Clock::time_point start = Clock::now();
    RoutingResult result;

    // ---- The record, checked fully before anything is touched (all-or-nothing): the items on and
    //      off the board (1, 2), the texts (3), the track multiset (4), the nets (5), the overrides
    //      (6), the fills (7, 8) and the memberships (9). ----
    const std::map<std::string, PCB_TRACK*> created = routing::CheckCreatedItems(*m_board, record);
    const std::set<std::string> removedIds = routing::CheckRemovedItems(*m_board, record);
    std::vector<std::unique_ptr<PCB_TRACK>> remade = routing::RemakeItems(*m_board, record.removed);
    const std::vector<routing::ItemNet> remadeNets = routing::RemadeNets(remade); // their nets before (B491)
    routing::CheckTrackMultiset(*m_board, record, created);
    const std::vector<BOARD_CONNECTED_ITEM*> netItems = routing::CheckNetChanges(*m_board, record, created);
    const std::vector<ZoneOverrideSnapshot> overridesToApply =
        routing::CheckOverrides(*m_board, record, created, remade);

    // ---- Everything the redo record keeps, captured while the board is still the routed state (the
    //      checks above change nothing), then the checks that compare it with the record. ----
    const routing::EntryState entry = routing::CaptureEntryState(*m_board, record, created);
    routing::CheckEntryFills(entry.fillDigests, record);
    routing::CheckSavedFillZones(*m_board, record);
    const std::vector<routing::MemberLink> memberships =
        routing::CheckMemberships(*m_board, record, removedIds);

    // ---- The main commit: the edit's items off, the re-made ones in, the nets put back. ----
    std::vector<NetChange> netChanges;
    std::vector<routing::ItemNet> keep; // every net to leave as it was before the edit (B491)
    SwapTracks(record, created, remade, {&netItems, &remadeNets}, result, netChanges, keep);

    // ---- The tracks back in the recorded order, if the board's order moved (in two timed commits).
    if (routing::TrackOrderIds(*m_board) != record.trackOrderBefore) {
        const Clock::time_point orderStart = Clock::now();
        PutTracksInRecordedOrder(record.trackOrderBefore);
        result.commitMs += MsSince(orderStart);
    }

    // ---- The groups back: each recorded member linked with its group again.
    RelinkMemberships(memberships);

    // ---- The fills back, then the overrides, then the connectivity: one step, as the refill tool.
    const Clock::time_point fillStart = Clock::now();
    RestoreFillsAndOverrides(record.fillsBefore, overridesToApply);
    result.zoneFillMs = MsSince(fillStart);

    // ---- The nets back as they were before the edit (B491); the last side effects make it into the redo
    //      record, too.
    std::vector<routing::ItemNet> changedInFinalPush;
    const std::vector<NetChange> refresh = PushFinalNets(keep, changedInFinalPush);
    netChanges.insert(netChanges.end(), refresh.begin(), refresh.end());

    // ---- The redo record: exact inverse, everything the redo step needs.
    result.record = routing::RedoRecord(record, entry, netChanges);
    routing::CountExactness(*m_board, record, netItems, keep, changedInFinalPush, result);
    result.metrics = ComputeMetrics();
    result.durationMs = MsSince(start);
    return result;
}

} // namespace perfboard::kicad
