// BoardEditor: changes footprint placement on a loaded board, headless, through KiCad's own commit.
//
// Over STRUCTURE.md's ~400 lines: the editor's whole public face (placement, routing, metrics), each call's
// contract beside it; the code is split across BoardEditor.cpp, BoardEditorRouting.cpp and
// BoardEditorTracks.cpp.
//
// The ONLY code that commits changes to a board (ADR-0011). Every ApplyPlacements call is one
// all-or-nothing KiCad commit: every change is checked first, and if one is bad nothing changes.
// After the commit KiCad has updated connectivity and the ratsnest.
//
// Each commit returns an UndoRecord: everything needed to put the footprints it touched back
// EXACTLY, as plain data (ADR-0012, "A+"): placement with KiCad's exact angle, every footprint
// text's angle, alignments and mirror flag (KiCad turns texts upright as a side effect), and the nets
// KiCad changed by itself (floating vias a moved part touches), and since M5-T10 (B477) the fills of the
// copper zones inside those footprints (KiCad empties them on every move, turn or flip). RestorePlacements
// (record) puts them back, in one commit too, and returns its own UndoRecord (so an undo can be undone).
//
// What placement means here:
// - position = the footprint's anchor (KiCad's footprint position);
// - angle: setting or turning the angle goes through KiCad's FOOTPRINT::Rotate about the anchor, which
//   also turns footprint texts upright, as KiCad's editor does;
// - side: changing it flips the footprint left-right about its anchor (FLIP_DIRECTION::LEFT_RIGHT,
//   like FOOTPRINT::SetLayerAndFlip), never by the user's app setting;
// - lock: only a flag here. KiCad doesn't stop a locked footprint from moving, and neither does this
//   class: the kernel checks locks before it calls ApplyPlacements.
//
// After every placement commit the board's time stamp moves on (M5-T7a): KiCad keeps a footprint's box until
// the time stamp moves, and a turn or a flip doesn't renew it (FOOTPRINT::SetOrientation and FOOTPRINT::Flip
// reset only the box without texts), so without this a turned or flipped part's box, its stale zones and the
// next commit's box before it would be its old shape's (BACKLOG B455).
//
// Placement edits never refill zones (M2-T3): every commit lists the zones whose fill may now be stale.
// Teardrops are not rebuilt either (SKIP_TEARDROPS, ADR-0012); teardrop areas are zones, so they are listed
// too. Routing edits (D1-T12: ImportRouting, RestoreRouting, in BoardEditorRouting.cpp) take a routing
// session into the board and undo it exactly: they create and remove tracks and vias, and refill or restore
// the zones in the same step. ImportTracks (M7-T3, BoardEditorTracks.cpp) takes tracks in from plain data the
// same way, and RestoreRouting undoes it too. RefillAllZones (M5-T10) is the refill alone, a routing edit
// with no items, undone by RestoreRouting the same way.
//
// One BoardEditor per board, and the board must outlive it. Not thread-safe: use it on the thread that
// loaded the board, never while DRC runs. Errors: core::EngineException (Zone B,
// docs/CODING_STANDARD.md §3.2). If KiCad fails INSIDE a commit, the board's state is unknown: the
// editor then refuses every later call (k_Internal).
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/core/ErrorCode.hpp"
#include "perfboard/core/Units.hpp"
#include "perfboard/kicad/ExistingTracks.hpp"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// KiCad's classes, under KiCad's names (not ours, so our naming rule doesn't apply).
class BOARD;
class BOARD_COMMIT;         // NOLINT(readability-identifier-naming): KiCad's class name
class BOARD_CONNECTED_ITEM; // NOLINT(readability-identifier-naming): KiCad's class name
class FOOTPRINT;
class PCB_TRACK;    // NOLINT(readability-identifier-naming): KiCad's class name
class TOOL_MANAGER; // NOLINT(readability-identifier-naming): KiCad's class name

namespace perfboard::kicad {

class RecordingCommit; // a BOARD_COMMIT that records what it changed; only defined in RecordingCommit.hpp
struct TrackData;      // one track, arc or via as plain data (TrackData.hpp)

struct PointNm
{
    core::Nm x;
    core::Nm y;

    bool operator==(const PointNm&) const = default;
};

struct FootprintPlacement
{
    PointNm anchor;
    core::Ddeg angle; // rounded to 0.1° for reports; KiCad keeps a double (UndoRecord keeps it exactly)
    bool isOnBottom = false;
    bool isLocked = false; // as KiCad reports it: also true when the footprint's group is locked

    bool operator==(const FootprintPlacement&) const = default;
};

struct FootprintInfo
{
    std::string id;     // KiCad's item ID (UUID text): the stable key
    std::string refdes; // reference designator, e.g. "R12"; real boards can repeat one
    FootprintPlacement placement;
    // The footprint's bounding box (texts included) around its anchor, in board axes: box minus anchor.
    PointNm extentMin;
    PointNm extentMax;
    // How far any part of the footprint reaches from its anchor (rounded up). Turning or flipping about
    // the anchor almost doesn't change it: texts turned upright or re-aligned can move it by about their
    // size, which the margin from k_maxReachNm to KiCad's 32-bit limit (147 mm) covers.
    // The range check is: |anchor x| and |anchor y| + reach ≤ k_maxReachNm.
    core::Nm reach;
    // Inside a locked group: KiCad reports it locked whatever its own flag says, so it can't be unlocked
    // on its own (unlock the group; group edits are not in M2/M3).
    bool isLockedByGroup = false;

    bool operator==(const FootprintInfo&) const = default;
};

// One footprint's change; unset fields stay as they are. At least one field must be set. Within one
// field set, KiCad applies them in this order: side, angle (or turn), anchor, lock.
struct PlacementChange
{
    std::string footprintId;
    std::optional<PointNm> anchor;      // new anchor position
    std::optional<core::Ddeg> angle;    // new angle, absolute
    std::optional<core::Ddeg> rotateBy; // turn by this much about the anchor (not together with `angle`)
    std::optional<bool> isOnBottom;     // flips the footprint if this differs from its side
    std::optional<bool> isLocked;
};

// The exact state of one footprint text, as KiCad's side effects change it.
struct TextSnapshot
{
    std::string id;
    double angleDegrees = 0.0; // KiCad's exact value
    std::int8_t horizontalAlign = 0;
    std::int8_t verticalAlign = 0;
    bool isMirrored = false;

    bool operator==(const TextSnapshot&) const = default; // exact, doubles included
};

// The exact placement state of one footprint.
struct FootprintSnapshot
{
    std::string id;
    PointNm anchor;
    double angleDegrees = 0.0; // KiCad's exact value, not a value converted back from 0.1° steps
    bool isOnBottom = false;
    bool isLocked = false;
    std::vector<TextSnapshot> texts;

    bool operator==(const FootprintSnapshot&) const = default;
};

// A net KiCad changed by itself during a commit: the item and the net code it had before.
struct NetChange
{
    std::string itemId;
    std::int32_t oldNetCode = 0;

    bool operator==(const NetChange&) const = default;
};

// The saved zone fills stay in the kicad library (KiCad polygons, not plain data): the public records
// book only digests (below) and opaque shared handles. Forward-declared; only defined in ZoneFills.hpp.
struct SavedZoneFills;

// What RestorePlacements needs to undo one commit exactly (ADR-0012).
struct UndoRecord
{
    std::vector<FootprintSnapshot> footprints; // before the commit, in the commit's order
    std::vector<NetChange> netChanges; // KiCad's own part sorted by item ID (B173); undone newest first
    // M5-T10 (B477): the fills of the copper zones inside the footprints above, as they were before the
    // commit. KiCad empties a part's own zones whenever the part moves, turns or flips, and its zone fill
    // never fills them again, so RestorePlacements puts them back itself. Opaque shared handles, in memory
    // only (as RoutingRecord::fillsBefore), never in a journal: one per commit whose parts have a copper
    // zone, oldest first once Journal::UndoPath merges records (a zone saved twice gets the oldest save).
    // Empty when no part of the record has a copper zone. The "{}" keeps GCC's -Wmissing-field-initializers
    // quiet where an aggregate initialization leaves it out.
    std::vector<std::shared_ptr<const SavedZoneFills>>
        partFills{};                // NOLINT(readability-redundant-member-init)
    std::size_t partFillsBytes = 0; // an estimate of their memory (SavedFillBytes), for the journal's count

    // The plain data only, as a replay compares it: the saved part fills live in memory (as RoutingStep
    // compares its summary), and a record read from a journal has none.
    bool operator==(const UndoRecord& other) const
    {
        return footprints == other.footprints && netChanges == other.netChanges;
    }
};
struct ZoneOverrideSnapshot; // one pad's or via's zone-layer override; only defined in ZoneFills.hpp
namespace routing {
struct MemberLink; // a group and the members it gets back; only defined in RoutingChecks.hpp
struct ItemNet;    // an item and the net it had before the edit; only defined in RoutingChecks.hpp
} // namespace routing

struct BoardMetrics
{
    std::int64_t unconnected = 0; // connections the ratsnest still shows
    core::Nm ratsnestLength;      // total length of those connections, straight lines
    // The tracks' and arcs' total length (D1-T14). The "{}" keeps GCC's -Wmissing-field-initializers quiet
    // where an aggregate initialization leaves it out.
    core::Nm routedLength{}; // NOLINT(readability-redundant-member-init)
    std::int64_t vias = 0;   // (D1-T14)

    bool operator==(const BoardMetrics&) const = default;
};

// One zone's fill hash for one layer: KiCad's 128-bit zone fill hash, as two 64-bit halves. KiCad's
// layer IDs (copper layers) and ZONE_LAYER_OVERRIDE values are plain ints here; the KiCad types stay
// in the kicad library.
struct ZoneLayerDigest
{
    std::string zoneId;
    std::int32_t layer = 0;
    std::uint64_t hashA = 0;
    std::uint64_t hashB = 0;

    bool operator==(const ZoneLayerDigest&) const = default;
};

struct ZoneOverrideRecord
{
    std::string itemId;
    std::int32_t layer = 0;
    std::int32_t value = 0; // KiCad's ZONE_LAYER_OVERRIDE value

    bool operator==(const ZoneOverrideRecord&) const = default;
};

// One item a routing edit added or removed: the KiCad ID and the item's own KiCad text, which parses
// back to an equal item with the same ID (ADR-0012, D1-T2 proved the round-trip).
struct RoutingItem
{
    std::string id;
    std::string text;

    bool operator==(const RoutingItem&) const = default;
};

// One KiCad generator's or group's direct members before an edit (D1-T12): the import can strip a
// tuning pattern or a group of its member tracks and vias, and the items' texts alone do not carry
// the membership back: it is only the group's own (members ...) list. Member IDs are sorted: the
// membership is a set, and KiCad's writers sort it out themselves.
struct GeneratorMembership
{
    std::string generatorId;
    std::vector<std::string> memberIds;

    bool operator==(const GeneratorMembership&) const = default;
};

// What one routing edit (D1-T12) needs to undo it; a refill alone (M5-T10, RefillAllZones) is one with no
// created or removed items. All plain data except `fillsBefore`, the saved fill
// polygons: an opaque shared handle to a type only the kicad library defines (ADR-0016 point 7), shared by
// copies of the record and never written to the journal; after a process restart it is null and the undo
// refills the older state instead.
struct RoutingRecord
{
    std::vector<RoutingItem> created;          // items the edit put ON the board, in KiCad's commit order
    std::vector<RoutingItem> removed;          // items the edit took OFF the board, in commit order
    std::vector<std::string> trackOrderBefore; // every track, arc and via ID in board order before
    std::vector<ZoneLayerDigest> fillDigestsBefore;      // the fills before the edit
    std::vector<ZoneLayerDigest> fillDigestsAfter;       // the fills after the edit's refill
    std::vector<ZoneOverrideRecord> zoneOverridesBefore; // every pad and via override, board order
    std::vector<NetChange> netChanges;                   // nets KiCad changed by itself during the edit
    // every generator's and group's direct members before the edit (only those with any members)
    std::vector<GeneratorMembership> generatorMembersBefore;
    std::shared_ptr<const SavedZoneFills> fillsBefore;
    std::size_t fillsBeforeBytes = 0; // an estimate of fillsBefore's memory (SavedFillBytes); 0 without it

    bool operator==(const RoutingRecord&) const = default; // compares fillsBefore by pointer
};

// One routing edit's answer. The record always comes back, so an undo can be undone (same class as
// CommitResult).
struct RoutingResult
{
    RoutingRecord record;
    BoardMetrics metrics; // after the edit
    std::int64_t createdItems = 0;
    std::int64_t removedItems = 0;
    std::int64_t sessionItemsSkipped = 0; // import only: session items KiCad could not use
    std::int64_t zonesRefilled = 0;       // an import's or a refill's: the copper zones KiCad filled (M5-T10)
    // RestoreRouting only, and all 0 when the restore was exact (as CommitResult::netsNotRestored).
    std::int64_t netsNotRestored = 0;
    std::int64_t overrideMismatches = 0;      // pad/via zone-layer overrides that differ after the restore
    std::int64_t fillDigestMismatches = 0;    // zone+layer fills that differ (refill fallback is repeatable)
    std::vector<std::string> trackOrderAfter; // tracks/arcs/vias in board order after the edit
    double commitMs = 0.0;
    double zoneFillMs = 0.0;
    double durationMs = 0.0; // commit + fills + metrics; not part of any journal
};

// Whether `code` is one an import (BoardEditor::ImportTracks) raises for a bad item, before it changes
// anything; any other error from it is KiCad failing inside the edit.
[[nodiscard]] constexpr bool IsImportRefusal(const core::ErrorCode code) noexcept
{
    return code == core::ErrorCode::k_InvalidArgument || code == core::ErrorCode::k_NotFound ||
           code == core::ErrorCode::k_OutOfRange;
}

// What a journal file keeps of one routing record (D1-T13): the created and removed items' IDs in record
// order, a SHA-256 over their IDs and KiCad texts, and the fills after the edit. The texts and the saved
// fills stay in memory; a replay makes the edit again and must give the same summary (ADR-0016 point 7).
struct RoutingSummary
{
    std::vector<std::string> createdIds;
    std::vector<std::string> removedIds;
    std::string textsSha256; // hex, over each created then each removed item: its ID, its text
    std::vector<ZoneLayerDigest> fillDigestsAfter;

    bool operator==(const RoutingSummary&) const = default;
};

[[nodiscard]] RoutingSummary Summarize(const RoutingRecord& record);

// The engine ID of created item `number` of a routing edit at `revision` on a board loaded with
// `loadFingerprint` (ADR-0016 point 8, BACKLOG B10), as ID text: KiCad's name-based UUID (SHA-1 under a fixed
// namespace) of "perfboard-route:<loadFingerprint in hex>:<revision>:<number>". A pure function, so the same
// in every process. ImportRouting and ImportTracks give their created items these IDs for number 0, 1, 2,
// ..., skipping a number whose ID the board already has.
[[nodiscard]] std::string EngineItemId(std::uint64_t loadFingerprint, std::uint64_t revision,
                                       std::uint64_t number);

// A footprint's box on the board (KiCad's GetBoundingBox: pads, drawings, zones and shown texts), in board
// axes.
struct PartBox
{
    std::string footprintId;
    PointNm min;
    PointNm max;

    bool operator==(const PartBox&) const = default;
};

struct CommitResult
{
    UndoRecord undo;
    std::vector<FootprintSnapshot> after; // each footprint the commit touched, after it, in undo's order
    // M5-T7a: each footprint the commit touched, its box just before the commit, in undo's order: a scoped
    // DRC also looks where a part was. In memory only, never in a journal.
    std::vector<PartBox> boxesBefore;
    BoardMetrics metrics;                  // after the commit
    std::vector<std::string> staleZoneIds; // AT LEAST these zones' fills may be stale; sorted (M2-T3)
    // RestorePlacements only: items KiCad gave another net AGAIN after we set theirs back. Not 0 means
    // the undo was not exact (the redo record is still exact). Always 0 in ApplyPlacements.
    std::int64_t netsNotRestored = 0;
    double durationMs = 0.0; // commit + metrics; not part of any journal
};

class BoardEditor
{
public:
    // Largest distance from the board origin any part of a footprint may reach after a change. KiCad
    // stores positions as 32-bit nanometres (±2,147 mm); we stay inside that with a margin.
    static constexpr core::Nm k_maxReachNm{2'000 * core::k_nmPerMm};

    // `board` must be loaded (BoardLoader) inside a running HeadlessProgram and outlive the editor.
    explicit BoardEditor(BOARD& board);
    ~BoardEditor();

    BoardEditor(const BoardEditor&) = delete;
    BoardEditor& operator=(const BoardEditor&) = delete;
    BoardEditor(BoardEditor&&) = delete;
    BoardEditor& operator=(BoardEditor&&) = delete;

    // Every footprint, sorted by ID.
    [[nodiscard]] std::vector<FootprintInfo> ListFootprints() const;

    // One footprint. Throws core::EngineException (k_NotFound) for an unknown ID.
    [[nodiscard]] FootprintInfo GetFootprintInfo(const std::string& id) const;

    // IDs of every footprint with this refdes, sorted (empty if none).
    [[nodiscard]] std::vector<std::string> FindFootprintsByReference(const std::string& refdes) const;

    [[nodiscard]] BoardMetrics ComputeMetrics() const;

    // Applies all changes in ONE commit, in order. A footprint may appear more than once (e.g. unlock,
    // then move); the UndoRecord holds it once, as it was before its first change. Throws
    // core::EngineException and changes nothing if a change is bad: k_InvalidArgument (empty list, a
    // change that sets nothing, `angle` together with `rotateBy`), k_NotFound (unknown footprint ID),
    // k_OutOfRange (some part of the footprint would end up more than k_maxReachNm from the origin),
    // k_Conflict (unlocking a footprint whose group is locked: FootprintInfo::isLockedByGroup).
    [[nodiscard]] CommitResult ApplyPlacements(const std::vector<PlacementChange>& changes);

    // Puts footprints and nets back as `record` says, in ONE commit. The record may come from a journal,
    // so all of it is checked first; if anything is wrong, it throws core::EngineException and changes
    // nothing: k_NotFound (unknown footprint, text or item ID, or a net the board doesn't have),
    // k_OutOfRange (a position out of reach, as in ApplyPlacements), k_InvalidArgument (an angle that
    // isn't a finite number, an alignment that isn't -1, 0 or 1, a saved part fill of a zone that is in none
    // of the record's footprints), k_Conflict (a footprint of a locked group recorded as unlocked). The
    // record's saved part fills (UndoRecord::partFills) go back into their zones in the same commit.
    [[nodiscard]] CommitResult RestorePlacements(const UndoRecord& record);

    // Takes a routing session (the SES file text KiCad's own export/import pair works with) into the board
    // as one staged edit: KiCad's session import (SPECCTRA_DB) is staged into a commit, so the
    // session's tracks and vias come in and the board's own unlocked tracks and vias go out, every created
    // item gets an engine ID (ADR-0016 point 8, from loadFingerprint + revision + a running number; two
    // runs over the same load and revision give the same IDs, and a clash on the board moves the number
    // on), every removed item is kept as KiCad text, and the zones are refilled in a second commit. The
    // removed items' ownership passes to the caller inside KiCad (SKIP_UNDO), so this deletes them. A bad
    // session text changes nothing; a KiCad failure inside the staging, as with every commit here, leaves
    // the editor unusable (k_Internal).
    //
    // The (placement ...) part of the session is stripped in memory first: our placement edits are never
    // part of a routing session. loadFingerprint is the board's load fingerprint (ADR-0012 point 2) and
    // revision the current journal revision. Throws core::EngineException and changes nothing on a bad
    // session text: k_InvalidArgument (KiCad can't read the session, or it has no (routes ...) part with a
    // (library_out ...) in it), k_IoError (the scratch file can't be written). A session KiCad reads but
    // can't fit to the board (a padstack it doesn't know, a wire shape it can't take) fails inside the commit
    // and leaves the editor unusable (k_Internal, BACKLOG B149).
    //
    // `existing` is the router run's (RouterRun::existing): with k_Keep the board's tracks are locked while
    // KiCad stages the session (TrackLocks.hpp), so they stay, with their IDs, and are neither removed nor in
    // the record; otherwise every unlocked track and via is replaced, as KiCad's own import does.
    [[nodiscard]] RoutingResult ImportRouting(const std::string& sessionText, std::uint64_t loadFingerprint,
                                              std::uint64_t revision, ExistingTracks existing);

    // Puts the board back as `record` says, reversing one ImportRouting (or one RestoreRouting, so an
    // undo can be undone): removes the created items, re-makes the removed ones from their KiCad texts
    // (same IDs), puts the tracks back in the recorded order (if the board's order moved, BACKLOG B108),
    // restores the zone fills (from record.fillsBefore, or a refill if that is gone, after a restart) and
    // the pad/via zone-layer overrides (BACKLOG B8). All-or-nothing like RestorePlacements: everything in
    // the record is checked first, and a bad record changes nothing: k_NotFound (unknown item or net ID,
    // or an unparseable item text), k_InvalidArgument (a record that fails its checks), k_Conflict (an
    // item on the board that should be gone, or the other way round). `record.fillDigestsAfter` must
    // match the board's fills (the record described them) or it throws k_Conflict too.
    [[nodiscard]] RoutingResult RestoreRouting(const RoutingRecord& record);

    // M7-T3: every track, arc and via on the board as plain data, in board order (TrackData.hpp). Throws
    // core::EngineException (k_OutOfRange) for an item TrackData can't hold, naming it and why: a via that
    // isn't a through via, or whose copper differs between layers or leaves out unused layers, or that is
    // drilled twice, post-machined or has its own tenting; a track or arc with a solder mask opening.
    [[nodiscard]] std::vector<TrackData> ListTracks() const;

    // M7b-T4 (BACKLOG B363, the M7b plan's exit check 4): the vias whose hole overlaps the hole of an earlier
    // via of their own net (in board order): the same centre, or centres nearer than the two drill radii
    // added up, with at least one copper layer shared. Three vias on one spot count 2. Any via on the board
    // counts, whoever made it; vias with no net count as one net. KiCad's own hole checks ("holes
    // co-located", "hole to hole") don't run on a board whose hole-to-hole minimum is 0, so a route's report
    // counts these itself.
    [[nodiscard]] std::int64_t CountStackedVias() const;

    // M7-T3 (BACKLOG B84): takes `tracks` into the board as one routing edit, the way ImportRouting takes a
    // session: one commit in which the new items are staged in the list's order with engine IDs (ADR-0016
    // point 8, from loadFingerprint + revision + a running number), the removed items kept as KiCad text, the
    // zones refilled in a second commit. RestoreRouting(result.record) undoes it exactly. With `existing`
    // k_Keep the board's tracks stay; otherwise every unlocked track, arc and via goes, as in ImportRouting.
    // An empty list is allowed (nothing to add: a refill, plus the clearing).
    //
    // Every item is checked first, and a bad one changes nothing (core::EngineException): k_NotFound (a net
    // the board doesn't have), k_OutOfRange (a layer that isn't one of the board's copper layers; a point,
    // width or drill over k_maxReachNm; an arc whose points are over 1,000 mm apart or whose centre is out of
    // range), k_InvalidArgument (a width or a via's drill that isn't positive; a via that isn't F.Cu to B.Cu,
    // or whose drill isn't smaller than its diameter, or whose end isn't its start; a zero-length segment; an
    // arc whose three points lie on a line; a track whose end layer isn't its layer; a field its kind doesn't
    // use that isn't empty; a locked item).
    [[nodiscard]] RoutingResult ImportTracks(const std::vector<TrackData>& tracks,
                                             std::uint64_t loadFingerprint, std::uint64_t revision,
                                             ExistingTracks existing);

    // M5-T10 (B7, B8): refills every copper zone of the board (the board's own pours, as KiCad's "fill all
    // zones" does; KiCad never fills a part's own zones) as one routing edit with no items: everything the
    // refill changes is saved first (the fills, every pad's and via's zone-layer override), the zones are
    // filled in one commit, and RestoreRouting(result.record) undoes it exactly, its redo record redoes it.
    // KiCad's pool gets all its threads first (KicadThreads.hpp); the fill runs with nil IDs on this thread,
    // so it moves no later ID (KiCad's fill copies pads, and each copy draws an ID). Refused before anything
    // changes (core::EngineException k_Conflict, naming them) on a board with zones KiCad's fill can't put in
    // an order (ZoneTies.hpp, B601), which would make the fill wait forever. A KiCad failure inside the
    // commit leaves the editor unusable (k_Internal), as with every commit here.
    [[nodiscard]] RoutingResult RefillAllZones();

private:
    [[nodiscard]] FOOTPRINT& FindFootprint(const std::string& id) const;
    void CheckUsable() const;
    // Runs `stage` (Modify + change items) and pushes `commit` with ADR-0011's flags, then drains the
    // tool event queue. Marks the editor broken if KiCad fails. `extraCommitFlags` adds flags for the
    // one push (SKIP_CONNECTIVITY | ZONE_FILL_OP for refill work), which the caller pairs with its own
    // BuildConnectivity after.
    void Commit(BOARD_COMMIT& commit, const std::function<void()>& stage, int extraCommitFlags = 0);

    // D1-T12: the RestoreRouting phases that go through Commit (they are defined in
    // BoardEditorRouting.cpp, next to RestoreRouting, and use no state beyond the editor's own; the
    // exact flags and staging order are in the definitions). SwapTracks takes the record's created
    // items off the board, stages the re-made ones on, puts the nets back and frees the taken-off
    // items (SKIP_UNDO, as in ImportRouting): ours first, then KiCad's own; and gives `keep`
    // (routing::NetsToKeep, with the items KiCad re-netted in its push). PutTracksInRecordedOrder
    // re-adds every track in the record's board order; RelinkMemberships links each recorded member with
    // its group again (one commit, BACKLOG B147); RestoreFillsAndOverrides restores the saved
    // fills or refills, then the pad/via overrides, then the connectivity (one step, as the refill
    // tool does it). PushFinalNets puts back the net each item of `keep` (routing::NetsToKeep) had before the
    // edit, if KiCad changed it on the way (B491), and records that and what KiCad re-nets on its last push
    // of the restore (`changedByKicad`: the items and the nets they had).
    // The nets the restore knows from before the edit (B491): the record's net changes' items (as
    // routing::CheckNetChanges gives them) and the re-made items with their texts' nets.
    struct KnownNets
    {
        const std::vector<BOARD_CONNECTED_ITEM*>* netItems = nullptr; // never null
        const std::vector<routing::ItemNet>* remadeNets = nullptr;    // never null
    };
    void SwapTracks(const RoutingRecord& record, const std::map<std::string, PCB_TRACK*>& created,
                    std::vector<std::unique_ptr<PCB_TRACK>>& remade, const KnownNets& known,
                    RoutingResult& into, std::vector<NetChange>& netChanges,
                    std::vector<routing::ItemNet>& keep);
    void PutTracksInRecordedOrder(const std::vector<std::string>& order);
    void RelinkMemberships(const std::vector<routing::MemberLink>& links);
    void RestoreFillsAndOverrides(const std::shared_ptr<const SavedZoneFills>& fills,
                                  const std::vector<ZoneOverrideSnapshot>& zoneOverrides);
    [[nodiscard]] std::vector<NetChange> PushFinalNets(const std::vector<routing::ItemNet>& keep,
                                                       std::vector<routing::ItemNet>& changedByKicad);

    // The shared part of ImportRouting and ImportTracks (M7-T3, in BoardEditorRouting.cpp): saves what the
    // edit may change (ADR-0012), runs `stage` on one commit with the engine-ID maker armed, records what the
    // commit created and removed (and frees the removed items: SKIP_UNDO hands them over), refills the copper
    // zones in a second commit, and fills in the rest of the record and the result.
    [[nodiscard]] RoutingResult ImportStaged(std::uint64_t loadFingerprint, std::uint64_t revision,
                                             const std::function<void(RecordingCommit&)>& stage);
    // The refill both ImportStaged and RefillAllZones end with (in BoardEditorRouting.cpp): every copper zone
    // filled in one commit pushed without a connectivity update (KiCad's refill tool doesn't change the
    // ratsnest), then the connectivity rebuilt; the zone count and its time into `into`.
    void RefillCopperZones(RoutingResult& into);

    BOARD* m_board; // never null (set from a reference)
    // ADR-0011: one bare TOOL_MANAGER (no view, no frame, no tools); the exception to S-14.
    std::unique_ptr<TOOL_MANAGER> m_toolManager;
    std::map<std::string, FOOTPRINT*> m_footprintsById; // footprints are never added or removed in M2
    bool m_isBroken = false;                            // KiCad failed inside a commit
};

} // namespace perfboard::kicad
