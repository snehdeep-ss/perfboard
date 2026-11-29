// Session: one board being designed. It owns the loaded board, the BoardEditor that changes it, the
// Journal of every change, and our board model (model::Board, M4-T6), which the planner reads (M4-T14). After
// every commit it re-reads the footprints the commit touched into the model.
//
// - Apply(transaction): plan (TransactionPlanner), ONE commit (BoardEditor), a journal entry, an ApplyResult.
// - Dry run: commit, measure, take it back exactly (ADR-0005 as amended); revision and journal unchanged.
// - Undo(to): one commit per step of Journal::UndoPath (one in all without route entries), an undo entry;
//   the board is back at revision `to`.
// - OptimizePlacement(request): a placement search on the model, and the winner applied as one transaction.
// - Route(request): Freerouting on the board, its session taken in as one ROUTE entry (D1-T13).
// - Refill(...), or Apply with checks.refillZones: every copper pour refilled as one REFILL entry (M5-T10).
// - Replay(...): a fresh session on the same board re-runs a journal and must end the same.
// - SaveCopy(file): the board as it is now, as a NEW KiCad file with its project (D1-T17, BoardWriter).
//
// One session per process (ADR-0004; one BoardLoader at a time), inside a running HeadlessProgram. Not
// thread-safe. Errors: core::EngineException for bugs and KiCad failures (Zone B); everything the
// caller got wrong comes back in the result (ErrorInfo), never as an exception.
//
// Built as its own object target (perfboard_kernel_session): it needs perfboard_kicad, and the rest of
// the kernel and its unit tests must link without KiCad (README.md).

#pragma once

#include "perfboard/kernel/Analysis.hpp"
#include "perfboard/kernel/FindingSet.hpp"
#include "perfboard/kernel/Journal.hpp"
#include "perfboard/kernel/PictureMarks.hpp"
#include "perfboard/kernel/PlacementRequest.hpp"
#include "perfboard/kernel/RouteRequest.hpp"
#include "perfboard/kernel/SessionTypes.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kicad/BoardDowngrade.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardFingerprint.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/BoardRenderer.hpp"
#include "perfboard/kicad/BoardViews.hpp"
#include "perfboard/kicad/BoardWriter.hpp"
#include "perfboard/kicad/ModelBuilder.hpp"
#include "perfboard/kicad/OpenFacts.hpp"
#include "perfboard/kicad/ScopedDrc.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/model/Copper.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

class BOARD;

namespace perfboard::kicad {
class BoardLoader;
} // namespace perfboard::kicad

namespace perfboard::kernel {

struct Plan; // TransactionPlanner.hpp

class Session
{
public:
    // Loads the board. Throws core::EngineException if it can't be loaded (see BoardLoader), and k_Conflict
    // when two of its parts share an ID (L1-F3: kicad::BuildModel can't model them; nothing is repaired).
    Session(const std::filesystem::path& boardPath, SessionOptions options);
    ~Session();

    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;
    Session(Session&&) = delete;
    Session& operator=(Session&&) = delete;

    // With `transaction.checks.scopedDrc` (M5-T9), a committed edit is checked at once: the scoped DRC of
    // what it changed (RunScopedDrc()) and what that did to the findings kept since the last full DRC
    // (FindingSet: new, changed, resolved), in ApplyResult::check. The check reads only: the journal and the
    // next drawn KiCad ID are the same with it on or off. An edit committed without a check leaves the kept
    // findings unknown until the next full DRC.
    //
    // With `transaction.checks.refillZones` (M5-T10, B7, B8), every copper pour is refilled after the ops'
    // commit, as its own journal entry of kind REFILL (so an undo can step over it), or alone when the
    // transaction has no ops, or allows partial and every op was refused
    // (kicad::BoardEditor::RefillAllZones); not when an all-or-nothing transaction refused an op, and never
    // in a dry run (the planner's UNSUPPORTED_CHECK). The answer is then the refill's revision, its
    // ApplyResult::refill, and the pours fresh at it; a check asked for checks the ops' edit (a refill alone
    // moved no part: ApplyResult::whyNotChecked says so). Refused first, nothing changed: two pours KiCad's
    // fill can't put in an order (ZONES_TIED, B601, naming them; its fill would wait forever), and a journal
    // without room for every entry the call makes (JOURNAL_FULL). After a refill the findings kept since the
    // last full DRC are no longer known (B614: the fills decide which pads are joined and what a pour's
    // findings are), and a scoped DRC never looks at pours: a full DRC (RunDrc) checks them and starts the
    // kept findings again.
    //
    // L1-F3 (B612): on a board loaded with parts, tracks or vias whose ID is not their own (a part with the
    // all-zero ID, or one whose ID a track or another kind of item has; two parts with one ID don't load),
    // every call that would change the board (Apply with a change or a refill, a dry run too;
    // OptimizePlacement; Route, ImportRoute, ImportTracksRoute) is refused first, nothing changed
    // (SHARED_ITEM_IDS, naming them): BoardEditor, the model, the undo snapshots, the routing record and the
    // findings find items by ID, so an edit could land on, or be undone onto, another item. Views, DRC,
    // pictures and exports still work.
    [[nodiscard]] ApplyResult Apply(const Transaction& transaction);

    // M5-T10: a refill alone, as Apply with no ops and checks.refillZones: `expectRevision` and `intent` as a
    // transaction's. What replay does with a REFILL entry (its fills after it must come out the same).
    [[nodiscard]] ApplyResult Refill(const std::string& intent, std::optional<std::uint64_t> expectRevision);

    // Brings the board back to its state at `toRevision` as a new revision. Rejected (in the result) for
    // the current revision (NOTHING_TO_UNDO), a revision past the head (UNKNOWN_REVISION) or a too long
    // intent (TEXT_TOO_LONG). Apply and Undo both answer JOURNAL_FULL once the journal holds
    // SessionOptions::maxJournalEntries entries (a dry run is never refused for it); L1-F2: Apply (and
    // every other call that adds an entry) once the journal holds SessionOptions::maxJournalBytes, and Undo
    // once its own size would take the journal past that limit and its margin (a quarter more); as for any
    // transaction error, every op is then SKIPPED, also one the planner rejected. One commit per step of
    // Journal::UndoPath (D1-T13): a routing step needs its in-memory record (a journal read from a file is
    // only replayed), and a step that fails after an earlier one changed the board breaks the session.
    // `checks` (M5-T9): scoped_drc checks the undo as Apply checks an edit; refill_zones and
    // render_thumbnail are refused (UNSUPPORTED_CHECK; a refill is an Apply of its own). An undo over a route
    // or a refill can't be checked (B262; a scoped DRC never looks at pours): it is committed with no check
    // (ApplyResult::check unset, whyNotChecked says why), and the kept findings become unknown. An undo
    // brings back the pours' fills of the revision it goes back to, those of zones inside parts too (B477).
    [[nodiscard]] ApplyResult Undo(std::uint64_t toRevision, const std::string& intent,
                                   const CheckPolicy& checks = {});

    // Runs a placement job on the model at the head (solvers::PlacementSearch from the board as it is,
    // D1-T7) and applies the winner as ONE transaction of PlaceAt ops (MakePlacementTransaction) through
    // Apply, like any edit: one journal entry, whose intent names the job (JobIntent); undo and replay as
    // usual (replay applies the ops again, it never searches). Refused in the result, before any search, for
    // the planner's branch and revision errors, a full journal (not for a dry run) or a bad job
    // (ResolveJob); after the search, with nothing changed, when the winner is not legal
    // (PLACEMENT_NOT_LEGAL, naming its illegal parts) or when `control` cancelled it (JOB_CANCELLED). If
    // the winner moves nothing, nothing is committed. `control` (D1-T8; may be null) shows the search's
    // progress to another thread and lets it cancel; it must outlive the call.
    [[nodiscard]] OptimizeResult OptimizePlacement(const PlacementRequest& request,
                                                   solvers::SearchControl* control = nullptr);

    // Routes the board at the head with the router the request names: Loom by default (M7b-T16, the user's
    // Q26 a; below), or Freerouting by name. The refusals before a router starts (branch, revision, intent,
    // budgets, a full journal) are the same for both. With router "freerouting": through Freerouting
    // (kicad::RunFreerouting with SessionOptions::routerLauncher, in its box), taking the session it gives in
    // as ONE journal entry of kind ROUTE (ImportRoute). Refused in the result, before Freerouting starts, for
    // the planner's branch and revision errors, a too long intent, pass budget or time budget out of range
    // (INVALID_JOB) or a full journal; after it, with nothing changed, for ROUTER_UNAVAILABLE (no launcher,
    // or its box can't start: the hint says what to do), ROUTER_TIMEOUT (the time budget), JOB_CANCELLED
    // (`cancel` set; it must outlive the call) and ROUTER_FAILED (the export failed, Freerouting gave no
    // session, or KiCad can't read it).
    //
    // With `request.router` "loom" (M7-T5, ADR-0020; the default): Loom instead. The global router plans each
    // net's shortest tree (solvers::NetTrees) on the layers the job and the board's rules allow; Loom 2.0
    // (M7b-T8, SessionLoom.cpp) draws on its own copper: a first pass along each plan, up to 10 passes over
    // the ones left, a via clean-up, then, if the job turns it on (RouteRequest::loomFallback; off by
    // default), one try by KiCad's router in shove mode for each one still left (the fallback); the tracks
    // are taken in as ONE ROUTE entry (ImportTracksRoute). Between connections `cancel` and the time budget
    // are looked at (JOB_CANCELLED, ROUTER_TIMEOUT; nothing changed), except that a time stop in the passes
    // or the clean-up takes the best drawing so far in (LoomStats::isRipUpCutShort, the proto's
    // RouteReport.rip_up_cut_short). Refused first: an unknown router or Loom with allow_rip_up alone
    // (INVALID_JOB, the hint names Freerouting), a layer that isn't one of the board's copper layers
    // (INVALID_JOB), and a field the router doesn't take (UNSUPPORTED_FIELD: allowed_layers or loom_fallback
    // with Freerouting, max_passes with Loom).
    [[nodiscard]] RouteResult Route(const RouteRequest& request, const std::atomic<bool>* cancel = nullptr);

    // Takes a routing session in as ONE ROUTE entry, without running a router: what Route does after
    // Freerouting, and what replay does with a ROUTE entry. kicad::BoardEditor::ImportRouting makes the edit
    // (its created items get the IDs of the new revision); the entry keeps `run`, the session text and the
    // routing step that reverses it. Refused in the result, nothing changed, for the revision and intent
    // errors Route has, a full journal, and ROUTER_FAILED: a session whose sha256 isn't `run.outputSha256`,
    // or one KiCad can't read.
    [[nodiscard]] RouteResult ImportRoute(const kicad::RouterRun& run, const std::string& session,
                                          const std::string& intent,
                                          std::optional<std::uint64_t> expectRevision);

    // Takes Loom's tracks in as ONE ROUTE entry, without drawing (M7-T5): what Route does after Loom, and
    // what replay does with a Loom ROUTE entry. kicad::BoardEditor::ImportTracks makes the edit (from a
    // cleared board); the entry keeps `run` and the track list. Refused in the result, nothing changed, for
    // the errors ImportRoute has: ROUTER_FAILED for a track list whose sha256 isn't `run.outputSha256`, or
    // one the board refuses (an unknown net, a layer it hasn't, ...).
    [[nodiscard]] RouteResult ImportTracksRoute(const kicad::RouterRun& run,
                                                const std::vector<kicad::TrackData>& tracks,
                                                const std::string& intent,
                                                std::optional<std::uint64_t> expectRevision);

    // The board itself: a door for tests only, never for engine code (Loom's tests read thermal joins,
    // routing facts and tracks through it: LoomKeepTest, LoomThermalJoinsTest, SessionRouteTest). A read-only
    // way to ask for thermal joins would close it (B410 point 6, Loom's milestones). Left by the M5-T3 spike;
    // named for tests since M5-T8b.
    [[nodiscard]] BOARD& GetBoardForTests() noexcept;

    [[nodiscard]] std::uint64_t GetHeadRevision() const noexcept { return m_journal.GetHeadRevision(); }
    [[nodiscard]] const Journal& GetJournalConst() const noexcept { return m_journal; }
    [[nodiscard]] const JournalHeader& GetHeaderConst() const noexcept { return m_header; }
    [[nodiscard]] const kicad::BoardMetrics& GetMetricsConst() const noexcept { return m_metrics; }

    // Every footprint as KiCad has it now, sorted by ID: the `run` command's footprint list (not the AI view,
    // ViewFootprints). Read from the board on each call; refused, like the views, once the session is broken.
    [[nodiscard]] std::vector<kicad::FootprintInfo> ListFootprints() const;

    // Our model of the board at the head: built at load, its touched parts re-read after every commit (also
    // both commits of a dry run).
    [[nodiscard]] const model::Board& GetModelConst() const noexcept { return m_model; }
    // Our model of the board as it was opened, never changed (D1-T9: decoupling pairs follow the engineer's
    // own layout, fixed for the session, so no edit or search changes them).
    [[nodiscard]] const model::Board& GetModelAsOpenedConst() const noexcept { return m_modelAsOpened; }

    // A new model built from the board as it is now (kicad::BuildModel), with its self-check against KiCad.
    // For checks: the kept model must equal it (M4 exit check 3).
    [[nodiscard]] kicad::ModelBuildResult BuildModelFromBoard();

    // 3-84 ms on our test boards (it writes the whole board into memory).
    [[nodiscard]] kicad::BoardFingerprint ComputeFingerprint();
    // The fingerprint and a SHA-256 of the same text (D1-T17d), at the same cost.
    [[nodiscard]] kicad::BoardHashes ComputeHashes();

    // Every layer the board has turned on, and whether anything is drawn on it (D1-T17d).
    [[nodiscard]] std::vector<kicad::BoardInspector::BoardLayer> ListLayers() const;
    // The board's items counted at the head (kicad::BoardInspector::CountItems): M5-T15 (B254) adds the
    // pours, the filled pours and the parts with copper beyond their pads, for GetMetrics.
    [[nodiscard]] kicad::BoardInspector::ItemCounts CountItems() const;
    // M5-T15 (B46): the board's copper at the head (tracks, arcs, vias, the copper zones' fills, the stackup:
    // model::Copper, kicad::ReadCopper), as cold arrays beside the model, with the fills' age in it
    // (model::Copper::AreFillsStale, from GetPourAgeConst: a part moved since the last route or refill).
    // Read on the first ask, and again on the first ask after any commit (an edit, a route, a refill, an
    // undo), so it is never older than the head and costs nothing until asked: no open, edit or search pays
    // for it (the lead's decision, 2026-11-19). The reference stays valid for the session; what it holds is
    // replaced by the first call after a commit. While it is read again, the old copper and the new one are
    // both held for a moment (twice its memory: about 21 MiB on vme-wren).
    [[nodiscard]] const model::Copper& GetCopperConst();
    // M5-T18: the physics estimates `ask` names (kernel::RunAnalyses: power loops, return paths, tracks too
    // thin) on the board at the head, kept to its scope: our model, the copper as GetCopperConst() gives it
    // (the fills as they are: stale after a placement edit, which the answer says), and for the too-thin
    // check with currents the pads' copper (kicad::ReadRoutingApart, read again on the first such ask after a
    // commit, as the copper). Refused in the answer (AnalysisAnswer::error), nothing read: a scope naming a
    // group or a region name (REF_KIND_NOT_ALLOWED), or a part or net the board hasn't (UNKNOWN_REF). Reads
    // only: the journal, the fingerprint and the next drawn KiCad ID are the same with it or without
    // (SessionAnalyze.cpp).
    [[nodiscard]] AnalysisAnswer Analyze(const AnalysisAsk& ask);
    // L1-T4: what the board came with when it was loaded and what it asks for that perfboard doesn't do (the
    // facts behind the warnings at open; kicad::ReadOpenFacts, with the load's own list of shared IDs,
    // L1-F3). Read it right after the open: it reads the board as it is (its parts' pads and pours don't
    // change with an edit, its rules and project never do).
    [[nodiscard]] kicad::OpenFacts ReadOpenFacts();

    // The board at the head as KiCad files, in memory (D1-T17d: the Export call): the board, its project and
    // its rules file, named after the board file the session opened (kicad::ExportBoardFiles).
    [[nodiscard]] std::vector<kicad::ExportedFile> ExportKicadFiles();
    // L1-T3: the same files, and from them the board for an older KiCad (kicad::DowngradeBoardFiles: KiCad's
    // own downgrade, its refusals in the answer). It works from the exported files on a thread of its own, so
    // the board, the journal, the fingerprint and the next KiCad ID this thread draws are as before. Throws
    // as ExportKicadFiles, and core::EngineException k_InvalidArgument for a target KiCad doesn't know (ask
    // IsKicadTarget first).
    struct KicadExport
    {
        std::vector<kicad::ExportedFile> files; // the newest format, as ExportKicadFiles
        kicad::Downgrade downgrade;
    };
    [[nodiscard]] KicadExport ExportKicadFilesFor(const kicad::DowngradeAsk& ask);
    // L1-T3: whether KiCad can write a board for `target` (a name or ID, any case), and the names it knows.
    [[nodiscard]] static bool IsKicadTarget(const std::string& target);
    [[nodiscard]] static std::string KicadTargetNames();

    // What a full DRC does to the findings an edit's check compares with (M5-T9).
    enum class FindingBase : std::uint8_t {
        k_Renew, // a complete full DRC becomes their new base (every caller but a check of the kept findings)
        k_Keep,  // they stay as they are: for a program that judges them against a full DRC
    };
    // A full DRC of the board at the head, with the board's own rules (M3-T7). Changes nothing the journal or
    // the fingerprint sees (KiCad adds no markers to the board).
    [[nodiscard]] kicad::BoardInspector::DrcResult RunDrc(FindingBase base = FindingBase::k_Renew);
    // M5-T9: the findings kept since the last full DRC, brought up to date by every checked edit.
    [[nodiscard]] const FindingSet& GetFindingsConst() const noexcept { return m_findings; }
    // M5-T9: how old the copper pours' fills are at the head.
    [[nodiscard]] const PourAge& GetPourAgeConst() const noexcept { return m_pourAges.back(); }

    // M5-T7a (B5): the scoped DRC of what the head's journal entry changed, an edit or an undo
    // (kicad::ScopedDrc): the parts it moved, each with its box just before the entry (kept in memory beside
    // the entry, never in the journal), and the items KiCad re-netted in it. Its findings are the full DRC's
    // about those (severity, exclusions, names as RunDrc gives them), less the types it lists as not checked
    // and the findings that name a pour (GetPourIdsConst). Refused in the answer (UNSUPPORTED_SCOPE) at
    // revision 0, for an entry that changed tracks (a route, or an undo over one: B262) and for a refill or
    // an undo over one (M5-T10: no part moved, and pours are never looked at). Reads only: changes nothing
    // the journal, the fingerprint or the next drawn KiCad ID sees (B447). In SessionScopedDrc.cpp; Apply
    // doesn't call it yet (M5-T9). A board whose rules file doesn't read still opens: its scoped answers then
    // list every type not checked (kicad::NotCheckedReason::k_RulesUnreadable).
    [[nodiscard]] ScopedDrcAnswer RunScopedDrc();
    // M5-T8b: the scoped DRC of parts named, not of an edit (RunDrc's items and region scope;
    // kicad::ScopedDrc::RunOnParts): the parts where they stand, at any revision (after a route too). Its
    // findings are the full DRC's that name an item of those parts or of their place view, and its
    // unconnected_items on their nets (per net: B284), less the types it lists as not checked and the
    // findings that name a pour. Refused in the answer: a track, via or net (UNSUPPORTED_SCOPE, B262: tracks
    // and vias come in M7), a group, a region name or another item (REF_KIND_NOT_ALLOWED: never a scoped
    // check's), no such part (UNKNOWN_REF), a region no part meets (EMPTY_SCOPE), more than k_maxScopeParts
    // parts (SCOPE_TOO_BIG). A refdes several parts share names all of them. Reads only, as RunScopedDrc().
    [[nodiscard]] ScopedDrcAnswer RunScopedDrc(const DrcScope& scope);
    // The most parts a check of parts named takes (M5-T8b's review). A scoped check is for what an AI just
    // moved or looks at: a few parts, a block of a design at most (an edit's five parts, a regulator with its
    // capacitors and coil, a connector with its protection). Past that its near view grows towards the whole
    // board, and a full DRC is both the honest check and about as fast.
    static constexpr std::size_t k_maxScopeParts = 64;
    // Every DRC type KiCad has, by its rule key, sorted (kicad::ScopedDrc::GetAllTypesConst).
    [[nodiscard]] const std::vector<std::string>& GetDrcTypesConst() const noexcept
    {
        return m_scopedDrc->GetAllTypesConst();
    }
    // Of them, the schematic parity check's: no DRC of ours looks for them (no schematic yet).
    [[nodiscard]] const std::vector<std::string>& GetSchematicDrcTypesConst() const noexcept
    {
        return m_scopedDrc->GetSchematicTypesConst();
    }
    // The board's pours, by ID: a finding that names one is "pending refill" in a scoped DRC.
    [[nodiscard]] const std::set<std::string>& GetPourIdsConst() const noexcept
    {
        return m_scopedDrc->GetPourIdsConst();
    }
    // The parts that carry a board edge, by ID: a scoped DRC of an edit that moves one leaves the outline
    // types not checked (M5-T7b).
    [[nodiscard]] const std::set<std::string>& GetEdgePartIdsConst() const noexcept
    {
        return m_scopedDrc->GetEdgePartIdsConst();
    }
    // The parts that carry a keepout, by ID: a scoped DRC of an edit that moves one judges its place view
    // again (M5-T8a).
    [[nodiscard]] const std::set<std::string>& GetKeepoutPartIdsConst() const noexcept
    {
        return m_scopedDrc->GetKeepoutPartIdsConst();
    }

    // Every footprint at the head as the AI views show it (M3-T8), in KiCad's board order.
    [[nodiscard]] std::vector<kicad::FootprintView> ViewFootprints() const;
    // The net named `name` at the head, or nothing if the board has none (M3-T9).
    [[nodiscard]] std::optional<kicad::NetView> ViewNet(const std::string& name) const;
    // Every unrouted connection at the head (M3-T9).
    [[nodiscard]] std::vector<kicad::UnroutedConnection> ViewUnrouted() const;
    // A picture of the board at the head (D1-T3; kicad::BoardRenderer), with `marks` worked out first
    // (D1-T15, PictureMarks.hpp: DRC marks run a full DRC). Changes nothing the journal or the fingerprint
    // sees. Throws core::EngineException k_InvalidArgument for a bad spec or a net the board doesn't have.
    // `spec.marks` is replaced by what `marks` asks for. (In SessionPictures.cpp.)
    [[nodiscard]] Picture Render(kicad::RenderSpec spec, const PictureMarks& marks = {});

    // Writes the board as it is now to `target` (a new .kicad_pcb) with a copy of its project, so it opens in
    // KiCad with the same rules (kicad::SaveBoardCopy; it never writes over a file). The board itself is
    // unchanged. Throws core::EngineException (k_InvalidArgument, k_Conflict, k_IoError).
    void SaveCopy(const std::filesystem::path& target);

    // Loads `boardPath` in a NEW session and re-runs `journal`. No other session may exist (one board per
    // process). Each entry must give the same revision, snapshots and undo steps (the nets KiCad changed by
    // itself compared per item, B173; and the fingerprint, if the entry has one). A ROUTE entry is taken in
    // again from its session text (ImportRoute): replay never runs a router. `atEnd`, if given, gets the
    // session and the result once every entry has replayed (e.g. to save the board when it matches), before
    // the session closes.
    using ReplayEnd = std::function<void(Session&, const ReplayResult&)>;
    [[nodiscard]] static ReplayResult Replay(const std::filesystem::path& boardPath,
                                             const JournalHeader& header, const Journal& journal,
                                             const ReplayEnd& atEnd = {});

private:
    void CheckUsable() const;
    // JOURNAL_FULL if `entries` more entries would pass SessionOptions::maxJournalEntries, else nothing.
    [[nodiscard]] std::optional<ErrorInfo> CheckEntryCount(std::uint64_t entries) const;
    // JOURNAL_FULL if `entries` more entries would pass SessionOptions::maxJournalEntries, or (L1-F2) the
    // journal already holds SessionOptions::maxJournalBytes or more, else nothing. Asked before every call
    // that adds entries, except an undo (CheckUndoRoom).
    [[nodiscard]] std::optional<ErrorInfo> CheckJournalRoom(std::uint64_t entries = 1) const;
    // L1-F2: an undo's room: the entry cap, and the undo memory with an undo's margin (a quarter of the
    // limit, k_undoMarginDivisor): JOURNAL_FULL if the journal plus `undoBytes` (MeasureSteps of its path)
    // would pass it, else nothing. So an undo (and a redo) still works for a while once other changes are
    // refused.
    [[nodiscard]] std::optional<ErrorInfo> CheckUndoRoom(std::uint64_t undoBytes) const;
    // M5-T10: before a refill commits anything: room for the call's `entries`, and no two pours KiCad's fill
    // can't put in an order (ZONES_TIED, B601).
    [[nodiscard]] std::optional<ErrorInfo> CheckRefill(std::uint64_t entries) const;
    // L1-F3 (B612): SHARED_ITEM_IDS when the board as loaded has parts, tracks or vias whose ID is not their
    // own (m_sharedIdItems), else nothing. Asked first by every call that would change the board.
    [[nodiscard]] std::optional<ErrorInfo> CheckItemIds() const;
    // CheckItemIds, then CheckJournalRoom (one entry): the first refusal of a call that commits one entry.
    [[nodiscard]] std::optional<ErrorInfo> CheckItemIdsAndRoom() const;
    // Apply's placement part, once checked: the ops' commit, its journal entry and its check (FinishEdit); a
    // dry run's commit taken back instead.
    void CommitPlacement(const Transaction& transaction, const Plan& plan, ApplyResult& result);
    // Apply's refill part (M5-T10): the refill, its REFILL entry, the pours fresh, the kept findings
    // forgotten (B614); `metricsBefore`: the head's metrics before the whole call (for metricsDelta).
    // `isAlone`: no ops were committed before it. A KiCad failure inside it breaks the session (a refusal
    // before any change, k_Conflict, does not), and is thrown on.
    void CommitRefill(const Transaction& transaction, bool isAlone, const kicad::BoardMetrics& metricsBefore,
                      ApplyResult& result);
    // Undo's refusals (its doc comment) before its steps are known, the first that applies, else nothing.
    [[nodiscard]] std::optional<ErrorInfo> CheckUndo(std::uint64_t toRevision, const std::string& intent,
                                                     const CheckPolicy& checks) const;
    // M5-T9: the pours' age after a placement edit of `changes` that became `revision`: stale since it,
    // unless they were stale already or the edit only locked or unlocked parts.
    [[nodiscard]] PourAge PourAgeAfterEdit(std::uint64_t revision,
                                           const std::vector<kicad::PlacementChange>& changes) const;
    // Route's Loom branch (SessionLoom.cpp: M7-T5, M7-T11).
    [[nodiscard]] RouteResult RouteWithLoom(const RouteRequest& request, const std::atomic<bool>* cancel);
    // The end both route imports share (ImportRoute, ImportTracksRoute): `entry`, with the router's facts
    // already in it, becomes the ROUTE entry at `revision` with `imported`'s undo step, and the head's
    // metrics move on. The result has everything but its duration.
    [[nodiscard]] ApplyResult CommitRoute(JournalEntry entry, const kicad::RoutingResult& imported,
                                          std::uint64_t revision);
    // Re-reads the footprints a commit touched into the model; adds its time to `result`. If the model can't
    // follow (kicad::RefreshParts throws), the session is broken.
    void RefreshAfterCommit(const std::vector<kicad::FootprintSnapshot>& touched, ApplyResult& result);
    // Each footprint in `after` once, by refdes, sorted (the proto's diff.modified).
    [[nodiscard]] std::vector<std::string>
    ModifiedRefdes(const std::vector<kicad::FootprintSnapshot>& after) const;
    void FinishCommit(const kicad::CommitResult& commit, ApplyResult& result) const;
    // Applies one step of an undo path; returns the step that reverses it (the redo step) and adds what it
    // changed to `after` and `result`. A step that fails after an earlier one changed the board breaks the
    // session (the board then matches no revision).
    [[nodiscard]] UndoStep ApplyUndoStep(const UndoStep& step, std::vector<kicad::FootprintSnapshot>& after,
                                         std::vector<kicad::PartBox>& boxesBefore, ApplyResult& result);
    [[nodiscard]] std::optional<kicad::BoardFingerprint> EntryFingerprint();
    // M5-T9: after a committed placement edit or undo (the head's entry), its scoped check and the kept
    // findings' update into `result` when `shouldCheck`; else the kept findings become unknown. Also the
    // pours' age of the new head (`pours`). In SessionScopedDrc.cpp.
    void FinishEdit(bool shouldCheck, PourAge pours, ApplyResult& result);

    std::unique_ptr<kicad::BoardLoader> m_loader;
    std::unique_ptr<kicad::BoardEditor> m_editor;
    std::unique_ptr<kicad::ScopedDrc> m_scopedDrc;
    model::Board m_model;         // kept up to date after every commit (only the parts it touched)
    model::Board m_modelAsOpened; // a copy of m_model at load, never changed
    Journal m_journal;
    JournalHeader m_header;
    SessionOptions m_options;
    kicad::BoardMetrics m_metrics; // at the head
    // M5-T7a: the parts the entry at m_boxesRevision moved, each with its box just before it (an undo's:
    // before its first step). For RunScopedDrc; never in the journal.
    std::vector<kicad::PartBox> m_boxesBefore;
    std::uint64_t m_boxesRevision = 0;
    FindingSet m_findings; // M5-T9: empty with no base until a full DRC
    // M5-T9: the pours' age at each revision, by revision (an undo takes the one of where it goes back to).
    std::vector<PourAge> m_pourAges;
    // A dry run could not take its change back (exactly), or the model could not follow a commit.
    bool m_isBroken = false;
    // M5-T15: the copper as read at m_copperRevision (GetCopper), or nothing yet.
    std::optional<model::Copper> m_copper;
    std::uint64_t m_copperRevision = 0;
    // M5-T18: the pads' copper as read at m_padCopperRevision (Analyze's too-thin check), or nothing yet.
    std::optional<model::RoutingFacts> m_padCopper;
    std::uint64_t m_padCopperRevision = 0;
    // L1-F3: the parts, tracks and vias whose ID is not their own, read once at load
    // (kicad::FindSharedIdItems); empty on every corpus board. No edit can add one.
    std::vector<kicad::SharedIdItem> m_sharedIdItems;
};

} // namespace perfboard::kernel
