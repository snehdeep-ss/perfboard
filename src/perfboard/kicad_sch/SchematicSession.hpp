// SchematicSession: one schematic project in the worker, with its journal (M8b-T7; ADR-0030 points 5 and 6;
// the rules: "M8b-T7: the journal and undo rules" in docs/plan/milestones/M8b-schematic-engine.md).
//
// It holds the live schematic (a SchematicLoader), the transaction path on it (TransactionRunner: the design,
// the layout, the symbol texts) and the journal (schematic::SchematicJournal). The design and its journal are
// the truth (Q63 a); undo is a replay.
//
// Revision 0 is the start: a new, empty project the session makes in a scratch folder of its own (named
// k_newProjectName, so the same journal gives the same files in every process), or a project opened read
// only (Q64 a: it takes no transaction and no undo in M8b-1, READ_ONLY_PROJECT).
//
// Apply: plan, draw, push, prove (TransactionRunner). An accepted transaction that changed the design is one
// `apply` entry with its facts after: the layout text, the design digest, the push count, and the sha256 of
// each saved sheet. The sheets' hashes come from a real save (SaveSchematicCopy into a scratch folder,
// hashed, then removed): the bytes a user's copy would get, by the same writer. KiCad's in-memory writer
// (SCH_IO_KICAD_SEXPR::FormatSchematicToFormatter) skips the prettifier the file save runs, so its bytes are
// not the saved file's. A refused transaction, or one that changed nothing, makes no entry.
//
// UndoTo(N): a new project from the start, the journal's plan to N replayed (schematic::MakeReplayPlan) with
// no proof per step, each step's layout taken from the journal (M8b2-T7, T2.11 T7 rule 8: planned, then the
// edits to the journal's layout pushed; nothing is placed or routed again), and schematic::CheckReplayStep
// after each (the op results, the design digest, the layout
// text and the push count must equal the journal's), the proof once at the end, then the saved sheets'
// sha256 compared with revision N's. Equal: an `undo_to` entry. Any difference: REPLAY_DIFFERS naming the
// first step that differs, and the session is rebuilt to the head it was the same way (a replay of the head's
// plan); if even that fails, it throws k_Internal and refuses everything after.
//
// The push count (BACKLOG B530): KiCad's item IDs are seeded from it (SchematicEditor), and a replay makes
// the same pushes in the same order, so it reaches the same count, and the facts check that it does. A
// session never reopens its own saved files.
//
// Layout(sheets) (M8b2-T8): the named sheets laid out again at once, one push with both guards and the proof,
// a `layout` entry with its facts after. An undo across it takes its layout from the journal like any step
// (nothing laid out, placed or routed again); a replay lays it out again and must get the same text.
//
// Replay(journal): a session made from the journal's header replays every entry in turn, applies with no
// proof per step (each drawn again by DrawTransaction: the proof that the drawing is a function of the
// journal), re-layouts with no proof per step (laid out again by RelayoutSheets) and undos by UndoTo, and
// each entry it makes must be the journal's, line for line (schematic::ToJournalLine): the same results,
// facts and sheets' sha256. The proof runs once at the end. A difference stops it with REPLAY_DIFFERS naming
// the revision.
//
// Needs a running SchematicProgram, and no other SchematicLoader while it lives.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/kicad_sch/ProjectFolder.hpp"
#include "perfboard/kicad_sch/SchematicLoader.hpp"
#include "perfboard/kicad_sch/SchematicSaver.hpp"
#include "perfboard/kicad_sch/TransactionRunner.hpp"
#include "perfboard/schematic/ErcReport.hpp"
#include "perfboard/schematic/PipeProtocol.hpp"
#include "perfboard/schematic/SchematicJournal.hpp"
#include "perfboard/schematic/SchematicTransaction.hpp"
#include "perfboard/schematic/SheetView.hpp"
#include "perfboard/schematic/TransactionJson.hpp"
#include "perfboard/schematic/TransactionReport.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::kicad_sch {

// The name of a new project's files (perfboard.kicad_sch, perfboard.kicad_pro).
inline constexpr const char* k_newProjectName = "perfboard";

// The build the journal's header names (informative: a replay checks the facts, not the commits).
struct SessionStamp
{
    std::string engineCommit;
    std::string kicadPin;
};

// A journal header for a new, empty project.
[[nodiscard]] schematic::SchematicJournalHeader MakeNewProjectHeader(const SessionStamp& stamp);

// A journal header for a project opened read only: its root sheet (absolute) and the sha256 of every
// .kicad_sch and .kicad_pro file under its folder, by path relative to it. Throws core::EngineException
// (k_NotFound, k_IoError) if the files can't be read.
[[nodiscard]] schematic::SchematicJournalHeader
MakeOpenedProjectHeader(const std::filesystem::path& rootSheet, const SessionStamp& stamp);

// How a replay of a whole journal ended.
struct ReplayOutcome
{
    std::size_t entriesReplayed = 0;                // the entries that gave the journal's line again
    std::optional<schematic::SchErrorInfo> refusal; // REPLAY_DIFFERS at the first entry that did not
};

class SchematicSession
{
public:
    // Starts at the header's start (and keeps the header for the journal): a new, empty project, or the
    // opened project (whose files must still have the header's sha256: else k_Conflict). The header's seed
    // must be k_editSeedBase (else k_InvalidArgument). Throws core::EngineException as SchematicLoader and
    // MakeEmptyProject do.
    explicit SchematicSession(schematic::SchematicJournalHeader header);
    ~SchematicSession();

    SchematicSession(const SchematicSession&) = delete;
    SchematicSession& operator=(const SchematicSession&) = delete;
    SchematicSession(SchematicSession&&) = delete;
    SchematicSession& operator=(SchematicSession&&) = delete;

    // Plans, draws, pushes and proves one transaction; an accepted change is journaled (see the top). An
    // opened project refuses it (READ_ONLY_PROJECT). Throws core::EngineException as TransactionRunner::Run
    // does; if it threw after KiCad's schematic changed (B533), the session rebuilds the head from its
    // journal first.
    [[nodiscard]] schematic::TransactionReport Apply(const schematic::SchematicTransaction& transaction);

    // Brings back revision `revision`'s state as a new revision (see the top).
    [[nodiscard]] schematic::UndoReport UndoTo(std::uint64_t revision);

    // M8b2-T8, the re-layout ("tidy the whole sheet", T2.11 T8): the named sheets ("/" the root page; empty:
    // every page) laid out again at once (schematic::RelayoutSheets), pushed once with both guards and the
    // proof, and journaled as a `layout` entry of its own with its facts after, even when nothing moved. The
    // answer is a transaction's report with one op result ("layout") whose note names the sheets and says
    // that every part on them may have moved, and a page note for each page that grew or shrank. Refused with
    // nothing changed: READ_ONLY_PROJECT, UNKNOWN_SHEET (the hint lists the sheets), SHEET_FULL (a page does
    // not fit A1), and our own bugs' DRAWING_WOULD_JOIN, PROOF_FAILED and INTERNAL. The engine never calls it
    // by itself: a SHEET_FULL of a transaction names it as the cure, and the caller decides. Throws as Apply
    // does (K8's guard's k_Internal after the push: the head is rebuilt from the journal first).
    [[nodiscard]] schematic::TransactionReport Layout(const std::vector<std::string>& sheets);

    // Replays `journal` from its start (the session must be new, made from the journal's header, with no
    // entry yet): see the top.
    [[nodiscard]] ReplayOutcome Replay(const schematic::SchematicJournal& journal);

    // KiCad's ERC on the schematic as it is (RunErc); its markers are taken off the pages again after it
    // (RemoveErcMarkers), so the session's next commit and save see the schematic as before.
    [[nodiscard]] schematic::ErcReport RunErc();

    // A copy of the schematic as it is into a new folder (SaveSchematicCopy).
    [[nodiscard]] SavedCopy SaveCopy(const std::filesystem::path& newFolder);

    // M8b-T8, for the worker's pipe (PipeServer.hpp). The view of one sheet as it is (SchematicSheets.hpp).
    [[nodiscard]] schematic::SheetView ViewSheet(const std::string& sheet);
    // A picture of one sheet (SchematicSheets.hpp), made in the session's scratch folder.
    [[nodiscard]] schematic::RenderedSheet PlotSheet(const std::string& sheet, bool isSvg,
                                                     std::int32_t widthPx);
    // A copy of the schematic as it is, saved into the scratch folder, read into memory and removed: each
    // file's bytes by its name in the copy ("perfboard.kicad_sch", "power.kicad_sch", ...). `notes` gets
    // what the copy leaves out (as `save-copy` prints it).
    [[nodiscard]] std::map<std::string, std::string> SaveCopyFiles(std::vector<std::string>& notes);
    // M8b3-T6: as SaveCopyFiles, and with `ask.kicadTarget` also the same copy for that older KiCad, made
    // from the saved files by KiCad's own downgrade (SchematicDowngrade.hpp) in the scratch folder, read into
    // memory and removed. `downgrade` gets its answer (a refusal too); it stays empty without a target.
    [[nodiscard]] std::map<std::string, std::string>
    SaveCopyFilesFor(const schematic::SaveCopyParams& ask, std::vector<std::string>& notes,
                     std::optional<schematic::SchDowngrade>& downgrade);
    // The root sheet the session started from: the opened one, or the new project's in the scratch folder.
    [[nodiscard]] std::filesystem::path GetRootSheet() const;

    [[nodiscard]] const schematic::SchematicJournal& GetJournalConst() const noexcept { return m_journal; }
    [[nodiscard]] std::uint64_t GetHeadRevision() const noexcept { return m_journal.GetHeadRevision(); }
    // The intended design at the head. Needs a session that is not read only.
    [[nodiscard]] const schematic::Design& GetDesignConst() const;
    // Whether the start is a project opened read only.
    [[nodiscard]] bool IsReadOnly() const noexcept;
    // The facts of the schematic as it is now, the saved sheets' sha256 with them (a save into the scratch
    // folder). Needs a session that is not read only.
    [[nodiscard]] schematic::JournalFacts MakeFacts();

    // M8b2-T6b (T2.10 rule 4): every accepted push counts H1's pairs by KiCad's own boxes
    // (TransactionRunner::SetOverlapCheck), the runners of undos and replays too. Off by default.
    void SetOverlapCheck(bool isChecked);

    // FOR TESTS ONLY, as TransactionRunner::SetEditHookForTest: used by Apply and Layout only, never by a
    // replay.
    void SetEditHookForTest(TransactionRunner::EditHook hook) { m_editHookForTest = std::move(hook); }
    // FOR TESTS ONLY: called right before every save of the facts' sheets (a test makes it throw, as a full
    // disk would). In the worker binary, no caller outside tests, nothing while empty.
    void SetSaveHookForTest(std::function<void()> hook) { m_saveHookForTest = std::move(hook); }

    // Whether a rebuild of the head failed: the session then takes nothing more.
    [[nodiscard]] bool IsBroken() const noexcept { return m_isBroken; }

private:
    // A new, empty project from the start, loaded, with a new runner.
    void Restart();
    // Restart, then the apply entries of `plan` replayed, each checked; the proof at the end, and the facts
    // (with the saved sheets) compared with `target` (revision `targetRevision`'s). The first difference.
    [[nodiscard]] std::optional<schematic::SchErrorInfo> Rebuild(std::uint64_t targetRevision,
                                                                 const schematic::JournalFacts& target);
    // How an apply entry is replayed: drawn again (a journal's replay), or its layout taken from the journal
    // (an undo's or a rebuild's, T2.11 T7 rule 8).
    enum class LayoutSource : std::uint8_t { k_DrawAgain, k_FromJournal };
    // One apply entry replayed on the state before it, with no proof; the step's difference, if any.
    [[nodiscard]] std::optional<schematic::SchErrorInfo>
    ReplayApply(const schematic::SchematicJournalEntry& entry, schematic::TransactionReport& report,
                LayoutSource source);
    // M8b2-T8: one layout entry replayed on the state before it, with no proof: laid out again
    // (k_DrawAgain, a journal's replay: the same layout text must come back), or the journal's layout pushed
    // (k_FromJournal, an undo's: nothing placed or routed again). The step's difference, if any
    // (SchematicSessionLayout.cpp).
    [[nodiscard]] std::optional<schematic::SchErrorInfo>
    ReplayLayout(const schematic::SchematicJournalEntry& entry, LayoutSource source);
    // The apply or layout entry of `revision` replayed from the journal (an undo's or a rebuild's step).
    [[nodiscard]] std::optional<schematic::SchErrorInfo> ReplayFromJournal(std::uint64_t revision);
    // The facts after revision `revision`: the start's for 0.
    [[nodiscard]] const schematic::JournalFacts& FactsOf(std::uint64_t revision) const;
    // The head rebuilt after a failed undo or a throw that left the schematic changed (see the top).
    void RebuildHead();
    // `push` (one of the runner's pushes: Apply's transaction, Layout's re-layout) with the test's edit hook
    // set; a throw rebuilds the head when it may have left KiCad's schematic changed, then goes on.
    [[nodiscard]] schematic::TransactionReport
    PushGuarded(const std::function<schematic::TransactionReport()>& push);
    // The layout, the digest and the push count of the schematic as it is (no save).
    [[nodiscard]] schematic::JournalFacts MakeFactsWithoutSheets() const;
    [[nodiscard]] std::map<std::string, std::string> HashSavedSheets();
    // A new folder name in the scratch folder.
    [[nodiscard]] std::filesystem::path NextScratchPath(const char* what);
    void CheckUsable() const;

    schematic::SchematicJournal m_journal;
    TemporaryFolder m_scratch;
    std::uint64_t m_scratchCount = 0;
    std::filesystem::path m_startFolder; // the new project's folder of the current load (empty: opened)
    std::unique_ptr<SchematicLoader> m_loader;
    std::unique_ptr<TransactionRunner> m_runner; // null for an opened project
    schematic::JournalFacts m_startFacts;        // revision 0's facts (a new project only)
    TransactionRunner::EditHook m_editHookForTest;
    std::function<void()> m_saveHookForTest;
    bool m_isBroken = false; // a rebuild of the head failed: nothing more is done
    bool m_isOverlapChecked = false;
};

// The answer to one request of `perfboard-schematic run` (a transaction, an undo or, since M8b2-T8, a
// re-layout; number `number` from 1), as its JSON line (schematic/TransactionJson.hpp). M8b-T8's `serve-pipe`
// answers its `apply`, `undo_to` and `layout` methods through it too. A request's own error (any
// core::EngineException but k_Internal) is its answer: not accepted, the error's code (core::ToString) and
// message, and the next request can run. Throws k_Internal, a broken session's error and anything that is not
// an EngineException: those end the run.
[[nodiscard]] std::string AnswerRequest(SchematicSession& session, std::size_t number,
                                        const schematic::SchematicRequest& request);

} // namespace perfboard::kicad_sch
