// EngineService's jobs, each streamed as progress events, then one JobDone with the ApplyResult (or the
// refusal) and the job's report: OptimizePlacement (D1-T8), a placement search (the placement report), and
// Route (D1-T14), Freerouting's run and its session taken in, or Loom's drawing and its tracks (M7-T6) (the
// route report).
//
// A handler checks and maps the job on its gRPC thread, starts the work on the board thread (through
// OnBoard, on a helper thread so it can keep writing), looks for a cancel every k_cancelCheckEvery and writes
// a Progress event every k_progressEvery until the work is done (a job refused at once, e.g. a wrong session,
// writes none): a placement's from its solvers::SearchControl, a route's with the time the router has run
// (neither router reports progress of its own yet: B316). A cancelled call, a stream that can no longer be
// written, or a stop of the server cancels the work: the Session then commits nothing (JOB_CANCELLED). A
// cancel that comes after the search or the router has finished is too late: the result is committed as
// usual. The ServerContext is used from two threads: the board thread may add the error metadata
// (CheckSession, OnBoard) while this one writes and asks IsCancelled, which gRPC allows (they touch different
// parts of it); nothing else is shared but the control and the result.

#include "perfboard/api/DrcMapping.hpp"
#include "perfboard/api/EngineService.hpp"
#include "perfboard/api/GrpcErrors.hpp"
#include "perfboard/api/PlacementMapping.hpp"
#include "perfboard/api/ProtoMapping.hpp"
#include "perfboard/api/RouteMapping.hpp"
#include "perfboard/solvers/SearchControl.hpp"

#include <atomic>
#include <chrono>
#include <exception>
#include <format>
#include <future>
#include <optional>
#include <string>
#include <string_view>
#include <variant>

namespace perfboard::api {

namespace {

namespace pb = engine::v2;

// How often the handler writes progress (the plan asks for at least once a second).
constexpr std::chrono::milliseconds k_progressEvery{250};
// How often it looks for a cancelled call or a stop of the server: the board thread stays busy until the work
// sees the cancel, and the harness's Stop must end a run within 400 ms (TO_ENGINE item 22, B213). Looking
// only between progress writes kept the board busy up to 250 ms longer (now 22-25 ms from a cancel to a free
// board on ecc83's search: PlacementTest).
constexpr std::chrono::milliseconds k_cancelCheckEvery{20};

// The fields kept for branches (M6): refused, never ignored.
std::optional<kernel::ErrorInfo> CheckLaterFields(const pb::PlacementJob& job)
{
    if (job.candidates_to_return() > 1 || job.strategy_labels_size() > 0) {
        return MakeErrorInfo(error_code::k_unsupportedField,
                             "more than one candidate, and strategy labels, come with branches",
                             "branches: M6; ask for one candidate (0 or 1) and no strategy labels");
    }
    return std::nullopt;
}

pb::OptimizePlacementResponse ProgressEvent(const std::string& jobId, const solvers::SearchProgress& now)
{
    pb::OptimizePlacementResponse out;
    pb::JobEvent* event = out.mutable_job_event();
    event->set_job_id(jobId);
    pb::Progress* progress = event->mutable_progress();
    if (now.totalTries > 0) {
        progress->set_fraction(
            static_cast<float>(static_cast<double>(now.tries) / static_cast<double>(now.totalTries)));
    }
    if (now.seeds == 0) {
        progress->set_stage("starting");
    } else if (now.seedsDone < now.seeds) {
        progress->set_stage(std::format("searching: {} of {} seeds done", now.seedsDone, now.seeds));
    } else {
        progress->set_stage("finishing: every seed done");
    }
    if (now.bestCost) {
        progress->set_best_cost(*now.bestCost);
    }
    return out;
}

pb::RouteResponse RouteProgressEvent(const std::string& jobId, const std::string_view stages,
                                     const std::chrono::steady_clock::time_point start)
{
    pb::RouteResponse out;
    pb::JobEvent* event = out.mutable_job_event();
    event->set_job_id(jobId);
    const auto seconds =
        std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - start).count();
    event->mutable_progress()->set_stage(std::format("routing ({}): {} s", stages, seconds));
    return out;
}

// Until `finished` is ready: calls `cancel()` within k_cancelCheckEvery of the call being cancelled or the
// server being asked to stop (`stopRequested`, may be null), and writes `makeEvent()` every k_progressEvery
// (none once `isCancelled()`; a stream that breaks cancels too).
template <typename TResponse, typename TMakeEvent, typename TCancel, typename TIsCancelled>
void StreamProgress(grpc::ServerContext& context, grpc::ServerWriter<TResponse>& writer,
                    const std::future<grpc::Status>& finished, const std::atomic<bool>* stopRequested,
                    const TMakeEvent& makeEvent, const TCancel& cancel, const TIsCancelled& isCancelled)
{
    using Clock = std::chrono::steady_clock;
    bool isOpen = true;
    Clock::time_point nextWrite = Clock::now() + k_progressEvery;
    while (finished.wait_for(k_cancelCheckEvery) != std::future_status::ready) {
        if (context.IsCancelled() || (stopRequested != nullptr && stopRequested->load())) {
            cancel();
        }
        if (Clock::now() < nextWrite) {
            continue;
        }
        nextWrite = Clock::now() + k_progressEvery;
        if (isOpen && !isCancelled()) {
            isOpen = writer.Write(makeEvent());
            if (!isOpen) {
                cancel(); // nobody can learn the result: commit nothing
            }
        }
    }
}

} // namespace

grpc::Status
EngineService::OptimizePlacement(grpc::ServerContext* context, const pb::OptimizePlacementRequest* request,
                                 grpc::ServerWriter<pb::OptimizePlacementResponse>* writer) noexcept
{
    try {
        // Checked and mapped on the gRPC thread (no KiCad), as Apply does.
        const pb::PlacementJob& job = request->placement_job();
        if (auto problem = CheckLaterFields(job)) {
            return ErrorStatus(*context, grpc::StatusCode::INVALID_ARGUMENT, *problem);
        }
        auto converted = ToKernel(job);
        if (const auto* error = std::get_if<kernel::ErrorInfo>(&converted)) {
            return ErrorStatus(*context, grpc::StatusCode::INVALID_ARGUMENT, *error);
        }
        const kernel::PlacementRequest& placement = std::get<kernel::PlacementRequest>(converted);
        const std::string jobId = std::format("placement-{}", ++m_jobCount);
        solvers::SearchControl control;
        pb::JobDone done;
        std::future<grpc::Status> finished = std::async(std::launch::async, [&] {
            return OnBoard(*context, [&]() -> grpc::Status {
                // The branch ID is the planner's (UNKNOWN_BRANCH in the ApplyResult, as for Apply).
                if (auto problem = CheckSession(*context, job.branch().session_id())) {
                    return *std::move(problem);
                }
                const kernel::OptimizeResult result = m_session->OptimizePlacement(placement, &control);
                done = ToJobDone(result);
                AddEditCheck(result.apply, placement.checks.scopedDrc, m_session->GetModelConst(),
                             *done.mutable_apply_result());
                FillHeadMetrics(*done.mutable_apply_result()->mutable_metrics());
                return grpc::Status::OK;
            });
        });
        try {
            StreamProgress(
                *context, *writer, finished, m_stopRequested,
                [&] { return ProgressEvent(jobId, control.GetProgress()); }, [&] { control.Cancel(); },
                [&] { return control.IsCancelled(); });
        } catch (...) {
            control.Cancel(); // don't keep the board busy for a job nobody will hear about
            throw;
        }
        grpc::Status status = finished.get();
        if (!status.ok()) {
            return status;
        }
        pb::OptimizePlacementResponse last;
        last.mutable_job_event()->set_job_id(jobId);
        *last.mutable_job_event()->mutable_done() = std::move(done);
        static_cast<void>(writer->Write(last)); // a stream that broke just now: the result is in the journal
        return grpc::Status::OK;
    } catch (const std::exception& error) {
        return {grpc::StatusCode::INTERNAL, std::string("internal error: ") + error.what()};
    } catch (...) {
        return {grpc::StatusCode::INTERNAL, "internal error"};
    }
}

grpc::Status EngineService::Route(grpc::ServerContext* context, const pb::RouteRequest* request,
                                  grpc::ServerWriter<pb::RouteResponse>* writer) noexcept
{
    try {
        // Checked and mapped on the gRPC thread (no KiCad); the Session checks the numbers.
        const pb::RouteJob& job = request->route_job();
        if (auto problem = CheckRouteLaterFields(job)) {
            return ErrorStatus(*context, grpc::StatusCode::INVALID_ARGUMENT, *problem);
        }
        const kernel::RouteRequest route = ToKernel(job);
        const std::string_view stages = route.router == kernel::k_loomName ? "copy, Loom's drawing, import"
                                                                           : "export, Freerouting, import";
        const std::string jobId = std::format("route-{}", ++m_jobCount);
        std::atomic<bool> cancel{false};
        pb::JobDone done;
        const std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
        std::future<grpc::Status> finished = std::async(std::launch::async, [&] {
            return OnBoard(*context, [&]() -> grpc::Status {
                if (auto problem = CheckSession(*context, job.branch().session_id())) {
                    return *std::move(problem);
                }
                done = ToJobDone(m_session->Route(route, &cancel));
                FillHeadMetrics(*done.mutable_apply_result()->mutable_metrics());
                return grpc::Status::OK;
            });
        });
        try {
            StreamProgress(
                *context, *writer, finished, m_stopRequested,
                [&] { return RouteProgressEvent(jobId, stages, start); }, [&] { cancel = true; },
                [&] { return cancel.load(); });
        } catch (...) {
            cancel = true; // don't keep the board busy for a job nobody will hear about
            throw;
        }
        grpc::Status status = finished.get();
        if (!status.ok()) {
            return status;
        }
        pb::RouteResponse last;
        last.mutable_job_event()->set_job_id(jobId);
        *last.mutable_job_event()->mutable_done() = std::move(done);
        static_cast<void>(writer->Write(last)); // a stream that broke just now: the result is in the journal
        return grpc::Status::OK;
    } catch (const std::exception& error) {
        return {grpc::StatusCode::INTERNAL, std::string("internal error: ") + error.what()};
    } catch (...) {
        return {grpc::StatusCode::INTERNAL, "internal error"};
    }
}

} // namespace perfboard::api
