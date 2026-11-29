// perfboard-api-bench: timings and the memory soak over gRPC, against `perfboard-engine serve`
// (M3-T11, M3 exit checks 3 and 4). A client only: links no KiCad.
//
//   perfboard-api-bench <address> <board.kicad_pcb> [--edits E] [--small S] [--drc D] [--scoped-edits N]
//   perfboard-api-bench <address> <board.kicad_pcb> --soak P --server-pid PID
//
// It opens one session on the board, then:
// - E one-op edits (default 1,000; 0 skips them), each followed by a one-step undo: the same edit as
//   perfboard-bench's (EditBench.hpp): PlaceAt one unlocked footprint 1 mm to the right, same angle and
//   side, footprints round and round, after one warm-up pass over all of them. The footprints and their
//   places come from the footprint view (Query), so the anchor is rounded to 1 µm; every undo still
//   brings the board back exactly. Steps grpc_apply_1op / grpc_undo_1op are the whole call as the client
//   sees it (a round trip); server_apply_1op / server_undo_1op are ApplyResult.duration_us (the call
//   inside the engine). Every result is checked: each edit commits, each undo brings the metrics back to
//   the loaded board's with no net left changed (`problems` must be 0), and `results_digest` must be the
//   same in every run.
// - S GetSessionInfo round trips (default 1,000; 0 skips): step small_call.
// - D full RunDrc calls (default 0): steps grpc_run_drc and server_run_drc (CheckReport.duration_us).
// - M5-T9 (exit check 6): N one-op edits with the scoped DRC (default 0): AddScopedEdits below; then, with E
//   edits too, the plain edits again (steps ending "_after_scoped", B456).
// - --soak P (P > 1,000) instead runs P edit + undo pairs and reads the server's resident memory
//   (/proc/PID/statm) and the journal's estimated bytes (GetSessionInfo.journal_bytes) every 1,000 pairs.
//   It reports the growth from pair 1,000 to the end. M3 exit check 4 (user decision, M3-T11): the server
//   may grow by at most what the same soak grows in one process (perfboard-bench --soak, its "session"
//   part: the journal's real memory) + 2 MB; scripts/bench.sh compares the two. (journal_bytes is only an
//   estimate, about 30 % below the journal's real memory.) Start the server with --max-journal-entries 0:
//   P pairs add 2P entries.
//
// Prints one JSON report. Exit codes: 0 ok, 1 a call failed, 2 bad command line, 3 an edit, undo or soak
// pair went wrong (the report is still printed).

#include "TimingStats.hpp"
#include "perfboard/api/GrpcErrors.hpp"
#include "perfboard/core/Hash.hpp"
#include "perfboard/engine/v2/perfboard_engine.grpc.pb.h"

#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <exception>
#include <format>
#include <fstream>
#include <grpcpp/grpcpp.h>
#include <memory>
#include <nlohmann/json.hpp>
#include <optional>
#include <span>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vector>

namespace {

namespace pb = perfboard::engine::v2;
using perfboard::bench::Summarize;
using perfboard::bench::TimingSummary;
using Clock = std::chrono::steady_clock;

constexpr int k_exitCallFailed = 1;
constexpr int k_exitBadCommandLine = 2;
constexpr int k_exitCheckFailed = 3;
constexpr std::int64_t k_nmPerMm = 1'000'000;
constexpr double k_ddegPerDegree = 10.0;
// Copied from EditBench.hpp (k_soakGrowthFromPair) and BenchMain.cpp (ParseCount): those files need KiCad.
constexpr std::int64_t k_soakSampleEvery = 1'000; // also where the growth is measured from

struct Options
{
    std::string address;
    std::string boardPath;
    std::int64_t edits = 1'000;
    std::int64_t smallCalls = 1'000;
    std::int64_t drcRuns = 0;
    std::int64_t scopedEdits = 0; // M5-T9
    std::optional<std::int64_t> soakPairs;
    std::int64_t serverPid = 0; // --soak only
};

std::optional<std::int64_t> ParseCount(const std::string_view text, const std::int64_t minimum)
{
    std::int64_t value = 0;
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (error != std::errc() || end != text.data() + text.size() || value < minimum) {
        return std::nullopt;
    }
    return value;
}

std::optional<Options> ParseCommandLine(const std::span<char*> args)
{
    if (args.size() < 3 || args.size() % 2 == 0) {
        return std::nullopt;
    }
    Options options;
    options.address = args[1];
    options.boardPath = args[2];
    for (std::size_t i = 3; i + 1 < args.size(); i += 2) {
        const std::string_view name(args[i]);
        const std::string_view value(args[i + 1]);
        std::optional<std::int64_t> count;
        if (name == "--edits") {
            count = ParseCount(value, 0);
            options.edits = count.value_or(0);
        } else if (name == "--small") {
            count = ParseCount(value, 0);
            options.smallCalls = count.value_or(0);
        } else if (name == "--drc") {
            count = ParseCount(value, 0);
            options.drcRuns = count.value_or(0);
        } else if (name == "--scoped-edits") {
            count = ParseCount(value, 0);
            options.scopedEdits = count.value_or(0);
        } else if (name == "--soak") {
            count = ParseCount(value, k_soakSampleEvery + 1);
            options.soakPairs = count;
        } else if (name == "--server-pid") {
            count = ParseCount(value, 1);
            options.serverPid = count.value_or(0);
        }
        if (!count) {
            return std::nullopt;
        }
    }
    if (options.soakPairs.has_value() != (options.serverPid != 0)) {
        return std::nullopt; // --soak and --server-pid go together
    }
    return options;
}

double MsSince(const Clock::time_point start)
{
    return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
}

// A failed call: its status and the server's ErrorInfo, as one message.
std::runtime_error CallFailed(const std::string& call, const grpc::Status& status,
                              const grpc::ClientContext& context)
{
    const auto error = perfboard::api::ErrorInfoOf(context);
    return std::runtime_error(
        std::format("{} failed: {} {}", call, static_cast<int>(status.error_code()),
                    error ? error->code() + ": " + error->message() : status.error_message()));
}

// The edit of one footprint: PlaceAt 1 mm to the right, same angle and side.
pb::ApplyRequest MoveRequest(const std::string& sessionId, const nlohmann::json& footprint)
{
    pb::ApplyRequest request;
    pb::Transaction& transaction = *request.mutable_transaction();
    transaction.mutable_branch()->set_session_id(sessionId);
    transaction.set_intent("bench: move one footprint");
    pb::Op& op = *transaction.add_ops();
    op.set_op_id("move");
    pb::PlaceAt& place = *op.mutable_place_at();
    if (footprint.contains("id")) { // the refdes repeats on the board
        place.mutable_item()->set_uuid(footprint.at("id").get<std::string>());
    } else {
        place.mutable_item()->set_refdes(footprint.at("ref").get<std::string>());
    }
    const auto toNm = [](const nlohmann::json& mm) { return std::llround(mm.get<double>() * k_nmPerMm); };
    place.mutable_position()->set_x_nm(toNm(footprint.at("at").at(0)) + k_nmPerMm);
    place.mutable_position()->set_y_nm(toNm(footprint.at("at").at(1)));
    place.set_rotation_ddeg(
        static_cast<std::int32_t>(std::lround(footprint.value("rot", 0.0) * k_ddegPerDegree)));
    return request;
}

nlohmann::json ToJson(const std::vector<double>& samplesMs)
{
    const TimingSummary summary = Summarize(samplesMs);
    return {{"runs", summary.runs},      {"min_ms", summary.minMs}, {"median_ms", summary.medianMs},
            {"p95_ms", summary.p95Ms},   {"p99_ms", summary.p99Ms}, {"max_ms", summary.maxMs},
            {"mean_ms", summary.meanMs}, {"samples_ms", samplesMs}};
}

// One session on one board, and the calls the bench makes on it.
class BenchClient
{
public:
    BenchClient(const std::shared_ptr<grpc::Channel>& channel, const std::string& boardPath);
    ~BenchClient();
    BenchClient(const BenchClient&) = delete;
    BenchClient& operator=(const BenchClient&) = delete;
    BenchClient(BenchClient&&) = delete;
    BenchClient& operator=(BenchClient&&) = delete;

    // The move requests of every unlocked footprint, in the footprint view's order (by refdes).
    [[nodiscard]] std::vector<pb::ApplyRequest> MoveRequests();
    [[nodiscard]] pb::DesignMetrics Metrics();
    [[nodiscard]] pb::SessionInfo Info();
    [[nodiscard]] pb::ApplyResult Apply(const pb::ApplyRequest& request);
    [[nodiscard]] pb::ApplyResult Undo(std::uint64_t toRevision, bool shouldCheck = false);
    [[nodiscard]] pb::CheckReport RunDrc();

private:
    std::unique_ptr<pb::EngineService::Stub> m_stub;
    std::string m_sessionId;
};

BenchClient::BenchClient(const std::shared_ptr<grpc::Channel>& channel, const std::string& boardPath)
    : m_stub(pb::EngineService::NewStub(channel))
{
    pb::OpenSessionRequest request;
    request.set_kicad_project_path(boardPath);
    pb::OpenSessionResponse response;
    grpc::ClientContext context;
    const grpc::Status status = m_stub->OpenSession(&context, request, &response);
    if (!status.ok()) {
        throw CallFailed("OpenSession", status, context);
    }
    m_sessionId = response.session_info().session_id();
}

BenchClient::~BenchClient()
{
    pb::CloseSessionRequest request;
    request.mutable_session_ref()->set_session_id(m_sessionId);
    pb::CloseSessionResponse response;
    grpc::ClientContext context;
    static_cast<void>(m_stub->CloseSession(&context, request, &response)); // best effort at the end
}

std::vector<pb::ApplyRequest> BenchClient::MoveRequests()
{
    pb::QueryRequest request;
    request.mutable_branch()->set_session_id(m_sessionId);
    constexpr std::int64_t k_everywhereNm = 3'000'000'000; // beyond KiCad's 32-bit nanometres
    request.mutable_region()->mutable_min()->set_x_nm(-k_everywhereNm);
    request.mutable_region()->mutable_min()->set_y_nm(-k_everywhereNm);
    request.mutable_region()->mutable_max()->set_x_nm(k_everywhereNm);
    request.mutable_region()->mutable_max()->set_y_nm(k_everywhereNm);
    request.set_max_items(1'000'000);
    pb::QueryResponse response;
    grpc::ClientContext context;
    const grpc::Status status = m_stub->Query(&context, request, &response);
    if (!status.ok()) {
        throw CallFailed("Query", status, context);
    }
    std::vector<pb::ApplyRequest> moves;
    const nlohmann::json view =
        nlohmann::json::parse(response.items_json()); // parsed once; the loop below reads from it
    for (const nlohmann::json& footprint : view.at("footprints")) {
        if (!footprint.contains("lock")) {
            moves.push_back(MoveRequest(m_sessionId, footprint));
        }
    }
    if (moves.empty()) {
        throw std::runtime_error("the board has no unlocked footprint");
    }
    return moves;
}

pb::DesignMetrics BenchClient::Metrics()
{
    pb::GetMetricsRequest request;
    request.mutable_branch_ref()->set_session_id(m_sessionId);
    pb::GetMetricsResponse response;
    grpc::ClientContext context;
    const grpc::Status status = m_stub->GetMetrics(&context, request, &response);
    if (!status.ok()) {
        throw CallFailed("GetMetrics", status, context);
    }
    return response.design_metrics();
}

pb::SessionInfo BenchClient::Info()
{
    pb::GetSessionInfoRequest request;
    request.mutable_session_ref()->set_session_id(m_sessionId);
    pb::GetSessionInfoResponse response;
    grpc::ClientContext context;
    const grpc::Status status = m_stub->GetSessionInfo(&context, request, &response);
    if (!status.ok()) {
        throw CallFailed("GetSessionInfo", status, context);
    }
    return response.session_info();
}

pb::ApplyResult BenchClient::Apply(const pb::ApplyRequest& request)
{
    pb::ApplyResponse response;
    grpc::ClientContext context;
    const grpc::Status status = m_stub->Apply(&context, request, &response);
    if (!status.ok()) {
        throw CallFailed("Apply", status, context);
    }
    return response.apply_result();
}

pb::ApplyResult BenchClient::Undo(const std::uint64_t toRevision, const bool shouldCheck)
{
    pb::UndoRequest request;
    request.mutable_branch()->set_session_id(m_sessionId);
    request.set_to_revision(toRevision);
    request.mutable_checks()->set_scoped_drc(shouldCheck);
    request.set_intent("bench: undo");
    pb::UndoResponse response;
    grpc::ClientContext context;
    const grpc::Status status = m_stub->Undo(&context, request, &response);
    if (!status.ok()) {
        throw CallFailed("Undo", status, context);
    }
    return response.apply_result();
}

pb::CheckReport BenchClient::RunDrc()
{
    pb::RunDrcRequest request;
    request.mutable_branch()->set_session_id(m_sessionId);
    request.set_full(true);
    pb::RunDrcResponse response;
    grpc::ClientContext context;
    const grpc::Status status = m_stub->RunDrc(&context, request, &response);
    if (!status.ok()) {
        throw CallFailed("RunDrc", status, context);
    }
    return response.check_report();
}

bool SameMetrics(const pb::DesignMetrics& a, const pb::DesignMetrics& b)
{
    return a.unrouted_connections() == b.unrouted_connections() &&
           a.ratsnest_length_nm() == b.ratsnest_length_nm();
}

// What the edits produced.
struct EditTimes
{
    std::vector<double> applyMs; // round trips
    std::vector<double> undoMs;
    std::vector<double> serverApplyMs; // ApplyResult.duration_us
    std::vector<double> serverUndoMs;
    std::uint64_t resultsDigest = 0;
    std::int64_t problems = 0;
};

// One edit and its undo. Adds the times when `isMeasured`; counts a problem if either didn't do exactly
// what it should.
void EditAndUndo(BenchClient& client, const pb::ApplyRequest& move, const pb::DesignMetrics& loaded,
                 const bool isMeasured, EditTimes& times)
{
    const Clock::time_point applyStart = Clock::now();
    const pb::ApplyResult applied = client.Apply(move);
    const double applyMs = MsSince(applyStart);
    if (!applied.committed()) {
        ++times.problems;
        return;
    }
    const Clock::time_point undoStart = Clock::now();
    const pb::ApplyResult undone = client.Undo(applied.new_revision() - 1);
    const double undoMs = MsSince(undoStart);
    if (!undone.committed() || undone.nets_not_restored() != 0 || !SameMetrics(undone.metrics(), loaded)) {
        ++times.problems;
    }
    if (isMeasured) {
        times.applyMs.push_back(applyMs);
        times.undoMs.push_back(undoMs);
        times.serverApplyMs.push_back(static_cast<double>(applied.duration_us()) / 1000.0);
        times.serverUndoMs.push_back(static_cast<double>(undone.duration_us()) / 1000.0);
        times.resultsDigest = perfboard::core::Fnv1a64(std::format("{} {} {}", times.resultsDigest,
                                                                   applied.metrics().unrouted_connections(),
                                                                   applied.metrics().ratsnest_length_nm()));
    }
}

// `suffix` (M5-T9, B456): the same edits timed again after the scoped ones, under step names ending in it
// (KiCad's thread pool stays at the scoped check's size after one).
void AddEdits(BenchClient& client, const std::int64_t edits, nlohmann::json& report,
              const std::string& suffix = "")
{
    if (edits == 0) {
        return; // skipped: the step is not in the report
    }
    const std::vector<pb::ApplyRequest> moves = client.MoveRequests();
    const pb::DesignMetrics loaded = client.Metrics();
    EditTimes times;
    for (const pb::ApplyRequest& move : moves) { // warm-up: the first edit of a footprint builds caches
        EditAndUndo(client, move, loaded, /* isMeasured */ false, times);
    }
    for (std::int64_t i = 0; i < edits; ++i) {
        EditAndUndo(client, moves[static_cast<std::size_t>(i) % moves.size()], loaded, /* isMeasured */ true,
                    times);
    }
    report["edits" + suffix] = {
        {"footprints_edited", moves.size()},
        {"warmup_edits", moves.size()},
        {"op", "PlaceAt: 1 mm to the right, same angle and side; then a one-step undo"},
        {"results_digest", std::format("{:016x}", times.resultsDigest)},
        {"problems", times.problems}};
    report["steps"]["grpc_apply_1op" + suffix] = ToJson(times.applyMs);
    report["steps"]["grpc_undo_1op" + suffix] = ToJson(times.undoMs);
    report["steps"]["server_apply_1op" + suffix] = ToJson(times.serverApplyMs);
    report["steps"]["server_undo_1op" + suffix] = ToJson(times.serverUndoMs);
}

// M5-T9: the edit of `move`'s footprint by `kind` (0: the move itself, 1: a turn by 90 degrees, 2: a flip),
// asking for the scoped DRC.
pb::ApplyRequest ScopedEdit(const pb::ApplyRequest& move, const std::size_t kind)
{
    pb::ApplyRequest request = move;
    pb::Transaction& transaction = *request.mutable_transaction();
    transaction.mutable_checks()->set_scoped_drc(true);
    pb::Op& op = *transaction.mutable_ops(0);
    const pb::ItemRef item = op.place_at().item();
    constexpr std::int32_t k_quarterDdeg = 900;
    if (kind == 1) {
        transaction.set_intent("bench: turn one footprint");
        op.set_op_id("turn");
        *op.mutable_rotate()->mutable_item() = item;
        op.mutable_rotate()->set_rotation_ddeg(k_quarterDdeg);
    } else if (kind == 2) {
        transaction.set_intent("bench: flip one footprint");
        op.set_op_id("flip");
        *op.mutable_flip()->mutable_item() = item;
    }
    return request;
}

// M5-T9 (exit check 6): `edits` one-op edits, each an Apply with the scoped DRC (a move, a turn or a flip,
// by turns, over every unlocked footprint), each followed by an undo with the scoped DRC, after one full
// RunDrc (the findings the checks compare with) and one warm-up pass over every footprint. Steps
// grpc_apply_1op_scoped_drc (the round trip), server_apply_1op_scoped_drc (ApplyResult.duration_us) and
// server_scoped_check_1op (the check's own report.duration_us). Every edit must commit and carry a check
// with a base, every undo bring the metrics back.
void AddScopedEdits(BenchClient& client, const std::int64_t edits, nlohmann::json& report)
{
    if (edits == 0) {
        return;
    }
    const std::vector<pb::ApplyRequest> moves = client.MoveRequests();
    const pb::DesignMetrics loaded = client.Metrics();
    static_cast<void>(client.RunDrc());
    std::vector<double> roundTripMs;
    std::vector<double> serverMs;
    std::vector<double> checkMs;
    std::int64_t problems = 0;
    std::int64_t newFindings = 0;
    std::map<std::string, std::string> leftOut; // what the fast check doesn't look at: type -> reason
    bool isPourLeftOut = false;
    const auto total = static_cast<std::int64_t>(moves.size()) + edits;
    for (std::int64_t i = 0; i < total; ++i) {
        const bool isMeasured = i >= static_cast<std::int64_t>(moves.size()); // the first pass warms up
        const auto index = static_cast<std::size_t>(i);
        const pb::ApplyRequest request = ScopedEdit(moves[index % moves.size()], (index / moves.size()) % 3);
        const Clock::time_point start = Clock::now();
        const pb::ApplyResult applied = client.Apply(request);
        const double ms = MsSince(start);
        if (!applied.committed() || !applied.check().checked() || !applied.check().has_base()) {
            ++problems;
            continue;
        }
        newFindings += applied.check().new_count();
        for (const pb::TypeNotChecked& type : applied.check().report().types_not_checked()) {
            leftOut.emplace(type.type(), pb::NotCheckedReason_Name(type.reason()));
        }
        isPourLeftOut = isPourLeftOut || applied.check().report().pour_findings_not_checked();
        const pb::ApplyResult undone = client.Undo(applied.new_revision() - 1, true);
        if (!undone.committed() || !SameMetrics(undone.metrics(), loaded) || !undone.check().has_base()) {
            ++problems;
        }
        if (isMeasured) {
            roundTripMs.push_back(ms);
            serverMs.push_back(static_cast<double>(applied.duration_us()) / 1000.0);
            checkMs.push_back(static_cast<double>(applied.check().report().duration_us()) / 1000.0);
        }
    }
    report["scoped_edits"] = {
        {"footprints_edited", moves.size()},
        {"warmup_edits", moves.size()},
        {"op", "a move 1 mm right, a turn by 90 degrees or a flip, by turns, with scoped_drc; "
               "then a one-step undo with scoped_drc; after one full RunDrc"},
        {"new_findings", newFindings},
        {"types_not_checked", leftOut},
        {"pour_findings_not_checked", isPourLeftOut},
        {"problems", problems}};
    report["steps"]["grpc_apply_1op_scoped_drc"] = ToJson(roundTripMs);
    report["steps"]["server_apply_1op_scoped_drc"] = ToJson(serverMs);
    report["steps"]["server_scoped_check_1op"] = ToJson(checkMs);
}

void AddSmallCalls(BenchClient& client, const std::int64_t calls, nlohmann::json& report)
{
    if (calls == 0) {
        return; // skipped: the step is not in the report
    }
    std::vector<double> ms;
    for (std::int64_t i = 0; i < calls; ++i) {
        const Clock::time_point start = Clock::now();
        static_cast<void>(client.Info());
        ms.push_back(MsSince(start));
    }
    report["steps"]["small_call"] = ToJson(ms);
}

void AddDrc(BenchClient& client, const std::int64_t runs, nlohmann::json& report)
{
    if (runs == 0) {
        return; // skipped: the step is not in the report
    }
    std::vector<double> ms;
    std::vector<double> serverMs;
    for (std::int64_t i = 0; i < runs; ++i) {
        const Clock::time_point start = Clock::now();
        const pb::CheckReport drc = client.RunDrc();
        ms.push_back(MsSince(start));
        serverMs.push_back(static_cast<double>(drc.duration_us()) / 1000.0);
    }
    report["steps"]["grpc_run_drc"] = ToJson(ms);
    report["steps"]["server_run_drc"] = ToJson(serverMs);
}

// The server's resident memory, from /proc/PID/statm (its second number, in pages).
std::int64_t ResidentBytes(const std::int64_t pid)
{
    std::ifstream statm(std::format("/proc/{}/statm", pid));
    std::int64_t totalPages = 0;
    std::int64_t residentPages = 0;
    if (!(statm >> totalPages >> residentPages)) {
        throw std::runtime_error(std::format("can't read /proc/{}/statm", pid));
    }
    const long pageBytes = sysconf(_SC_PAGESIZE);
    if (pageBytes <= 0) {
        throw std::runtime_error("can't read the page size");
    }
    return residentPages * pageBytes;
}

// Returns false if a pair went wrong. Whether the growth is within M3 exit check 4 is for scripts/bench.sh.
bool AddSoak(BenchClient& client, const Options& options, nlohmann::json& report)
{
    const std::int64_t pairs = options.soakPairs.value_or(0); // set: Run only calls this for --soak
    const std::vector<pb::ApplyRequest> moves = client.MoveRequests();
    const pb::DesignMetrics loaded = client.Metrics();
    EditTimes times;
    nlohmann::json samples = nlohmann::json::array();
    std::int64_t fromRssBytes = 0;
    std::int64_t fromJournalBytes = 0;
    for (std::int64_t pair = 1; pair <= pairs; ++pair) {
        EditAndUndo(client, moves[static_cast<std::size_t>(pair - 1) % moves.size()], loaded,
                    /* isMeasured */ false, times);
        if (pair % k_soakSampleEvery == 0 || pair == pairs) {
            const std::int64_t rss = ResidentBytes(options.serverPid);
            const auto journal = static_cast<std::int64_t>(client.Info().journal_bytes());
            samples.push_back({{"pair", pair}, {"server_rss_bytes", rss}, {"journal_bytes", journal}});
            if (pair == k_soakSampleEvery) {
                fromRssBytes = rss;
                fromJournalBytes = journal;
            }
        }
    }
    const nlohmann::json& last = samples.back();
    const std::int64_t rssGrowthBytes = last["server_rss_bytes"].get<std::int64_t>() - fromRssBytes;
    const std::int64_t journalGrowthBytes = last["journal_bytes"].get<std::int64_t>() - fromJournalBytes;
    report["soak"] = {{"pairs", pairs},
                      {"growth_measured_from_pair", k_soakSampleEvery},
                      {"problems", times.problems},
                      {"server_rss_growth_bytes", rssGrowthBytes},
                      {"journal_estimate_growth_bytes", journalGrowthBytes},
                      {"samples", samples}};
    return times.problems == 0;
}

int Run(const Options& options)
{
    grpc::ChannelArguments arguments;
    arguments.SetMaxReceiveMessageSize(-1); // the server caps every message itself
    const std::shared_ptr<grpc::Channel> channel =
        grpc::CreateCustomChannel(options.address, grpc::InsecureChannelCredentials(), arguments);
    if (!channel->WaitForConnected(std::chrono::system_clock::now() + std::chrono::seconds(30))) {
        throw std::runtime_error("no engine answers at " + options.address);
    }
    BenchClient client(channel, options.boardPath);
    nlohmann::json report;
    report["board"] = options.boardPath;
    report["address"] = options.address;
    bool isOk = true;
    if (options.soakPairs) {
        isOk = AddSoak(client, options, report);
    } else {
        AddEdits(client, options.edits, report);
        isOk = !report.contains("edits") || report["edits"]["problems"].get<std::int64_t>() == 0;
        AddScopedEdits(client, options.scopedEdits, report);
        isOk = isOk && (!report.contains("scoped_edits") ||
                        report["scoped_edits"]["problems"].get<std::int64_t>() == 0);
        if (options.scopedEdits > 0) { // B456: plain edits again, now that a scoped check sized KiCad's pool
            AddEdits(client, options.edits, report, "_after_scoped");
            isOk = isOk && (!report.contains("edits_after_scoped") ||
                            report["edits_after_scoped"]["problems"].get<std::int64_t>() == 0);
        }
        AddSmallCalls(client, options.smallCalls, report);
        AddDrc(client, options.drcRuns, report);
    }
    static_cast<void>(std::fputs((report.dump(2) + "\n").c_str(), stdout));
    return isOk ? 0 : k_exitCheckFailed;
}

} // namespace

int main(int argc, char** argv)
{
    // No exception may leave main (docs/CODING_STANDARD.md §3.3, Zone C).
    try {
        const std::optional<Options> options =
            ParseCommandLine(std::span<char*>(argv, static_cast<std::size_t>(argc)));
        if (!options) {
            static_cast<void>(std::fputs(
                "usage: perfboard-api-bench <address> <board.kicad_pcb> [--edits E] [--small S] [--drc D] "
                "[--scoped-edits N]\n"
                "       perfboard-api-bench <address> <board.kicad_pcb> --soak P>1000 --server-pid PID\n",
                stderr));
            return k_exitBadCommandLine;
        }
        return Run(*options);
    } catch (const std::exception& error) {
        static_cast<void>(std::fputs((std::string("error: ") + error.what() + "\n").c_str(), stderr));
    } catch (...) {
        static_cast<void>(std::fputs("error: unknown exception\n", stderr));
    }
    return k_exitCallFailed;
}
