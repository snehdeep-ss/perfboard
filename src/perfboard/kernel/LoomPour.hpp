// LoomPour (internal, L1-V2; the M7c plan's "T6a's rule and design (L1-V1, 2026-11-19)", points 4 to 10): the
// power and ground joins of a Loom route. A pin no track of its net's width can leave, on a net with a pour,
// gets a short thinner track (the stub) and, where a pour of its net lies on another layer, a through via
// that lands in it (solvers/PourJoins.hpp chooses both).
//
// - PlaceJoins: before the first pass, on the store that holds the board's own copper. The joins' pieces go
//   into the store fixed (SearchCopper::isLocked and isPourJoin: never taken out by a pass, never split, a
//   wall for other nets, joined anywhere by their own net), and each via gets a keep-clear ring on the pour's
//   layer (model::WallKind::k_PourRing: the via's disc, with the pour's clearance plus its smallest width),
//   so no other net runs so near it that the fill can't reach it. With the switch off (SessionOptions::
//   isJoiningPours) nothing is placed: the plan is made only for the trace. If the plan fails (it throws), no
//   join is placed, the route goes on as without joins, and the trace and the counts say why.
// - The joins are Loom's: they go into the route's one track list (one ROUTE entry, one undo step; replay
//   takes them in again with no router).
// - The trial after the drawing (point 6, MakePourCheck; LoomPourCheck.hpp runs it): only when a join has a
//   via, after the thermal repair; also after a time stop (one import more, its time in the trace), not after
//   a cancel (SkipPourCheck: the vias stay, the trace says why). The drawing is taken in
//   on trial (the import refills the pours), KiCad's connectivity says which of our join vias a filled
//   island of a zone of its net joins to some other item (kicad::FindPourJoinedVias), and the trial is
//   undone exactly (a failed undo marks the session broken, as the thermal check's). A join via KiCad's fill
//   did not join is taken out, unless another via or a track of its net from another layer ends on it (then
//   it is a layer change of the route); its stub is cut back to the farthest point other copper of the net
//   touches, or goes whole (ApplyPourCheck, LoomPourCopper.hpp's TakeOutUnjoined). So no lone via and no
//   free stub end is left (KiCad's `via_dangling`, `track_dangling`). One trial, no second round.
// - No stub is ever placed without a via: a pad with no via site gets nothing (`PourJoin::why` says why).
//
// License: GPL-3.0-or-later (links KiCad through perfboard_kicad).

#pragma once

#include "perfboard/core/EngineException.hpp"
#include "perfboard/kernel/LoomPlan.hpp"
#include "perfboard/kernel/LoomPourCopper.hpp"
#include "perfboard/kernel/LoomTrace.hpp"
#include "perfboard/kernel/RouteRequest.hpp"
#include "perfboard/kicad/BoardEditor.hpp"
#include "perfboard/kicad/ExistingTracks.hpp"
#include "perfboard/kicad/TrackData.hpp"
#include "perfboard/model/RoutingWalls.hpp"
#include "perfboard/solvers/PourJoins.hpp"
#include "perfboard/solvers/RouteCopper.hpp"

#include <cstdint>
#include <exception>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class BOARD;

namespace perfboard::kernel {

// What the session asks of the joins (SessionOptions::isJoiningPours, isFailingPourJoinsForTests), and
// whether the plan must be made at all (a trace wants it even with placing off).
struct JoinSwitches
{
    bool isPlacing = false;
    bool isPlanning = false; // placing, or a trace is on
    bool isFailingForTests = false;
};

// The joins of one route (the header).
struct PlacedJoins
{
    std::vector<solvers::WalledInPad> walled;
    std::vector<solvers::PourJoin> joins;
    // By join: the store's pieces of it now, in the plan's order (empty when not placed, with no site, or
    // taken out), and what became of it.
    std::vector<std::vector<solvers::PieceId>> pieces;
    std::vector<JoinState> states;
    bool isPlaced = false;
    std::string failure; // why the plan failed ("": it didn't, or wasn't asked)
    double ms = 0.0;     // the plan's and the placing's time
};

// Makes the plan and, with `switches.isPlacing`, places it (the header). `walls` and `store` must be the
// route's (the rings go into `walls`, the pieces into `store`).
[[nodiscard]] PlacedJoins PlaceJoins(const LoomPlan& plan, model::RoutingWalls& walls,
                                     solvers::RouteCopper& store, const JoinSwitches& switches);

// The joins' plan into the trace (LoomTrace.hpp's TracePourJoins), before the first pass: each join with its
// via's number in the store once placed. `walls` and `store` are the route's.
void TraceJoins(LoomTrace& trace, const LoomPlan& plan, const model::RoutingWalls& walls,
                const solvers::RouteCopper& store, const PlacedJoins& placed);

// The joins' counts into the route's (the M7c design's point 10; LoomStats's `pour...` fields).
void CountJoins(const PlacedJoins& placed, const model::RoutingFacts& facts, LoomStats& stats);

// The joins' vias still in the store, as plain tracks in the joins' order (for the pour check).
[[nodiscard]] std::vector<kicad::TrackData>
PourViasOf(const PlacedJoins& placed, const solvers::RouteCopper& store, const LoomPlan& plan);

// The pour check's answer for PourViasOf's vias, in their order (1: the fill joins it; one answer for each):
// each join becomes k_Joined, or, not joined, what LoomPourCopper.hpp's TakeOutUnjoined makes of it (the
// via kept as routing, or taken out and the stub cut back or taken out; all the unjoined joins together, so
// no stub is left with a free end). A `pour_unjoined` line for each join not joined (with `kept_by`), then a
// `pour_check` line with `ms` (the trial's time) and `why` (`note`: "" or why it ran though a stop came)
// (`trace` may be null). NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the trial's time, then the
// note on it
void ApplyPourCheck(PlacedJoins& placed, solvers::RouteCopper& store,
                    const std::vector<std::uint8_t>& isJoined, const LoomPlan& plan, double ms,
                    std::string_view note, LoomTrace* trace);

// Every placed join stays k_Placed (no check): a `pour_check` line says why (`trace` may be null).
void SkipPourCheck(const char* why, LoomTrace* trace);

// For each of `vias` (TrackData of join vias), 1 if KiCad's fill joins it to a pour of its net once
// `tracks` are taken in; nothing if the trial import refused the tracks (nothing is known then); the empty
// function: no check.
using PourCheck = std::function<std::optional<std::vector<std::uint8_t>>(
    const std::vector<kicad::TrackData>& tracks, const std::vector<kicad::TrackData>& vias)>;

// `tracks` taken in on trial as the real import will take them in at `revision`, `read()` asked on the board
// so changed, and the trial undone (also when `read` throws). Nothing if the import refuses the tracks (the
// real import reports them). A failed or inexact undo sets `isBroken` (the session's) before the error goes
// on: the board has changed with no journal entry; `notUndone` is that error's whole text (a literal, so the
// adapter's public-name map can find it in the sources).
template <typename TRead>
[[nodiscard]] auto ReadOnTrial(kicad::BoardEditor& editor, const std::vector<kicad::TrackData>& tracks,
                               const std::uint64_t loadHash, const std::uint64_t revision,
                               const kicad::ExistingTracks existing, bool& isBroken, const TRead& read,
                               const char* const notUndone) -> std::optional<decltype(read())>
{
    kicad::RoutingResult trial;
    try {
        trial = editor.ImportTracks(tracks, loadHash, revision, existing);
    } catch (const core::EngineException& error) {
        if (kicad::IsImportRefusal(error.GetCode())) {
            return std::nullopt;
        }
        isBroken = true; // KiCad failed part-way: the board may hold a part of the trial
        throw;
    } catch (...) {
        isBroken = true;
        throw;
    }
    std::optional<decltype(read())> answer;
    std::exception_ptr readFailure;
    try {
        answer = read();
    } catch (...) {
        readFailure = std::current_exception();
    }
    kicad::RoutingResult undone;
    try {
        undone = editor.RestoreRouting(trial.record);
    } catch (...) {
        isBroken = true;
        throw;
    }
    if (undone.netsNotRestored != 0 || undone.overrideMismatches != 0 || undone.fillDigestMismatches != 0) {
        isBroken = true;
        throw core::EngineException(core::ErrorCode::k_Internal, notUndone);
    }
    if (readFailure) {
        std::rethrow_exception(readFailure);
    }
    return answer;
}

// The trial of point 6 (the header), as a PourCheck. `isBroken` must outlive it.
// NOLINTBEGIN(bugprone-easily-swappable-parameters): the load's hash then the revision, as ImportTracks
[[nodiscard]] PourCheck MakePourCheck(BOARD& board, kicad::BoardEditor& editor, std::uint64_t loadHash,
                                      std::uint64_t revision, kicad::ExistingTracks existing, bool& isBroken);
// NOLINTEND(bugprone-easily-swappable-parameters)

} // namespace perfboard::kernel
