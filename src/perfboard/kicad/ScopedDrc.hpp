// ScopedDrc: a DRC of what an edit changed (M5-T7a, B5; ADR-0019), made from the M5-T3 spike's near check.
//
// KiCad's own checks ("providers") run with the board's lists narrowed for the length of the run, then the
// lists are put back. Which items each provider sees (ScopedDrcView.hpp):
// - the providers that compare pairs of items (`physical_clearance` among them since M5-T8a): every track,
//   footprint and drawing within the board's reach of a moved part or a re-netted item (BoardReachNm), every
//   board edge, and the rule areas, but no copper pour (its fill is stale after a move: findings that name
//   one are left out, "pending refill");
// - the providers that look at one item at a time: only the moved parts (and the re-netted tracks and vias,
//   whose net class can judge them differently now);
// - the connectivity provider: the tracks of the touched nets and those near each part's old and new place.
// So a finding about an edit is found by the full DRC's own code; findings far from the edit are not looked
// at. The answer lists the types it checked and those it didn't, with the reason for each. An edit that
// moves a part carrying a board edge (a shape on Edge.Cuts or Margin) changes the outline for every item, so
// the types that read the outline are "not checked" for that edit (M5-T7b; k_outlineCodes in the .cpp).
//
// Things found by place or by name (M5-T8a):
// - A place part (a part that carries a keepout, or any part on a board whose rules find things by place:
//   intersectsArea, intersectsCourtyard and the like) changes, by moving, which rules hold for the items
//   under its old and new place, though they didn't move. For an edit that moves one, everything within the
//   reach of its old and new place is judged again, by every provider, against everything within the reach
//   of that (the place view), and the answer names those items (ScopedDrcResult::placeScope).
// - On a board with such rules, the narrowed runs still find every area and courtyard a rule names: every
//   zone stays in the lists, so does every part that carries one, and the courtyard index is of the whole
//   board.
// - A rule that uses fromTo() reads a cache only a full DRC builds, and its answer can change for tracks far
//   along a touched net. On a board with such a rule that sets anything the scoped run checks, every type is
//   "not checked" (k_FromToRule); one that sets only what a full DRC alone checks (a length, a skew) changes
//   nothing here.
//
// Its findings go through the full DRC's own steps (DrcViolations: severity, exclusions, names), so an
// excluded finding comes back excluded, as from BoardInspector::RunFullDrc. It works before any full DRC
// (B285): it sets up what KiCad's RunTests sets up. It never rebuilds connectivity (B173), changes no item,
// and draws no KiCad ID on the calling thread (B447): the library checks are not run (they can't change with
// a move, turn or flip, and their copy of a library footprint draws IDs; their types are "full DRC only"),
// and the throw-away shapes KiCad makes to report a finding get nil IDs. KiCad's thread pool runs at the size
// given at construction (k_scopedDrcThreads by default, KicadThreads.hpp).
//
// M5-T8b: the same check of parts named, not of an edit (RunOnParts, RunDrc's items and region scope): each
// part's box as it is now stands for its place before and after, nothing is re-netted, and the answer keeps
// only the findings that name an item of those parts or of their place view (unconnected items: per net).
//
// Call it on the board's thread, never while another KiCad call runs. No KiCad types in this header.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/KicadThreads.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <set>
#include <span>
#include <string>
#include <string_view>
#include <vector>

class BOARD;

namespace perfboard::kicad {

struct SpecialParts; // ScopedDrcView.hpp

// What an edit changed, as the commits that made it give it.
struct ScopedDrcEdit
{
    // Each part the edit touched, with its box just before the edit (CommitResult::boxesBefore). Any number.
    std::vector<PartBox> movedParts;
    // The items KiCad gave another net by itself in the edit (UndoRecord::netChanges). They haven't moved,
    // but what is near them is judged again, so they count as moved.
    std::vector<NetChange> reNetted;
};

// Why the scoped DRC doesn't check a type.
enum class NotCheckedReason : std::uint8_t {
    k_FullDrcOnly,     // a near view can't promise it (ADR-0019's table): only a full DRC checks it
    k_PendingRefill,   // it is about pour fills, which are stale after a move until a refill
    k_BoardEdgeMoved,  // the edit moved a part that carries a board edge, so the board outline changed for
                       // every item, near or far (M5-T7b); in a check of parts named, a part carries one, and
                       // its edge's findings with far items aren't looked at (M5-T8b): run a full DRC
    k_FromToRule,      // a rule of the board's uses fromTo(), whose answer can change far along a touched
                       // net, and sets something the scoped run would check (M5-T8a): run a full DRC
    k_RulesUnreadable, // the board's rules file didn't read (KiCad's engine refused it, or it doesn't parse
                       // again here), so which rules hold isn't known (M5-T8a's review): fix the file, run a
                       // full DRC
    k_NeedsSchematic,  // the board against its schematic (KiCad's schematic parity check): perfboard has no
                       // schematic yet, so no DRC of ours, full or scoped, looks for it (M5-T8b's review)
    k_NotShownYet,     // M5-T11's gate (exit check 4): the scoped run could check it, but the proof hasn't
                       // shown it yet, so only a full DRC checks it (NotShownYetTypes); the API gives it as
                       // full DRC only
};

// M5-T11's gate (exit check 4, the plan's rule): the types a scoped check could check but that the proof has
// not shown with enough findings that appeared or went away about an edit, sorted by rule key. They are "full
// DRC only" until a proof run shows them (ScopedDrc.cpp says how one comes back).
[[nodiscard]] std::span<const std::string_view> NotShownYetTypes() noexcept;

// M5-T8b: what an ID names, for a check of parts named (ScopedDrc::FindScopeItem).
enum class ScopeItemKind : std::uint8_t {
    k_Part,       // a part, or an item of a part (a pad, a field, a graphic): ScopeItem::partId
    k_TrackOrVia, // a track, an arc or a via: scoped checks of tracks and vias come in M7 (B262)
    k_Other,      // another item of the board (a zone, a drawing): a scoped check takes parts only
    k_Unknown,    // no item of the board has this ID
};

struct ScopeItem
{
    ScopeItemKind kind = ScopeItemKind::k_Unknown;
    std::string partId; // k_Part: the part's ID; else empty
};

struct TypeNotChecked
{
    std::string type; // KiCad's rule key, as DrcViolation::type
    NotCheckedReason reason = NotCheckedReason::k_FullDrcOnly;

    bool operator==(const TypeNotChecked&) const = default;
};

struct ScopedDrcResult
{
    // The findings, in the full DRC's form and counted as it counts them (excluded ones marked and counted
    // apart; DrcResult's fields), sorted by IsDrcOrderBefore. Only findings of `checkedTypes`, none that
    // names a pour. `librariesNotChecked` stays empty: the library checks don't run.
    BoardInspector::DrcResult drc;
    std::vector<std::string> checkedTypes;       // sorted
    std::vector<TypeNotChecked> typesNotChecked; // sorted by type; every other type KiCad has
    // The edit moved a board edge (in a check of parts named: a part carries one): the k_BoardEdgeMoved types
    // aren't checked.
    bool isBoardEdgeMoved = false;
    std::int64_t pourFindingsLeftOut = 0; // findings of checked types left out for naming a pour
    // M5-T8b, a check of parts named: findings of checked types the near view found that name none of the
    // parts (nor their place view), so the answer doesn't give them. 0 for an edit's check.
    std::int64_t nearFindingsLeftOut = 0;
    std::vector<std::string> danglingScope; // the tracks and vias whose dangling ends it checked, sorted
    // M5-T8a: when the edit moved a place part, the items in its place view, by ID, sorted: every finding of
    // a checked type that names one is in the answer, as for a moved part's own items. Empty otherwise.
    std::vector<std::string> placeScope;
    // The size of the pair run's view (tracks, parts and drawings it saw), and of the board's: counts only,
    // for the check program, to show what a place view costs (M5-T8a's review).
    std::int64_t pairViewItems = 0;
    std::int64_t boardItems = 0;
    std::vector<std::string> touchedNets; // the nets the edit touched, by name, sorted
    // Its time by part, on a steady clock (never in a journal). drc.durationMs is the whole run.
    double selectMs = 0.0;    // what is near, the setup KiCad's RunTests would do
    double cachesMs = 0.0;    // what the providers read, built for the near items only
    double providersMs = 0.0; // KiCad's providers
};

class ScopedDrc
{
public:
    // `board` must be loaded (BoardLoader, its DRC engine made) and outlive this object. Edits move parts
    // only (no part, zone or board edge comes or goes), so what this reads here stays true: the pours, the
    // parts it treats apart (board edges, keepouts, zones: m_special), whether the board's rules find things
    // by place or use fromTo(), and the type lists are read once, here (the rules file too: DrcRulesFile). A
    // rules file that doesn't read never stops the board from opening: every type is then "not checked"
    // (k_RulesUnreadable), while KiCad's full DRC runs with KiCad's own rules only, as KiCad does. A
    // future op that adds, removes or replaces footprints or zones must make this object again. `threads`:
    // KiCad's pool size for each run (at least 1).
    explicit ScopedDrc(BOARD& board, std::size_t threads = k_scopedDrcThreads);
    ~ScopedDrc(); // in the .cpp, where SpecialParts is whole
    ScopedDrc(const ScopedDrc&) = delete;
    ScopedDrc& operator=(const ScopedDrc&) = delete;
    ScopedDrc(ScopedDrc&&) noexcept;
    ScopedDrc& operator=(ScopedDrc&&) noexcept;

    // The IDs of the board's pours: every zone, a footprint's too, that isn't a rule area. A finding that
    // names one is "pending refill" (its fill is stale after a move), so the scoped answer leaves it out
    // (ScopedDrcResult::pourFindingsLeftOut); whoever compares with a full DRC leaves it out there too.
    [[nodiscard]] const std::set<std::string>& GetPourIdsConst() const noexcept { return m_pourIds; }

    // The IDs of the parts that carry a board edge (any graphic on Edge.Cuts or Margin). An edit that moves
    // one makes the outline types "not checked" (k_BoardEdgeMoved). A placement edit can't change which parts
    // these are: a flip keeps Edge.Cuts and Margin where they are.
    [[nodiscard]] const std::set<std::string>& GetEdgePartIdsConst() const noexcept { return m_edgePartIds; }

    // The IDs of the parts that carry a keepout (a rule area). An edit that moves one is judged on its place
    // view (ScopedDrcResult::placeScope), as on a board whose rules find things by place every edit is.
    [[nodiscard]] const std::set<std::string>& GetKeepoutPartIdsConst() const noexcept
    {
        return m_keepoutPartIds;
    }

    // The scoped DRC of `edit`, on the board as it is now (after the edit). const, as it keeps nothing of its
    // own, but the board's lists are narrowed while it runs (and put back). Throws core::EngineException:
    // k_NotFound for a part the board doesn't have; k_Internal if KiCad lacks one of the providers it runs (a
    // KiCad upgrade renamed one) or fails while setting up. A provider that fails part-way gives the findings
    // so far and drc.failure, as RunFullDrc does. The board's lists are put back on every way out.
    [[nodiscard]] ScopedDrcResult Run(const ScopedDrcEdit& edit) const;

    // M5-T8b: the scoped DRC of the parts `partIds` (each once, any order) as they are now, not of an edit:
    // each part's box now stands for its place before and after, nothing is re-netted, the parts' pads' nets
    // are the touched nets. The answer keeps only the findings that name an item of one of those parts or of
    // their place view (placeScope), and every unconnected_items finding on a touched net (KiCad picks which
    // pairs of a net it reports, so those are judged per net: B284). A part that carries a board edge leaves
    // the outline types not checked (k_BoardEdgeMoved, isBoardEdgeMoved): its edge's findings with far items
    // aren't looked at. Throws as Run.
    [[nodiscard]] ScopedDrcResult RunOnParts(const std::vector<std::string>& partIds) const;

    // M5-T8b: what the board item with this ID is, for a check of parts named. Reads only.
    [[nodiscard]] ScopeItem FindScopeItem(const std::string& id) const;

    // M5-T8b: the IDs of the parts whose box (KiCad's, as RunOnParts reads it) meets the box from `min` to
    // `max` (board axes; touching counts), sorted. Reads only.
    [[nodiscard]] std::vector<std::string> FindPartsMeeting(const PointNm& min, const PointNm& max) const;

    // Every DRC type KiCad has, by its rule key, sorted, less DRCE_TUNING_PROFILE_IMPLICIT_RULES (a code
    // KiCad uses to set severities, never a check). checkedTypes and typesNotChecked of any answer together
    // are these.
    [[nodiscard]] const std::vector<std::string>& GetAllTypesConst() const noexcept { return m_allTypes; }

    // KiCad's DRC providers a check runs, by name, in the order it runs them: first the near view's six
    // (k_needsNear's order: clearance, courtyard_clearance, hole_to_hole_clearance, silk_clearance,
    // solder_mask_issues, physical_clearance), then the part-only view's ten (k_needsPartOnly's order:
    // disallow, edge_clearance, footprint checks, hole_size, miscellaneous, text_dimensions, text_mirroring,
    // annular_width, width, diameter), then connectivity; the same on every board (none runs on a board where
    // nothing is checked). For the test that pins the list (M5-T13, B625: a provider put back, e.g. the
    // library check, changes no answer, only the time).
    [[nodiscard]] static std::vector<std::string> GetProvidersRun();

    // The types of KiCad's schematic parity check, sorted: no DRC of ours looks for them (k_NeedsSchematic).
    // A full DRC runs every other provider (BoardInspector::RunFullDrc passes KiCad no schematic).
    [[nodiscard]] const std::vector<std::string>& GetSchematicTypesConst() const noexcept
    {
        return m_schematicTypes;
    }

private:
    // Run and RunOnParts: with `isPartsCheck`, the answer keeps only the findings that name an item of a
    // moved part or of the place view.
    [[nodiscard]] ScopedDrcResult Check(const ScopedDrcEdit& edit, bool isPartsCheck) const;

    // The answer's checkedTypes, typesNotChecked and isBoardEdgeMoved for an edit that did or didn't move a
    // board edge.
    void ListTypes(bool isEdgeMoved, ScopedDrcResult& result) const;

    // The type lists, from KiCad's codes; with `boardWide`, every type it would check is not checked for that
    // reason, on every edit.
    void ReadTypes(std::optional<NotCheckedReason> boardWide);
    // For a type a provider here reports (`code`): why it isn't checked (the board's reason, or k_NotShownYet
    // for a type of k_notShownYet, whose code it keeps), or nothing if it is checked.
    [[nodiscard]] std::optional<NotCheckedReason>
    CheckedTypeReason(int code, const std::string& type, std::optional<NotCheckedReason> boardWide);

    BOARD* m_board;        // never null
    std::size_t m_threads; // KiCad's pool size for a run
    // The parts it treats apart (ScopedDrcView.hpp's SpecialParts), held as an incomplete type here so this
    // header stays free of KiCad's.
    std::unique_ptr<const SpecialParts> m_special;
    // Set when nothing is checked on this board, with the reason (k_FromToRule, k_RulesUnreadable).
    std::optional<NotCheckedReason> m_boardWideReason;
    std::set<std::string> m_pourIds;
    std::set<std::string> m_edgePartIds;           // the outline parts' IDs
    std::set<std::string> m_keepoutPartIds;        // the keepout parts' IDs
    std::vector<std::string> m_checkedTypes;       // a result's checkedTypes when no edge moved
    std::vector<TypeNotChecked> m_typesNotChecked; // a result's typesNotChecked when no edge moved
    std::vector<TypeNotChecked> m_outlineTypes;    // not checked when an edge moved, sorted by type
    std::vector<std::string> m_allTypes;           // every type KiCad has, sorted
    std::vector<std::string> m_schematicTypes;     // the schematic parity check's, sorted
    std::set<int> m_notShownCodes;                 // KiCad's codes of NotShownYetTypes()
};

} // namespace perfboard::kicad
