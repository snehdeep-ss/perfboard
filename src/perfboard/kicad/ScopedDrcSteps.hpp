// ScopedDrcSteps: KiCad's own DRC steps as the scoped DRC (ScopedDrc) runs them (M5-T7a; from the M5-T3
// spike): the board's lists narrowed for a while, the caches KiCad's providers read built for the narrowed
// lists, the set-up KiCad's RunTests does, and how far a rule can reach.
//
// Internal: includes KiCad headers, so only this library's own .cpp files may include it.
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <board.h>
#include <drc/drc_test_provider.h>
#include <utility>

class DRC_ENGINE; // NOLINT(readability-identifier-naming): KiCad's class name

namespace perfboard::kicad {

// The board's lists, narrowed. BOARD only hands them out read-only; the board itself isn't const, so the cast
// is legal (ADR-0019 point 1: no KiCad patch). Nothing but this scope sees them, and they are put back on
// every way out, exceptions included.
class NarrowedLists
{
public:
    explicit NarrowedLists(BOARD& board) : m_board(&board) { Swap(); }
    ~NarrowedLists()
    {
        Swap();
        m_board->IncrementTimeStamp(); // the copper tree and the rest were built from the narrowed lists
    }
    NarrowedLists(const NarrowedLists&) = delete;
    NarrowedLists& operator=(const NarrowedLists&) = delete;
    NarrowedLists(NarrowedLists&&) = delete;
    NarrowedLists& operator=(NarrowedLists&&) = delete;

    // const, as it changes no member of its own; it does change the board's lists (until the destructor).
    void Show(const TRACKS& tracks, const FOOTPRINTS& footprints, const DRAWINGS& drawings,
              const ZONES& zones) const
    {
        // NOLINTBEGIN(cppcoreguidelines-pro-type-const-cast): see the class comment
        const_cast<TRACKS&>(m_board->Tracks()) = tracks;
        const_cast<FOOTPRINTS&>(m_board->Footprints()) = footprints;
        const_cast<DRAWINGS&>(m_board->Drawings()) = drawings;
        const_cast<ZONES&>(m_board->Zones()) = zones;
        // NOLINTEND(cppcoreguidelines-pro-type-const-cast)
    }

    // Builds the board's courtyard index (BOARD::GetFootprintCourtyardIndex) of every footprint, each
    // courtyard made again as a full DRC's cache step makes it, not only of the shown footprints: a rule that
    // finds a courtyard by name reads that index (pcbexpr_functions.cpp, searchFootprintsNearItem), and the
    // part it names may lie outside the narrowed view (M5-T8a). The index lasts until the board's time stamp
    // moves: Show doesn't move it, the destructor does. So call it after the caches are built (NearCaches
    // moves the time stamp) and before the providers run. The shown footprints are shown again on the way
    // out.
    void IndexEveryCourtyard() const;

private:
    void Swap() noexcept
    {
        // NOLINTBEGIN(cppcoreguidelines-pro-type-const-cast): see the class comment
        std::swap(const_cast<TRACKS&>(m_board->Tracks()), m_tracks);
        std::swap(const_cast<FOOTPRINTS&>(m_board->Footprints()), m_footprints);
        std::swap(const_cast<DRAWINGS&>(m_board->Drawings()), m_drawings);
        std::swap(const_cast<ZONES&>(m_board->Zones()), m_zones);
        // NOLINTEND(cppcoreguidelines-pro-type-const-cast)
    }

    BOARD* m_board; // never null
    TRACKS m_tracks;
    FOOTPRINTS m_footprints;
    DRAWINGS m_drawings;
    ZONES m_zones;
};

// The part of DRC_CACHE_GENERATOR::Run the providers read, on the board's lists as they are now, without its
// connectivity->Build. A provider only so it can use forEachGeometryItem.
class NearCaches : public DRC_TEST_PROVIDER
{
public:
    bool Run() override;

    [[nodiscard]] const wxString GetName() const override { return wxS("near_caches"); }

    // BOARD::GetMaxClearanceValue on the whole board, so it must be read before the lists are narrowed.
    void SetMaxClearance(const int maxClearanceNm) noexcept { m_maxClearanceNm = maxClearanceNm; }
    // Whether the whole board has a barcode (read before the lists are narrowed): KiCad's built-in rule
    // "barcode visual separation default" (1 mm) then sets the largest physical clearance even with no rule
    // of the user's (drc_cache_generator.cpp, its barcode branch).
    void SetHasBarcode(const bool hasBarcode) noexcept { m_hasBarcode = hasBarcode; }

private:
    void BuildCopperTree();
    // As DRC_CACHE_GENERATOR::Run works it out.
    [[nodiscard]] int WorstPhysicalClearance();

    int m_maxClearanceNm = 0;
    bool m_hasBarcode = false;
};

// What KiCad's RunTests sets up before its providers run (B285), made by RunTests itself, as RunFullDrc calls
// it (all track errors, no footprint tests): the units, `m_reportAllTrackErrors`, each type's limit (0 for a
// type the board ignores; patch 0008's lifted limit for the rest, so a run of scoped DRCs never reaches one),
// the providers' shared Init, and a new time stamp (every footprint box is of its shape now). Its cache step
// is stopped at its first progress question, before it builds anything: it would rebuild connectivity from
// the board's lists (B173). There is no other way in: those members are private and only RunTests and
// InitEngine set them. Then what RunTests makes after its cache step that the providers read, on the whole
// board: the board outline (silk that crosses the board edge, `silk_edge_clearance`; a headless load never
// makes it) and the component classes counted again (a moved part's class can change, and a rule's
// hasComponentClass() reads it; M5-T8a). Not made: the from-to cache. A rule that uses fromTo() and sets
// anything the scoped run checks makes the whole board's checked types "not checked" (ScopedDrc.cpp), so
// nothing it runs reads that cache. Reads only the whole board (zone boxes cached, the largest clearances
// read, the outline built from the board's own edges, each footprint's class as a full DRC sets it). Throws
// core::EngineException (k_Internal) if KiCad fails in it, or if RunTests no longer stops where this expects
// (not exactly one progress question, all track errors not set, or the copper tree built): a KiCad upgrade
// that moves the stop fails loudly, never in silence.
void SetUpAsRunTests(DRC_ENGINE& drc);

// How far from a part a rule can reach on this board, plus 1 mm: the "near" of the near view.
// `maxClearanceNm`: BOARD::GetMaxClearanceValue, read on the whole board.
[[nodiscard]] int BoardReachNm(DRC_ENGINE& drc, const BOARD& board, int maxClearanceNm);

} // namespace perfboard::kicad
