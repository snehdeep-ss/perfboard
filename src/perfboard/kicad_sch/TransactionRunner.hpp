// TransactionRunner: the worker's transaction path (M8b-T6): each schematic transaction is planned
// (schematic::PlanSchematicTransaction, M8b-T5), drawn (schematic::DrawTransaction: since M8b2-T7 the
// readable drawing, step by step), put into KiCad's schematic in one push, guarded and proved
// (SchematicEditor). A refused transaction leaves the design, the layout and the schematic as they were. Once
// the push stays, each sheet whose page the layout changed (Q103 a) gets that paper (SetSheetPages), and the
// report says so in plain words (pageNotes).
//
// It keeps, between transactions: the intended design, the drawing's layout, the symbol texts of the parts
// drawn so far (by library name, so a later AddSymbol may name a symbol by its library name once its text was
// given), and the revision. It keeps no history: SchematicSession (M8b-T7) journals each accepted transaction
// and undoes by replaying the journal into a new runner.
//
// It starts from a schematic with no items at all (a new project, kicad_sch/EmptyProject.hpp): drawing over
// a person's own drawing waits (Q64).
//
// M8b2-T6b (T2.10): DrawLayout puts a whole new layout of the design (schematic::LayoutSheets' result, on top
// of this runner's layout) into KiCad in one push, with the guards and the proof: the readable drawing's
// KiCad half. M8b2-T8's tidy op (SchematicSession::Layout) calls it and journals it. Since M8b2-T7 every
// transaction is drawn by the readable drawing too, so a transaction after DrawLayout is drawn step by step
// (B594), and the needed-junction guard runs after every push (B885). With SetOverlapCheck (the worker's `run
// --check-overlaps`, T2.10 rule 4) each accepted push counts H1's pairs by KiCad's own boxes on the pages it
// changed (overlapPairs).
//
// Needs a running SchematicProgram and the SchematicLoader of the schematic, which must outlive it.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include "perfboard/kicad_sch/SchematicEditor.hpp"
#include "perfboard/kicad_sch/SchematicLoader.hpp"
#include "perfboard/schematic/Design.hpp"
#include "perfboard/schematic/SchematicDrawing.hpp"
#include "perfboard/schematic/SchematicLayout.hpp"
#include "perfboard/schematic/SchematicPlanner.hpp"
#include "perfboard/schematic/SchematicTransaction.hpp"
#include "perfboard/schematic/TransactionReport.hpp"

#include <cstdint>
#include <functional>
#include <vector>

namespace perfboard::kicad_sch {

class TransactionRunner
{
public:
    // Throws core::EngineException (k_InvalidArgument) if the loaded schematic holds any item already
    // (KiCad's clean-up in a push could change a person's stray wire or junction, which the undo could not
    // bring back).
    explicit TransactionRunner(SchematicLoader& loader);

    // Plans, draws, applies and proves one transaction. Throws core::EngineException only for what is not
    // the transaction's fault (KiCad can't read a symbol text the planner read; the drawing and the
    // schematic disagree): then nothing changed.
    [[nodiscard]] schematic::TransactionReport Run(const schematic::SchematicTransaction& transaction);
    // The same, at the head revision `headRevision` (the planner checks expect_revision against it; an
    // accepted change makes the revision headRevision + 1), with or without the proof (ProofMode::k_Skip: a
    // replay's step, proved once at its end by Prove()).
    [[nodiscard]] schematic::TransactionReport Run(const schematic::SchematicTransaction& transaction,
                                                   std::uint64_t headRevision, ProofMode proof);

    // M8b2-T7 (T2.11 T7 rule 8): the transaction again with its layout after taken from the journal, as an
    // undo's replay does: planned (no KiCad, cheap), then the edits from this runner's layout to
    // `layoutAfter` (DiffLayouts) in one push with no proof (ProofMode::k_Skip; the session proves once at
    // the end). Nothing is placed or routed again; KiCad's item IDs still follow the push count, so the saved
    // bytes are the journal's. A refusal: the plan's, or, for a layout that is not the plan's, the guard's
    // (as Run's). It trusts the session's own journal, kept in memory: CheckLayout is not run on
    // `layoutAfter` (the drawing ran it when the step was first drawn); the proof at the end and the saved
    // sheets' sha256 against the journal's cover a wrong layout.
    [[nodiscard]] schematic::TransactionReport
    RunWithLayout(const schematic::SchematicTransaction& transaction, std::uint64_t headRevision,
                  const schematic::SchematicLayout& layoutAfter);

    // M8b2-T6b: puts `laidOut` (LayoutSheets on top of GetLayoutConst(), with this runner's design and symbol
    // texts) into KiCad in one push with both guards and the proof. Accepted: the layout and the pages' paper
    // are the new layout's, the runner's revision stays (the design did not change; since M8b2-T8 the session
    // journals it as a `layout` entry and counts the revision). Refused: the layout's own refusal,
    // DRAWING_WOULD_JOIN (the points and nets in the message) or PROOF_FAILED, with nothing changed. Throws
    // core::EngineException as Run does. M8b2-T8: ProofMode::k_Skip for an undo's or a replay's step (the
    // guards still run; the session proves once at the end): an undo passes the journal's layout as
    // `laidOut.layoutAfter`, so nothing is placed or routed again (T2.11 T7 rule 8).
    [[nodiscard]] schematic::TransactionReport DrawLayout(const schematic::DrawResult& laidOut,
                                                          ProofMode proof = ProofMode::k_Prove);

    // The proof alone, on the schematic as it is: KiCad's netlist against the design's (empty: equal).
    [[nodiscard]] schematic::NetlistDiff Prove() { return m_editor.Prove(m_design, m_layout); }

    // T2.10 rule 4: count H1's pairs by KiCad's own boxes after every accepted push (off by default: it costs
    // time).
    void SetOverlapCheck(const bool isChecked) noexcept { m_isOverlapChecked = isChecked; }

    // The symbol texts of the parts drawn so far, by library name (LayoutSheets takes them).
    [[nodiscard]] const schematic::SymbolTexts& GetSymbolTextsConst() const noexcept { return m_symbolTexts; }

    [[nodiscard]] const schematic::Design& GetDesignConst() const noexcept { return m_design; }
    [[nodiscard]] const schematic::SchematicLayout& GetLayoutConst() const noexcept { return m_layout; }
    [[nodiscard]] std::uint64_t GetRevision() const noexcept { return m_revision; }
    // The pushes that stayed (SchematicEditor::GetPushCount): the journal keeps it (B530).
    [[nodiscard]] std::uint64_t GetPushCount() const noexcept { return m_editor.GetPushCount(); }

    // FOR TESTS ONLY (M8b's exit check 6; M8b2-T6b's planted mistakes on DrawLayout's edits too): called on
    // every drawing's edits right before they go into KiCad,
    // so a test can break the drawing on purpose and see the proof refuse it. It is in the worker binary but
    // has no caller outside tests (the worker program never sets it; no command line reaches it), and does
    // nothing while empty.
    using EditHook = std::function<void(std::vector<schematic::DrawEdit>& edits)>;
    void SetEditHookForTest(EditHook hook) { m_editHookForTest = std::move(hook); }
    // FOR TESTS ONLY, the same way: SchematicEditor::SetProofHookForTest.
    void SetProofHookForTest(std::function<void()> hook) { m_editor.SetProofHookForTest(std::move(hook)); }

private:
    // An accepted transaction kept: its symbol texts, PWR_FLAGs, pages, design, layout and revision.
    void Keep(schematic::SchematicPlan& plan, schematic::DrawResult& drawn, std::uint64_t headRevision,
              schematic::TransactionReport& report);

    SchematicLoader& m_loader;
    SchematicEditor m_editor;
    schematic::Design m_design;
    schematic::SchematicLayout m_layout;
    schematic::SymbolTexts m_symbolTexts;
    std::uint64_t m_revision = 0;
    EditHook m_editHookForTest;
    bool m_isOverlapChecked = false;
};

} // namespace perfboard::kicad_sch
