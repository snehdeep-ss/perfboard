// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/ScopedDrcSteps.hpp"

#include "perfboard/core/Contracts.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/ErrorCode.hpp"
#include "perfboard/kicad/KicadErrorText.hpp"

#include <algorithm>
#include <board_design_settings.h>
#include <climits>
#include <component_classes/component_class_manager.h>
#include <drc/drc_engine.h>
#include <drc/drc_rtree.h>
#include <eda_units.h>
#include <footprint.h>
#include <ki_exception.h>
#include <memory>
#include <pad.h>
#include <pcb_board_outline.h>
#include <progress_reporter.h>
#include <string>
#include <vector>
#include <zone.h>

namespace perfboard::kicad {

namespace {

// A progress reporter that says "cancelled" at its first question, and counts the questions it was asked. For
// SetUpAsRunTests only. Its overrides keep KiCad's names (CODING_STANDARD §1.2).
class CancelledProgress final : public PROGRESS_REPORTER
{
public:
    CancelledProgress() = default;
    ~CancelledProgress() override = default;
    CancelledProgress(const CancelledProgress&) = delete;
    CancelledProgress& operator=(const CancelledProgress&) = delete;
    CancelledProgress(CancelledProgress&&) = delete;
    CancelledProgress& operator=(CancelledProgress&&) = delete;

    void SetNumPhases(int /*numPhases*/) override {}
    void AddPhases(int /*numPhases*/) override {}
    void BeginPhase(int /*phase*/) override {}
    void AdvancePhase() override {}
    void AdvancePhase(const wxString& /*message*/) override {}
    void Report(const wxString& /*message*/) override {}
    void SetCurrentProgress(double /*progress*/) override {}
    void SetMaxProgress(int /*maxProgress*/) override {}
    void AdvanceProgress() override {}
    bool KeepRefreshing(bool /*wait*/) override
    {
        ++m_questions;
        return false; // false: cancelled
    }
    void SetTitle(const wxString& /*title*/) override {}
    [[nodiscard]] bool IsCancelled() const override
    {
        ++m_questions;
        return true;
    }

    [[nodiscard]] int GetQuestions() const noexcept { return m_questions; }

private:
    mutable int m_questions = 0; // IsCancelled is const in KiCad's interface, and counts too
};

// Gives `drc` a progress reporter while it lives, and puts the one it had back on every way out.
class ReporterSwap
{
public:
    ReporterSwap(DRC_ENGINE& drc, PROGRESS_REPORTER& reporter)
        : m_drc(&drc), m_before(drc.GetProgressReporter())
    {
        drc.SetProgressReporter(&reporter);
    }
    ~ReporterSwap() { m_drc->SetProgressReporter(m_before); }
    ReporterSwap(const ReporterSwap&) = delete;
    ReporterSwap& operator=(const ReporterSwap&) = delete;
    ReporterSwap(ReporterSwap&&) = delete;
    ReporterSwap& operator=(ReporterSwap&&) = delete;

private:
    DRC_ENGINE* m_drc;           // never null
    PROGRESS_REPORTER* m_before; // may be null: no reporter
};

[[noreturn]] void SetUpChanged(const std::string& what)
{
    throw core::EngineException(core::ErrorCode::k_Internal,
                                "scoped DRC: KiCad's RunTests no longer stops where the set-up expects (" +
                                    what + "); read ScopedDrcSteps.hpp again against this KiCad");
}

} // namespace

void SetUpAsRunTests(DRC_ENGINE& drc)
{
    BOARD& board = *drc.GetBoard();
    CancelledProgress cancelled;
    {
        const ReporterSwap swap(drc, cancelled);
        try {
            drc.RunTests(EDA_UNITS::MM, /* aReportAllTrackErrors */ true, /* aTestFootprints */ false);
        } catch (const IO_ERROR& error) {
            throw core::EngineException(core::ErrorCode::k_Internal,
                                        "scoped DRC setup failed: " + KicadErrorText(error));
        }
    }
    // A KiCad upgrade that moves the stop must fail here, never give a set-up that is half done or a cache
    // step that went on to rebuild connectivity.
    if (cancelled.GetQuestions() != 1) {
        SetUpChanged(std::to_string(cancelled.GetQuestions()) + " progress questions, not 1");
    }
    if (!drc.GetReportAllTrackErrors()) {
        SetUpChanged("all track errors not set");
    }
    if (board.m_CopperItemRTreeCache) {
        SetUpChanged("its cache step built the copper tree");
    }
    // The cache step builds the board outline after the stop (drc_cache_generator.cpp, UpdateBoardOutline),
    // and a headless load never does: without it, silk that crosses the board edge isn't found (B285's third
    // point).
    board.UpdateBoardOutline();
    PB_ASSERT_ALWAYS(board.BoardOutline() != nullptr, "a KiCad board always has its outline object");
    board.BoardOutline()->GetOutline().BuildBBoxCaches();
    // RunTests' next step after its cache step (drc_engine.cpp, "Recompute component classes").
    board.GetComponentClassManager().ForceComponentClassRecalculation();
}

void NarrowedLists::IndexEveryCourtyard() const
{
    const FOOTPRINTS shown = m_board->Footprints();
    // NOLINTBEGIN(cppcoreguidelines-pro-type-const-cast): see the class comment
    const_cast<FOOTPRINTS&>(m_board->Footprints()) = m_footprints;
    for (FOOTPRINT* footprint : m_footprints) {
        footprint->BuildCourtyardCaches(); // as DRC_CACHE_GENERATOR::Run builds them, for every footprint
    }
    static_cast<void>(m_board->GetFootprintCourtyardIndex());
    const_cast<FOOTPRINTS&>(m_board->Footprints()) = shown;
    // NOLINTEND(cppcoreguidelines-pro-type-const-cast)
}

bool NearCaches::Run()
{
    m_board = m_drcEngine->GetBoard();
    m_board->IncrementTimeStamp();
    m_board->m_DRCZones.clear();
    m_board->m_DRCCopperZones.clear();
    m_board->m_DRCCopperZonesByLayer.clear();
    m_board->m_DRCMaxClearance = std::min(m_maxClearanceNm, INT_MAX / 3); // the time stamp zeroed them
    m_board->m_DRCMaxPhysicalClearance = WorstPhysicalClearance();
    BuildCopperTree();

    for (FOOTPRINT* footprint : m_board->Footprints()) {
        footprint->BuildCourtyardCaches();
        footprint->BuildNetTieCache();
        for (ZONE* zone : footprint->Zones()) {
            zone->CacheBoundingBox();
            zone->CacheTriangulation();
        }
    }
    for (ZONE* zone : m_board->Zones()) {
        zone->CacheBoundingBox();
        zone->CacheTriangulation();
    }
    return true;
}

void NearCaches::BuildCopperTree()
{
    const std::vector<KICAD_T> itemTypes = {PCB_TRACE_T, PCB_ARC_T,       PCB_VIA_T,       PCB_PAD_T,
                                            PCB_SHAPE_T, PCB_FIELD_T,     PCB_TEXT_T,      PCB_TEXTBOX_T,
                                            PCB_TABLE_T, PCB_TABLECELL_T, PCB_DIMENSION_T, PCB_BARCODE_T};
    const LSET copperLayers = LSET::AllCuMask(m_board->GetCopperLayerCount());
    const int largestClearance = m_board->m_DRCMaxClearance;
    auto tree = std::make_shared<DRC_RTREE>();
    const auto hasHole = [](const BOARD_ITEM* item) {
        // NOLINTNEXTLINE(cppcoreguidelines-pro-type-static-cast-downcast): Type() checked first (§9.1)
        return item->Type() == PCB_PAD_T && static_cast<const PAD*>(item)->HasHole();
    };
    forEachGeometryItem(itemTypes, copperLayers, [&](BOARD_ITEM* item) -> bool {
        // A pad's hole goes through every copper layer.
        const LSET layers = hasHole(item) ? copperLayers : LSET(item->GetLayerSet() & copperLayers);
        layers.RunOnLayers([&](const PCB_LAYER_ID layer) {
            tree->Insert(item, layer, CLEARANCE_CONSTRAINT, largestClearance);
        });
        return true;
    });
    tree->Build();
    m_board->m_CopperItemRTreeCache = std::move(tree);
}

int NearCaches::WorstPhysicalClearance()
{
    int largest = 0;
    DRC_CONSTRAINT worst;
    if (m_drcEngine->QueryWorstConstraint(PHYSICAL_CLEARANCE_CONSTRAINT, worst, true)) {
        largest = worst.GetValue().Min();
    }
    if (m_drcEngine->QueryWorstConstraint(PHYSICAL_HOLE_CLEARANCE_CONSTRAINT, worst, true)) {
        largest = std::max(largest, worst.GetValue().Min());
    }
    if (largest <= 0) {
        int conditional = 0;
        if (m_drcEngine->QueryWorstConstraint(PHYSICAL_CLEARANCE_CONSTRAINT, worst)) {
            conditional = worst.GetValue().Min();
        }
        if (m_drcEngine->QueryWorstConstraint(PHYSICAL_HOLE_CLEARANCE_CONSTRAINT, worst)) {
            conditional = std::max(conditional, worst.GetValue().Min());
        }
        // A conditional rule counts if it is the user's, or if it is KiCad's barcode rule and the board has
        // a barcode (M5-T8a's review: without this the provider stopped at once on a board with a barcode and
        // no physical rule of the user's, and missed what the full DRC finds round the barcode).
        if (conditional > 0 && (m_drcEngine->HasUserDefinedPhysicalConstraint() || m_hasBarcode)) {
            largest = conditional;
        }
    }
    return std::min(largest, INT_MAX / 3);
}

int BoardReachNm(DRC_ENGINE& drc, const BOARD& board, const int maxClearanceNm)
{
    int reachNm = maxClearanceNm;
    for (const DRC_CONSTRAINT_T type :
         {CLEARANCE_CONSTRAINT, HOLE_CLEARANCE_CONSTRAINT, HOLE_TO_HOLE_CONSTRAINT, EDGE_CLEARANCE_CONSTRAINT,
          COURTYARD_CLEARANCE_CONSTRAINT, SILK_CLEARANCE_CONSTRAINT, PHYSICAL_CLEARANCE_CONSTRAINT,
          PHYSICAL_HOLE_CLEARANCE_CONSTRAINT, SOLDER_MASK_SLIVER_CONSTRAINT, TEXT_THICKNESS_CONSTRAINT}) {
        DRC_CONSTRAINT worst;
        if (drc.QueryWorstConstraint(type, worst)) {
            reachNm = std::max(reachNm, worst.GetValue().Min());
        }
    }
    const BOARD_DESIGN_SETTINGS& settings = board.GetDesignSettings();
    reachNm = std::max({reachNm, settings.m_SolderMaskExpansion, settings.m_SolderMaskToCopperClearance,
                        settings.m_SolderMaskMinWidth});
    return reachNm + pcbIUScale.mmToIU(1.0);
}

} // namespace perfboard::kicad
