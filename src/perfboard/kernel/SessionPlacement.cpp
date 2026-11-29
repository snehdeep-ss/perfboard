// Session::OptimizePlacement (D1-T7): a placement job on the Session's model, and the winner as one
// transaction. In its own file to keep Session.cpp to its edits, undo and replay (docs/STRUCTURE.md's size
// guide).
//
// License: GPL-3.0-or-later (links KiCad through perfboard_kicad).

#include "perfboard/kernel/ModelPlacement.hpp"
#include "perfboard/kernel/PlacementCopper.hpp"
#include "perfboard/kernel/Session.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/kicad/BoardLoader.hpp"
#include "perfboard/kicad/PlacedCopperCheck.hpp"
#include "perfboard/solvers/PlacementSearch.hpp"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace perfboard::kernel {

namespace {

using Clock = std::chrono::steady_clock;

double MsSince(const Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// One target per part: where the winner put it.
std::vector<PartTarget> TargetsOf(const solvers::Placement& placement)
{
    std::vector<PartTarget> targets;
    targets.reserve(placement.poses.size());
    for (std::size_t p = 0; p < placement.poses.size(); ++p) {
        targets.push_back(
            {model::PartIndex{static_cast<std::uint32_t>(p)}, placement.poses[p], placement.sides[p] != 0});
    }
    return targets;
}

// The branch, revision and `room` (the item IDs' and the journal room's refusal, if any), then the job on the
// model (its decoupling pairs detected on `asOpened` unless the request gives its own).
std::variant<solvers::PlacementJob, ErrorInfo>
CheckAndResolve(const model::Board& model, const model::Board& asOpened, const PlacementRequest& request,
                const std::uint64_t head, std::optional<ErrorInfo> room)
{
    if (auto problem = CheckBranchAndRevision(request.branchId, request.expectRevision, head)) {
        return *std::move(problem);
    }
    if (room) {
        return *std::move(room);
    }
    const CheckPolicy& checks = request.checks; // M5-T9: as the planner refuses them, but before the search
    if (checks.refillZones || checks.renderThumbnail || (checks.scopedDrc && request.isDryRun)) {
        return ErrorInfo{std::string(error_code::k_unsupportedCheck),
                         "a placement job takes scoped_drc only of the checks, and not with dry_run",
                         {},
                         "turn refill_zones, render_thumbnail or dry_run off"};
    }
    return ResolveJob(model, request, &asOpened);
}

// The copper check's tries (L1-P1): each seed of `tries` as the planner turns its placement into changes, the
// same changes the commit would make. A seed whose plan isn't wholly valid ends the list there (its commit
// would be refused by the planner anyway, as before L1-P1): `tries.seeds` is cut to the tries made.
std::vector<kicad::CopperTry> MakeCopperTries(const model::Board& model, const solvers::SearchResult& found,
                                              CopperTries& tries, const std::uint64_t head)
{
    std::vector<kicad::CopperTry> made;
    for (const std::size_t seed : tries.seeds) {
        const Plan plan = PlanTransaction(
            MakePlacementTransaction(model, TargetsOf(found.seeds[seed].placement)), model, head);
        if (plan.transactionError || std::ranges::any_of(plan.results, [](const OpResult& result) {
                return result.status != OpResult::Status::k_Ok;
            })) {
            break;
        }
        kicad::CopperTry one;
        one.changes = plan.changes;
        for (const kicad::PlacementChange& change : plan.changes) {
            one.movedPartIds.push_back(change.footprintId);
        }
        std::ranges::sort(one.movedPartIds);
        one.movedPartIds.erase(std::ranges::unique(one.movedPartIds).begin(), one.movedPartIds.end());
        made.push_back(std::move(one));
    }
    tries.seeds.resize(made.size());
    return made;
}

ErrorInfo CancelledError()
{
    return {
        std::string(error_code::k_jobCancelled),
        "the job was cancelled before it committed anything (in its search, or in the copper check after it)",
        {},
        "nothing was changed; run the job again"};
}

// The commit of `placement` for the job's `request`: its parts' places, with the request's branch, revision,
// dry run and checks.
Transaction JobTransaction(const model::Board& model, const solvers::Placement& placement,
                           const std::string& intent, const PlacementRequest& request)
{
    Transaction transaction = MakePlacementTransaction(model, TargetsOf(placement), intent);
    transaction.branchId = request.branchId;
    transaction.expectRevision = request.expectRevision;
    transaction.isDryRun = request.isDryRun;
    transaction.checks = request.checks;
    return transaction;
}

// L1-P1: the copper check of `found`'s legal seeds on a private copy of `board`, its answer put into
// `report`: the seed to commit (the winner when the check had nothing to try), or the refusal (a cancel; none
// clean).
std::variant<std::size_t, ErrorInfo>
CheckCopper(BOARD& board, const model::Board& model, const solvers::SearchResult& found, const core::Nm gapNm,
            const std::uint64_t head, const solvers::SearchControl* control, PlacementReport& report)
{
    CopperTries tries = OrderCopperTries(found);
    const std::vector<kicad::CopperTry> copperTries = MakeCopperTries(model, found, tries, head);
    if (copperTries.empty()) {
        return found.winner;
    }
    const kicad::CopperCheckResult checked = kicad::CheckPlacedCopper(
        board, copperTries, [control] { return control != nullptr && control->IsCancelled(); });
    if (checked.isCancelled) {
        return CancelledError();
    }
    report.copper = DecideCopper(tries, checked);
    for (std::size_t i = 0; i < checked.tries.size(); ++i) {
        SeedSummary& seed = report.seeds[tries.seeds[i]];
        seed.isCopperChecked = true;
        seed.copperFindings = static_cast<std::int64_t>(checked.tries[i].findings.size());
    }
    if (report.copper.committed < 0) {
        report.notLegalReason = NotLegalReason::k_Copper;
        return CopperNotLegalError(model, report.copper, gapNm);
    }
    const auto chosen = static_cast<std::size_t>(report.copper.committed);
    report.after = found.seeds[chosen].terms;
    report.costAfter = found.seeds[chosen].cost;
    return chosen;
}

} // namespace

OptimizeResult Session::OptimizePlacement(const PlacementRequest& request, solvers::SearchControl* control)
{
    CheckUsable();
    const Clock::time_point start = Clock::now();
    OptimizeResult out;
    out.apply.newRevision = GetHeadRevision();
    out.apply.metrics = m_metrics;
    out.apply.pours = GetPourAgeConst();
    const auto refuse = [&out, start](ErrorInfo error) {
        out.apply.transactionError = std::move(error);
        out.apply.durationMs = MsSince(start);
        return out;
    };
    // L1-F3: a dry run is refused on such a board too: it is taken back by ID.
    std::variant<solvers::PlacementJob, ErrorInfo> resolved =
        CheckAndResolve(m_model, m_modelAsOpened, request, GetHeadRevision(),
                        request.isDryRun ? CheckItemIds() : CheckItemIdsAndRoom());
    if (auto* error = std::get_if<ErrorInfo>(&resolved)) {
        return refuse(std::move(*error));
    }
    const solvers::PlacementJob& job = std::get<solvers::PlacementJob>(resolved);
    const solvers::PlacementSearch search(m_model, job);
    // The whole intent before the search, so a too long one is refused before minutes of work.
    const std::string intent =
        JobIntent(request, job, solvers::MoveBudget(job, search.GetFixedConst().GetMovable().size()));
    if (intent.size() > k_maxTextBytes) {
        return refuse({std::string(error_code::k_textTooLong),
                       "the job's intent would be " + std::to_string(intent.size()) + " bytes, over " +
                           std::to_string(k_maxTextBytes),
                       {},
                       "shorten the intent"});
    }
    if (control != nullptr && control->IsCancelled()) {
        return refuse(CancelledError());
    }
    const solvers::SearchResult found = search.Run(solvers::AsPlaced(m_model), request.threads, control);
    out.report = MakePlacementReport(m_model, job, search.GetFixedConst(), found);
    out.report->areDecouplingPairsGiven = !request.decouplingPairs.empty();
    if (found.isCancelled) {
        return refuse(CancelledError());
    }
    if (!found.isLegal) {
        out.report->notLegalReason = NotLegalReason::k_Rules;
        return refuse(NotLegalError(m_model, job, found, *out.report));
    }
    std::variant<std::size_t, ErrorInfo> chosen =
        request.isCopperChecked ? CheckCopper(m_loader->GetBoard(), m_model, found, job.gapNm,
                                              GetHeadRevision(), control, *out.report)
                                : std::variant<std::size_t, ErrorInfo>(found.winner);
    if (auto* error = std::get_if<ErrorInfo>(&chosen)) {
        return refuse(std::move(*error));
    }
    const Transaction transaction =
        JobTransaction(m_model, found.seeds[std::get<std::size_t>(chosen)].placement, intent, request);
    if (!transaction.ops.empty()) {
        out.apply = Apply(transaction);
    }
    out.apply.durationMs = MsSince(start);
    return out;
}

} // namespace perfboard::kernel
