// PlacementCopper (L1-P1, B615 option a): which of a placement search's seeds the copper check tries, in
// which order, and what its answer means for the job: the seed committed, the report, or the refusal.
//
// The search is unchanged. Its legal seeds that ran are tried by cost, the lowest first, ties to the lower
// seed index (the order PlacementSearch's PickWinner uses, so the search's winner is the first), at most
// k_maxCopperTries of them, never cut by the clock (the same answer on every machine).
// kicad::CheckPlacedCopper judges them on a private copy and stops at the first clean one; that seed is
// committed. With none clean, nothing is committed and the answer is PLACEMENT_NOT_LEGAL with the reason
// "copper", the best seed's findings named.
//
// No KiCad: part of perfboard_kernel (it reads kicad::PlacedCopperCheck.hpp's plain data only).

#pragma once

#include "perfboard/core/Units.hpp"
#include "perfboard/kernel/Op.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kicad/BoardInspector.hpp"
#include "perfboard/kicad/PlacedCopperCheck.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/solvers/PlacementSearch.hpp"

#include <cstddef>
#include <cstdint>
#include <vector>

namespace perfboard::kernel {

// At most this many legal seeds are checked (the lead's Q-c a: the MCP tool's default seed count, so by
// default every legal seed is).
inline constexpr std::size_t k_maxCopperTries = 8;
// At most this many findings of each list go into the report (the counts are whole).
inline constexpr std::size_t k_maxCopperFindings = 50;
// At most this many findings are named in a refusal's message.
inline constexpr std::size_t k_maxCopperNamed = 10;
// A refusal suggests a gap of 1 mm between parts only to a job that kept less (D1c's gap, the stage-1 one).
inline constexpr std::int64_t k_suggestedGapNm = 1'000'000;

// The seeds to try, as indices into SearchResult::seeds, in the order above.
struct CopperTries
{
    std::vector<std::size_t> seeds;
    std::size_t legalSeeds = 0; // legal seeds that ran, tried or not
    bool isCapped = false;      // more legal seeds than k_maxCopperTries

    bool operator==(const CopperTries&) const = default;
};

[[nodiscard]] CopperTries OrderCopperTries(const solvers::SearchResult& found,
                                           std::size_t cap = k_maxCopperTries);

// What the copper check did, as the report gives it (the proto's CopperCheck).
struct CopperCheckReport
{
    enum class Outcome : std::uint8_t {
        k_NotRun,     // no legal seed, a cancelled search, or the check switched off
        k_CleanFirst, // the search's winner is clean: it is committed, as before L1-P1
        k_CleanLater, // the winner had findings; a later seed by cost is clean and committed
        k_NoneClean,  // no seed checked is clean: nothing committed (PLACEMENT_NOT_LEGAL, reason copper)
    };
    Outcome outcome = Outcome::k_NotRun;
    std::int32_t legalSeeds = 0;
    std::int32_t seedsChecked = 0;
    bool isCapped = false;
    std::int64_t committed = -1; // index into the report's seeds of the seed committed, or -1
    // The winner's findings (the first seed checked) when it isn't clean: why it was passed over, or the
    // refusal's reason; the first k_maxCopperFindings of `findingsTotal`, in the DRC's order.
    std::vector<kicad::BoardInspector::DrcViolation> findings;
    std::int64_t findingsTotal = 0;
    // The committed seed's findings with old tracks that aren't locked (they go at a route that clears the
    // old tracks; with "keep" they stay); the first k_maxCopperFindings of `oldTrackTotal`.
    std::vector<kicad::BoardInspector::DrcViolation> oldTrackFindings;
    std::int64_t oldTrackTotal = 0;
    bool hasPours = false; // the board has copper pours, which the check doesn't judge
    double checkMs = 0.0;  // timing only
};

// The report of `checked`, the check of `tries` (in the same order). The seed committed is the one of the
// first clean try; with none, k_NoneClean (also when it was cancelled: the caller refuses a cancel first).
[[nodiscard]] CopperCheckReport DecideCopper(const CopperTries& tries,
                                             const kicad::CopperCheckResult& checked);

// PLACEMENT_NOT_LEGAL with the reason copper: every seed checked had a copper finding. Names the winner's
// findings (each one's parts and type, the first k_maxCopperNamed), says how many of the legal seeds were
// checked when not all (the cap, or a seed the planner refuses), suggests a 1 mm gap only to a job whose gap
// (`gapNm`) is smaller, and lists the parts in `involved` (by refdes if only one part of `board` has it, else
// by ID).
[[nodiscard]] ErrorInfo CopperNotLegalError(const model::Board& board, const CopperCheckReport& report,
                                            core::Nm gapNm);

} // namespace perfboard::kernel
