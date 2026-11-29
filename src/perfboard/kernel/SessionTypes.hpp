// SessionTypes: the plain data a Session takes and gives (options, results, the journal header). In
// their own header so code that only reads or writes them (e.g. JsonCodec) doesn't need Session, which
// links KiCad.

#pragma once

#include "perfboard/kernel/FindingSet.hpp"
#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/BoardFingerprint.hpp"
#include "perfboard/kicad/KicadThreads.hpp"
#include "perfboard/kicad/ScopedDrc.hpp"
#include "perfboard/model/Geometry.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::kernel {

// L1-F2 (B623): the undo memory `perfboard-engine serve` gives each session by default (SessionOptions::
// maxJournalBytes), and how much more an undo gets: a quarter of the limit. Why this number: the L1 plan's
// "F2 note" (room for 50 refills with their undo on cm5, and the engine under 2 GB at the limit).
inline constexpr std::uint64_t k_defaultMaxJournalBytes = 600'000'000;
inline constexpr std::uint64_t k_undoMarginDivisor = 4;

// What a journal was made from; replay refuses a journal whose board or seed differs.
struct JournalHeader
{
    std::string engineCommit; // given by the caller (e.g. the command line's build)
    std::string kicadCommit;
    std::string boardPath; // as given to the session
    kicad::BoardFingerprint loadFingerprint;
    std::uint32_t itemIdSeed = 0; // kicad::k_itemIdSeed when the journal was made
};

// M7-T12i (the M7 plan's rule, point 4): Loom's two via prices; M7b-T12 (the M7b plan's "T12 rule, part 1",
// point 8): the three prices of its passes. The defaults are Loom's (LoomPlan.cpp checks that they are the
// solvers' own); only tests and the tuning round set others (SessionOptions::loomPrices, `perfboard-engine
// run --loom-via-prices` and `--loom-pass-prices`). None is below 0.
struct LoomPrices
{
    // The global plan's price of a via, in hundredths of a grid cell (solvers::PathCosts::via). 900 since
    // M7-T12i's tuning round (was 300).
    std::int64_t planVia = 900;
    // Our own search's price of a via, in nm of track (solvers::PathQuery::viaCostNm). The via clean-up
    // follows it: a path with no via may be this much longer for each via it saves. 12 mm since M7b-T14's
    // tuning round (8 mm since M7-T12i's, 2 mm before).
    std::int64_t searchViaNm = 12'000'000;
    // The passes' price for going through another net's piece, in nm of track, times the pass number
    // (solvers::PassJob::passPriceNm). 5 mm, Loom 1.0's.
    std::int64_t passNm = 5'000'000;
    // Added to that for each earlier time that net's copper was taken out, in nm of track
    // (solvers::PassJob::takeOutPriceNm). 0 since M7b-T14's tuning round (it was 5 mm, Loom 1.0's).
    std::int64_t takeOutNm = 0;
    // The memory of crowded places: added for each earlier take-out in the place where a path goes through
    // another net's piece, in nm of track (solvers::PassJob::memoryPriceNm; 0: the memory costs nothing). 5
    // mm, written before any run (M7b-T12); kept by M7b-T14's tuning round.
    std::int64_t memoryNm = 5'000'000;

    bool operator==(const LoomPrices&) const = default;
};

struct SessionOptions
{
    std::string engineCommit;
    std::string kicadCommit;
    // Fingerprint the board after every entry (3-84 ms each on our boards) so replay can compare every
    // step; off by default (replay still compares each entry's snapshots and the final fingerprint).
    bool shouldFingerprintEntries = false;
    // The most journal entries the session keeps (M3-T10); 0 means no limit. A change that would add one
    // more is refused (JOURNAL_FULL) and changes nothing. Dry runs add no entry, so they always work.
    std::uint64_t maxJournalEntries = 0;
    // L1-F2 (B623): the most bytes of undo memory the session keeps, by the journal's own count
    // (Journal::GetBytes); 0 means no limit. Once the journal holds this much, the next change is refused
    // (JOURNAL_FULL) and changes nothing; the change that crossed it was made (a route's or a refill's size
    // is known only after it). An undo (and so a redo) gets a quarter more (k_undoMarginDivisor): it is how a
    // user takes back a bad change before saving. The engine's `serve` sets k_defaultMaxJournalBytes.
    std::uint64_t maxJournalBytes = 0;
    // Freerouting's launcher for Route (D1-T13; kicad::FreeroutingIn); empty or missing: ROUTER_UNAVAILABLE.
    // The "{}" keeps GCC's -Wmissing-field-initializers quiet where an aggregate initialization leaves it
    // out.
    std::filesystem::path routerLauncher{}; // NOLINT(readability-redundant-member-init)
    // M7-T12b: Loom counts the times KiCad's router stops a step at a clock limit (LoomStats), for check runs
    // (`perfboard-engine run --count-time-limits`). It turns KiCad's debug messages on, which costs 6-13 % of
    // Loom's time, so it's off by default; the journal says anyway whether a limit may have fired.
    bool isCountingTimeLimits = false;
    // M7-T12i: Loom's via prices, and M7b-T12: its passes' prices, for tests and the tuning round
    // (`perfboard-engine run --loom-via-prices`, `--loom-pass-prices`).
    LoomPrices loomPrices{}; // NOLINT(readability-redundant-member-init): "{}" for GCC, as routerLauncher
    // M7b-T2: a file for Loom's trace (LoomTrace.hpp: one JSON line per event, added at its end), for looking
    // into a route (`perfboard-engine run --loom-trace`). Empty: no trace, which is the default. The trace
    // never changes a route, except one cut short by its time budget, which can stop at another place (the
    // trace's work takes time); and it never costs one (a trace that fails stops, the route goes on).
    std::filesystem::path loomTracePath{}; // NOLINT(readability-redundant-member-init): "{}" for GCC
    // M7b-T7: after each Loom route, every piece is given to KiCad's router's own collision check
    // (kicad/LoomCrossCheck.hpp) and the differences go in LoomStats (`perfboard-engine run
    // --loom-cross-check`; over gRPC, `serve --loom-cross-check` for every session, M7b-T9). Off by default:
    // for tests, count sheets and check runs. It never changes the route.
    bool isCrossCheckingLoom = false;
    // M7b-T10b: a Loom drawing that starves a pad's thermal relief is repaired before it is taken in
    // (kernel/LoomThermal.hpp). On by default; off for tests and check runs that need the drawing as the
    // passes left it. Off, the route can leave KiCad's DRC a `starved_thermal` error.
    bool isRepairingThermals = true;
    // L1-V2 (the M7c plan's "T6a's rule and design"): a power or ground pin no track of its net's width can
    // leave, on a net with a pour, gets a short thinner track and a via into that pour, laid before the first
    // pass (kernel/LoomPour.hpp). On by default; off (`perfboard-engine run --loom-no-pour-joins`, tests),
    // the route is the one before the via fix.
    bool isJoiningPours = true;
    // L1-V2, for tests only: the joins' plan fails as if it had thrown, so a test can see the route go on
    // without joins.
    bool isFailingPourJoinsForTests = false;
    // M5-T7b: KiCad's pool size for a scoped DRC (kicad::ScopedDrc), at least 1. The engine keeps the
    // default; the check program's pool table (perfboard-scoped-drc-check --pools) times other sizes.
    std::size_t scopedDrcThreads = kicad::k_scopedDrcThreads;
    // M5-T9, for tests only: called with "edit_check" just before an edit's check and with "full_drc" after a
    // full DRC, and (M5-T10) with "refill" just before a refill; a test makes it throw to show how a failed
    // check, a failed full DRC or a failed refill is handled. Empty in the engine.
    std::function<void(std::string_view step)> testFault{}; // NOLINT(readability-redundant-member-init)
};

struct MetricsDelta
{
    std::int64_t unconnected = 0;
    core::Nm ratsnestLength;

    bool operator==(const MetricsDelta&) const = default;
};

[[nodiscard]] inline MetricsDelta MetricsChange(const kicad::BoardMetrics& after,
                                                const kicad::BoardMetrics& before)
{
    return {after.unconnected - before.unconnected, after.ratsnestLength - before.ratsnestLength};
}

// M5-T9 (B41, B117, B247): how old the copper pours' fills are at a revision. Placement edits never refill;
// a route refills every pour (D1-T13), and so does a refill on request (M5-T10); an undo brings back the
// fills of the revision it goes back to (the routing step puts saved fills back, and a placement edit never
// changed them; since M5-T10 a placement undo also puts back the fills of zones inside parts, B477, B610). So
// the fills at any revision are those made for `filledAtRevision`'s placement, and stale when a part has
// moved since.
struct PourAge
{
    bool hasPours = false; // the board has copper pours at all; if not, nothing below matters
    // The revision whose placement the fills were made for: 0 means the fills as the board file saved them
    // (KiCad saves the last fill, which the designer may not have redone before saving), else the last route
    // or refill.
    std::uint64_t filledAtRevision = 0;
    // The first revision since then that moved a part, while the fills weren't made again; unset: fresh (the
    // placement is filledAtRevision's, also after an undo back to it).
    std::optional<std::uint64_t> staleSince;

    [[nodiscard]] bool IsStale() const noexcept { return hasPours && staleSince.has_value(); }
    bool operator==(const PourAge&) const = default;
};

// M5-T9: the check an Apply or Undo with scoped_drc made of its edit. Never in a journal.
struct EditCheck
{
    // The scoped DRC of the edit (Session::RunScopedDrc()): its findings now, the types it checked and those
    // it didn't with why, the pour findings it left out, its time by part.
    kicad::ScopedDrcResult scoped;
    // What the edit did to the findings kept since the last full DRC (FindingSet): new, changed, resolved.
    EditFindings findings;
    std::vector<std::string> movedPartIds; // the parts the edit moved, by ID, sorted
    // M5-T10: the revision the check is of, and how old the pours were there. With ops and a refill in one
    // call the check is of the ops' revision (the call's newRevision less one), made on its pours, stale or
    // not.
    std::uint64_t revision = 0;
    PourAge pours;
    double checkMs = 0.0; // the scoped DRC and the kept findings' update; part of the call's durationMs
};

// M5-T10 (B7): what a refill of every copper pour did (Transaction::checks.refillZones). Never in a journal.
struct RefillReport
{
    std::uint64_t revision = 0;         // the refill's own entry (after the ops' entry, if it had ops)
    std::int64_t zones = 0;             // the board's copper pours KiCad filled (CopperZones)
    std::int64_t zoneLayers = 0;        // their layers with copper after the refill
    std::int64_t zoneLayersChanged = 0; // zone layers whose fill differs from before (or only one side has)
    PourAge poursBefore;                // how old the fills were just before it (after: ApplyResult::pours)
    kicad::BoardMetrics metricsBefore;  // the board's metrics just before it (after: ApplyResult::metrics)
    double refillMs = 0.0;              // the refill and its commit; part of the call's durationMs
};

// proto ApplyResult, for what M2 fills.
struct ApplyResult
{
    std::uint64_t newRevision = 0; // the head after the call (unchanged unless committed)
    bool isCommitted = false;
    // A whole-transaction (or whole-undo) error: the proto's ApplyResult.transaction_error (gRPC status OK).
    std::optional<ErrorInfo> transactionError;
    std::vector<OpResult> results;           // one per op (empty for an undo)
    std::vector<std::string> modifiedRefdes; // proto diff.modified: each changed footprint once, sorted
    kicad::BoardMetrics metrics;             // after the call (dry run: of the candidate)
    MetricsDelta metricsDelta;               // metrics minus the metrics before the call
    std::vector<std::string> staleZoneIds;   // AT LEAST these zones' fills may be stale (M2-T3)
    // Undo only: items KiCad gave another net again; not 0 means the board is not exactly at the revision
    // undone to (the journal still is exact).
    std::int64_t netsNotRestored = 0;
    // Undo only (D1-T13): pad/via zone-layer overrides and zone fills a routing step did not put back
    // exactly; 0 when it did (kicad::RoutingResult).
    std::int64_t routingMismatches = 0;
    double durationMs = 0.0; // the whole call; never in the journal
    // Part of it: re-reading the touched parts into the model (M4-T6); never in the journal.
    double modelSyncMs = 0.0;
    // M5-T9: the pours' age after the call (at the head; a dry run's: the head's, unchanged).
    PourAge pours;
    // M5-T9: set when the call asked for scoped_drc and committed; never in the journal.
    std::optional<EditCheck> check;
    // M5-T9: the call asked for scoped_drc and committed, but no check came: why (an undo back over a route;
    // the check failed; M5-T10: a refill alone, which moved no part). The kept findings are unknown
    // afterwards.
    std::string whyNotChecked;
    // M5-T10: set when the call refilled the pours (checks.refillZones) and committed.
    std::optional<RefillReport> refill;
};

// M5-T8b: the parts a scoped DRC of parts named checks (Session::RunScopedDrc(const DrcScope&)), as RunDrc's
// items or region scope names them.
struct DrcScope
{
    enum class Kind : std::uint8_t {
        k_Items,  // `items`: parts by refdes, unique name or uuid (of a part, or of an item of a part)
        k_Region, // the parts whose box meets `region`
    };
    Kind kind = Kind::k_Items;
    std::vector<ItemRef> items;
    model::Box region; // board axes, nm; min at most max
};

// Session::RunScopedDrc's answer (M5-T7a; M5-T8b for a scope). Never in a journal.
struct ScopedDrcAnswer
{
    // UNSUPPORTED_SCOPE, UNKNOWN_REF or EMPTY_SCOPE, with nothing checked.
    std::optional<ErrorInfo> error;
    std::uint64_t revision = 0; // the head it checked: what that revision's entry changed (an edit's check)
    kicad::ScopedDrcResult check;
    // M5-T8b, a check of parts named: their IDs, sorted, each once. Empty for an edit's check.
    std::vector<std::string> scopePartIds;
};

struct ReplayResult
{
    std::optional<ErrorInfo> error; // BOARD_MISMATCH, or REPLAY_DIFFERS with the revision that differed
    std::int64_t entriesReplayed = 0;
    std::optional<kicad::BoardFingerprint>
        fingerprint; // the board after the replay (unset on BOARD_MISMATCH)
};

} // namespace perfboard::kernel
