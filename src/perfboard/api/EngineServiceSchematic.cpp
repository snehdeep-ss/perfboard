// EngineService's schematic sessions (M8b-T8, ADR-0030; the rules: "M8b-T8: the API rules" in
// docs/plan/milestones/M8b-schematic-engine.md). The engine starts one worker program per schematic session
// (kernel::SchematicWorker) and maps each RPC to one request of its pipe (SchematicMapping.hpp). The worker
// does every KiCad step; this file holds no KiCad. Each RPC is a Zone C boundary: no exception leaves it.
//
// A worker that ends (it crashed, someone killed it, a call ran past its time limit) ends its session: that
// call and every later one answer WORKER_DIED (FAILED_PRECONDITION; WORKER_TIMEOUT for the call that timed
// out), the engine stays up, and CloseSession works. The journal lives in the worker, so the work is gone
// with it: a new session takes the transactions again (kernel::k_workerLostHint). An answer the engine can't
// read (a mapping that throws) loses the session the same way: WORKER_BAD_ANSWER.

#include "perfboard/api/AiViews.hpp"
#include "perfboard/api/EngineService.hpp"
#include "perfboard/api/GrpcErrors.hpp"
#include "perfboard/api/ProtoMapping.hpp"
#include "perfboard/api/RootPaths.hpp"
#include "perfboard/api/SchematicMapping.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"

#include <algorithm>
#include <chrono>
#include <exception>
#include <filesystem>
#include <format>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

namespace perfboard::api {

namespace {

namespace pb = engine::v2;

using Clock = std::chrono::steady_clock;

// A schematic project needs the worker longer than one edit: loading a big project and its first save.
constexpr std::int32_t k_openTimeLimitMs = 120'000;

// A schematic project path a caller sent, made canonical and checked against the board root (as a board's).
struct CheckedSchematicPath
{
    std::filesystem::path path;
    grpc::StatusCode code = grpc::StatusCode::OK;
    kernel::ErrorInfo error;
};

// The project's path checked against the root as a board's is (RootPaths.hpp), then its kind.
CheckedSchematicPath CheckSchematicPath(const std::string& requested, const std::filesystem::path& root)
{
    const PathInRoot resolved = ResolveInRoot(requested, root);
    if (resolved.problem == PathInRoot::Problem::k_NotFound) {
        return {{},
                grpc::StatusCode::NOT_FOUND,
                MakeErrorInfo(error_code::k_schematicNotFound, "no schematic project at '" + requested + "'",
                              "give the path of a project inside the board root: its root .kicad_sch, its "
                              ".kicad_pro or its folder")};
    }
    if (resolved.problem == PathInRoot::Problem::k_OutsideRoot) {
        return {{},
                grpc::StatusCode::PERMISSION_DENIED,
                MakeErrorInfo(error_code::k_schematicOutsideRoot, requested + " is outside the board root",
                              "the engine opens only projects inside the folder it was started with "
                              "(--board-root)")};
    }
    const std::filesystem::path& path = resolved.path;
    const bool isProjectFile = std::filesystem::is_regular_file(path) &&
                               (path.extension() == ".kicad_sch" || path.extension() == ".kicad_pro");
    if (!isProjectFile && !std::filesystem::is_directory(path)) {
        return {{},
                grpc::StatusCode::INVALID_ARGUMENT,
                MakeErrorInfo(error_code::k_badSchematicPath, requested + " is not a schematic project",
                              "give its root .kicad_sch, its .kicad_pro or its folder")};
    }
    return {path, grpc::StatusCode::OK, {}};
}

// OpenSession's fields a schematic session can't honour, refused (M3-Q13).
std::optional<kernel::ErrorInfo> CheckSchematicOpenFields(const pb::OpenSessionRequest& request,
                                                          const std::string& engineVersion)
{
    if (request.has_fab()) {
        return MakeErrorInfo(error_code::k_unsupportedField, "a fab profile is for a board session",
                             "leave fab unset for a schematic");
    }
    if (request.seed() != 0) {
        return MakeErrorInfo(
            error_code::k_unsupportedSeed, "seed must be 0",
            "the schematic's ID seed is a fixed constant (exact undo and replay depend on it)");
    }
    if (!request.pin_engine_version().empty() && request.pin_engine_version() != engineVersion) {
        return MakeErrorInfo(error_code::k_engineVersionMismatch,
                             "this engine is '" + engineVersion + "', not '" + request.pin_engine_version() +
                                 "'",
                             "start the engine version you pinned, or leave pin_engine_version empty");
    }
    if (request.from_case() == pb::OpenSessionRequest::kNewSchematic) {
        return CheckSchematicName(request.new_schematic().name());
    }
    return std::nullopt;
}

// Render's fields that are the board's, refused for a schematic picture (never ignored).
std::optional<kernel::ErrorInfo> CheckSchematicRender(const pb::RenderRequest& request)
{
    std::string boardField;
    if (request.layers_size() > 0) {
        boardField = "layers";
    } else if (request.highlight_nets_size() > 0) {
        boardField = "highlight_nets";
    } else if (request.annotate_findings()) {
        boardField = "annotate_findings";
    } else if (request.mark_decoupling()) {
        boardField = "mark_decoupling";
    } else if (request.mark_fixed_parts()) {
        boardField = "mark_fixed_parts";
    } else if (request.has_region()) {
        boardField = "region";
    }
    if (!boardField.empty()) {
        return MakeErrorInfo(error_code::k_unsupportedField, boardField + " is for a board picture",
                             "a schematic picture is one whole sheet: give sheet, format and width_px only");
    }
    if (request.format() != pb::RenderRequest::FORMAT_UNSPECIFIED &&
        request.format() != pb::RenderRequest::FORMAT_PNG &&
        request.format() != pb::RenderRequest::FORMAT_SVG) {
        return MakeErrorInfo(error_code::k_badEnum, "format is not a Format value",
                             "use FORMAT_PNG or FORMAT_SVG");
    }
    return std::nullopt;
}

// A worker started and its project opened (OpenSchematic).
struct StartedWorker
{
    std::unique_ptr<kernel::SchematicWorker> worker;
    OpenedSchematic facts;
};

// Starts the worker `program` and opens its project with `openParams`; or why not, as a status.
// NOLINTBEGIN(bugprone-easily-swappable-parameters): the program, then what it is asked to open
std::variant<StartedWorker, grpc::Status> StartWorker(grpc::ServerContext& context,
                                                      const std::filesystem::path& program,
                                                      const std::string& openParams, const bool isNew)
// NOLINTEND(bugprone-easily-swappable-parameters)
{
    StartedWorker started;
    try {
        started.worker = std::make_unique<kernel::SchematicWorker>(program);
    } catch (const core::EngineException& error) {
        return ErrorStatus(
            context, grpc::StatusCode::FAILED_PRECONDITION,
            MakeErrorInfo(error_code::k_schematicWorkerUnavailable,
                          std::string("the schematic worker can't start: ") + error.what(),
                          "build it (cmake --build build/Release --target perfboard-schematic): "
                          "it must sit beside perfboard-engine"));
    }
    const kernel::WorkerCallResult opened = started.worker->Call("open", openParams, k_openTimeLimitMs);
    if (!opened.resultJson) {
        kernel::ErrorInfo error = opened.error;
        if (!opened.IsWorkerLost()) {
            error =
                MakeErrorInfo(error_code::k_schematicLoadFailed,
                              std::format("{} ({})", opened.error.message, opened.error.code),
                              isNew ? "try again; if it fails again, report it"
                                    : "check that KiCad opens the project; the engine opens it as kicad-cli "
                                      "does");
        }
        return ErrorStatus(context, StatusOfWorkerError(error.code), error);
    }
    try {
        started.facts = ToOpenedSchematic(*opened.resultJson);
    } catch (const std::exception& error) {
        return ErrorStatus(context, grpc::StatusCode::INTERNAL,
                           MakeErrorInfo(kernel::error_code::k_workerBadAnswer, error.what(),
                                         "try again; if it fails again, report it (the worker was stopped)"));
    }
    return started;
}

std::int64_t MicrosecondsSince(const Clock::time_point start)
{
    return std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count();
}

} // namespace

bool EngineService::IsSchematicSession(const std::string& sessionId) const noexcept
{
    return m_schematic != nullptr && sessionId == m_sessionId;
}

std::optional<grpc::Status> EngineService::CheckSchematicSession(grpc::ServerContext& context,
                                                                 const pb::BranchRef& branch) const
{
    if (m_session && branch.session_id() == m_sessionId) {
        return ErrorStatus(context, grpc::StatusCode::FAILED_PRECONDITION,
                           MakeErrorInfo(error_code::k_wrongSessionKind, "this is a board session",
                                         "a schematic call needs a schematic session (OpenSession with "
                                         "new_schematic or schematic_project_path)"));
    }
    if (!IsSchematicSession(branch.session_id())) {
        return ErrorStatus(
            context, grpc::StatusCode::NOT_FOUND,
            MakeErrorInfo(error_code::k_unknownSession,
                          "no open session with ID '" + branch.session_id() + "'",
                          "use the session_id OpenSession returned; a closed session is gone"));
    }
    if (!branch.branch_id().empty() && branch.branch_id() != "main") {
        return ErrorStatus(
            context, grpc::StatusCode::NOT_FOUND,
            MakeErrorInfo(error_code::k_unknownBranch, "no branch '" + branch.branch_id() + "'",
                          "a schematic session has one branch: leave branch_id empty or use \"main\""));
    }
    return std::nullopt;
}

std::variant<std::string, grpc::Status> EngineService::CallWorker(grpc::ServerContext& context,
                                                                  const std::string_view method,
                                                                  const std::string_view paramsJson,
                                                                  const std::int32_t timeLimitMs)
{
    kernel::WorkerCallResult result = m_schematic->Call(method, paramsJson, timeLimitMs);
    if (result.resultJson) {
        return std::move(*result.resultJson);
    }
    return ErrorStatus(context, StatusOfWorkerError(result.error.code), result.error);
}

std::optional<grpc::Status> EngineService::MapAnswer(grpc::ServerContext& context,
                                                     const std::function<void()>& map)
{
    try {
        map();
        return std::nullopt;
    } catch (const std::exception& error) {
        const std::string why =
            std::string("the engine can't read the schematic worker's answer: ") + error.what();
        m_schematic->MarkLost(why);
        return ErrorStatus(
            context, grpc::StatusCode::INTERNAL,
            MakeErrorInfo(kernel::error_code::k_workerBadAnswer, why, std::string(kernel::k_workerLostHint)));
    }
}

void EngineService::RecordSchematicHead(const std::uint64_t revision)
{
    if (revision > m_schematicRevision) { // a time for each new entry (one entry a revision), as the board's
        const auto sinceEpoch = std::chrono::system_clock::now().time_since_epoch();
        m_schematicEntryTimesMs.resize(
            revision, std::chrono::duration_cast<std::chrono::milliseconds>(sinceEpoch).count());
    }
    m_schematicRevision = revision;
}

pb::SessionInfo EngineService::MakeSchematicSessionInfo() const
{
    pb::SessionInfo info;
    info.set_session_id(m_sessionId);
    info.set_main_branch_id("main");
    info.set_kind(pb::SESSION_KIND_SCHEMATIC);
    info.set_revision(m_schematicRevision);
    info.set_engine_version(m_engineVersion);
    *info.mutable_engine_facts() = m_engineFacts;  // L1-T10
    info.set_journal_entries(m_schematicRevision); // every entry is one revision (an apply or an undo_to)
    info.set_is_read_only(m_isSchematicReadOnly);
    return info;
}

std::optional<grpc::Status> EngineService::CheckSize(grpc::ServerContext& context,
                                                     google::protobuf::Message& response,
                                                     const std::string_view code, const std::string_view what,
                                                     const std::string_view hint) const
{
    const std::size_t bytes = response.ByteSizeLong(); // the whole message, field tags included
    if (bytes <= m_options.maxMessageBytes) {
        return std::nullopt;
    }
    response.Clear();
    return ErrorStatus(context, grpc::StatusCode::RESOURCE_EXHAUSTED,
                       MakeErrorInfo(code, std::format("{} is {} bytes, over the message limit", what, bytes),
                                     std::string(hint)));
}

grpc::Status EngineService::OpenSchematic(grpc::ServerContext& context, const pb::OpenSessionRequest& request,
                                          pb::OpenSessionResponse& response)
{
    if (const auto error = CheckSchematicOpenFields(request, m_engineVersion)) {
        return ErrorStatus(context, grpc::StatusCode::INVALID_ARGUMENT, *error);
    }
    const bool isNew = request.from_case() == pb::OpenSessionRequest::kNewSchematic;
    CheckedSchematicPath project;
    if (!isNew) {
        project = CheckSchematicPath(request.schematic_project_path(), m_options.boardRoot);
        if (project.code != grpc::StatusCode::OK) {
            return ErrorStatus(context, project.code, project.error);
        }
    }
    return OnBoard(context, [&]() -> grpc::Status {
        if (m_session || m_schematic) {
            return ErrorStatus(
                context, grpc::StatusCode::FAILED_PRECONDITION,
                MakeErrorInfo(error_code::k_sessionOpen, "a session is already open",
                              "close it first: one engine process holds one session (start more "
                              "engines for more)"));
        }
        auto started = StartWorker(context, m_options.schematicWorker,
                                   isNew ? OpenNewParams() : OpenProjectParams(project.path.string()), isNew);
        if (auto* status = std::get_if<grpc::Status>(&started)) {
            return *status;
        }
        auto& [worker, facts] = std::get<StartedWorker>(started);
        m_schematic = std::move(worker);
        m_schematicRevision = facts.revision;
        m_isSchematicReadOnly = facts.isReadOnly;
        m_isNewSchematic = isNew;
        m_schematicName = isNew && !request.new_schematic().name().empty()
                              ? request.new_schematic().name()
                              : std::string(k_defaultSchematicName);
        m_sessionId = NewSessionId();
        *response.mutable_session_info() = MakeSchematicSessionInfo();
        return grpc::Status::OK;
    });
}

grpc::Status EngineService::ApplySchematic(grpc::ServerContext* context,
                                           const pb::ApplySchematicRequest* request,
                                           pb::ApplySchematicResponse* response) noexcept
{
    try {
        const Clock::time_point start = Clock::now();
        // Mapped on the gRPC thread; a malformed message never reaches the worker (INVALID_ARGUMENT even with
        // a wrong session, as Apply).
        auto converted = ToWorkerTransaction(request->schematic_transaction());
        if (const auto* error = std::get_if<kernel::ErrorInfo>(&converted)) {
            return ErrorStatus(*context, grpc::StatusCode::INVALID_ARGUMENT, *error);
        }
        return OnBoard(*context, [&]() -> grpc::Status {
            pb::BranchRef session;
            session.set_session_id(request->schematic_transaction().branch().session_id());
            // The branch ID is the worker's planner's (UNKNOWN_BRANCH as a transaction error, as Apply's).
            if (auto problem = CheckSchematicSession(*context, session)) {
                return *std::move(problem);
            }
            auto answer = CallWorker(*context, "apply", ApplyParams(std::get<std::string>(converted)));
            if (auto* status = std::get_if<grpc::Status>(&answer)) {
                return *status;
            }
            pb::ApplyResult& result = *response->mutable_apply_result();
            if (auto lost = MapAnswer(
                    *context, [&] { result = ToApplyResult(std::get<std::string>(answer), m_sessionId); })) {
                return *std::move(lost);
            }
            RecordSchematicHead(result.new_revision()); // the head after it, refused or not
            result.set_duration_us(MicrosecondsSince(start));
            return grpc::Status::OK;
        });
    } catch (const std::exception& error) {
        return {grpc::StatusCode::INTERNAL, std::string("internal error: ") + error.what()};
    } catch (...) {
        return {grpc::StatusCode::INTERNAL, "internal error"};
    }
}

grpc::Status EngineService::RunErc(grpc::ServerContext* context, const pb::RunErcRequest* request,
                                   pb::RunErcResponse* response) noexcept
{
    try {
        const Clock::time_point start = Clock::now();
        return OnBoard(*context, [&]() -> grpc::Status {
            if (auto problem = CheckSchematicSession(*context, request->branch())) {
                return *std::move(problem);
            }
            auto answer = CallWorker(*context, "erc", "{}");
            if (auto* status = std::get_if<grpc::Status>(&answer)) {
                return *status;
            }
            pb::CheckReport& report = *response->mutable_check_report();
            if (auto lost =
                    MapAnswer(*context, [&] { report = ToCheckReport(std::get<std::string>(answer)); })) {
                return *std::move(lost);
            }
            report.set_duration_us(MicrosecondsSince(start));
            if (request->fail_on_disabled_rules() && report.disabled_rules_size() > 0) {
                std::string rules;
                for (const std::string& rule : report.disabled_rules()) {
                    rules += (rules.empty() ? "" : ", ") + rule;
                }
                response->Clear();
                return ErrorStatus(*context, grpc::StatusCode::FAILED_PRECONDITION,
                                   MakeErrorInfo(error_code::k_rulesDisabled, "ERC did not check: " + rules,
                                                 "see board_disabled_rules and types_not_checked in a report "
                                                 "without fail_on_disabled_rules"));
            }
            if (auto tooBig = CheckSize(*context, *response, error_code::k_reportTooBig, "the ERC report",
                                        "start the engine with a larger --max-message-mb")) {
                return *std::move(tooBig);
            }
            return grpc::Status::OK;
        });
    } catch (const std::exception& error) {
        return {grpc::StatusCode::INTERNAL, std::string("internal error: ") + error.what()};
    } catch (...) {
        return {grpc::StatusCode::INTERNAL, "internal error"};
    }
}

grpc::Status EngineService::QuerySheetOnBoard(grpc::ServerContext& context, const pb::QueryRequest& request,
                                              pb::QueryResponse& response)
{
    if (auto problem = CheckSchematicSession(context, request.branch())) {
        return *std::move(problem);
    }
    const std::size_t maxItems = request.max_items() == 0 ? static_cast<std::size_t>(k_defaultMaxItems)
                                                          : static_cast<std::size_t>(request.max_items());
    auto answer = CallWorker(context, "sheet", SheetParams(request.sheet(), maxItems));
    if (auto* status = std::get_if<grpc::Status>(&answer)) {
        return *status;
    }
    SheetAnswer sheet;
    if (auto lost = MapAnswer(context, [&] { sheet = ToSheetAnswer(std::get<std::string>(answer)); })) {
        return *std::move(lost);
    }
    response.set_items_json(std::move(sheet.itemsJson));
    response.set_summary(std::move(sheet.summary));
    if (auto tooBig =
            CheckSize(context, response, error_code::k_viewTooBig, "the view", "set a smaller max_items")) {
        return *std::move(tooBig);
    }
    return grpc::Status::OK;
}

grpc::Status EngineService::RenderSheetOnBoard(grpc::ServerContext& context, const pb::RenderRequest& request,
                                               pb::RenderResponse& response)
{
    if (const auto error = CheckSchematicRender(request)) {
        return ErrorStatus(context, grpc::StatusCode::INVALID_ARGUMENT, *error);
    }
    if (auto problem = CheckSchematicSession(context, request.branch())) {
        return *std::move(problem);
    }
    const bool isSvg = request.format() == pb::RenderRequest::FORMAT_SVG;
    auto answer = CallWorker(context, "render", RenderParams(request.sheet(), isSvg, request.width_px()));
    if (auto* status = std::get_if<grpc::Status>(&answer)) {
        return *status;
    }
    if (auto lost = MapAnswer(context, [&] { response = ToRenderResponse(std::get<std::string>(answer)); })) {
        return *std::move(lost);
    }
    if (auto tooBig = CheckSize(context, response, error_code::k_imageTooBig, "the picture",
                                "ask for a smaller width_px, or SVG")) {
        return *std::move(tooBig);
    }
    return grpc::Status::OK;
}

grpc::Status EngineService::ExportSchematicOnBoard(grpc::ServerContext& context,
                                                   const pb::ExportRequest& request,
                                                   pb::ExportResponse& response)
{
    // Export's own checks (RefusedAsk) took the format, accept_loss without a target and an unknown target.
    if (auto problem = CheckSchematicSession(context, request.branch())) {
        return *std::move(problem);
    }
    auto answer =
        CallWorker(context, "save_copy", SaveCopyParams(request.kicad_target(), request.accept_loss()));
    if (auto* status = std::get_if<grpc::Status>(&answer)) {
        return *status;
    }
    std::vector<std::string> warnings;
    std::map<std::string, std::string> files;
    std::optional<pb::KicadDowngrade> downgrade;
    if (auto lost = MapAnswer(context, [&] {
            const std::string& result = std::get<std::string>(answer);
            files = ToExportFiles(result, m_schematicName, m_isNewSchematic, warnings);
            downgrade = ToKicadDowngrade(result, m_schematicName, m_isNewSchematic);
        })) {
        return *std::move(lost);
    }
    if (downgrade) {
        *response.mutable_downgrade() = *std::move(downgrade);
    }
    for (auto& [name, bytes] : files) {
        (*response.mutable_files())[name] = std::move(bytes);
    }
    for (std::string& warning : warnings) {
        response.add_warnings(std::move(warning));
    }
    if (auto tooBig = CheckSize(context, response, error_code::k_exportTooBig, "the files",
                                "start the engine with a larger --max-message-mb")) {
        return *std::move(tooBig);
    }
    return grpc::Status::OK;
}

grpc::Status EngineService::UndoSchematicOnBoard(grpc::ServerContext& context, const pb::UndoRequest& request,
                                                 pb::UndoResponse& response)
{
    const Clock::time_point start = Clock::now();
    if (!request.intent().empty() || request.has_checks()) {
        return ErrorStatus(context, grpc::StatusCode::INVALID_ARGUMENT,
                           MakeErrorInfo(error_code::k_unsupportedField,
                                         "a schematic undo takes no intent and no checks",
                                         "leave intent and checks unset; call RunErc after the undo"));
    }
    if (auto problem = CheckSchematicSession(context, request.branch())) {
        return *std::move(problem);
    }
    // An undo replays the journal from the start (Q63 a): it may take longer than an edit.
    auto answer = CallWorker(context, "undo_to", UndoParams(request.to_revision()),
                             kernel::SchematicWorker::k_replayTimeLimitMs);
    if (auto* status = std::get_if<grpc::Status>(&answer)) {
        return *status;
    }
    pb::ApplyResult& result = *response.mutable_apply_result();
    if (auto lost =
            MapAnswer(context, [&] { result = ToUndoResult(std::get<std::string>(answer), m_sessionId); })) {
        return *std::move(lost);
    }
    RecordSchematicHead(result.new_revision()); // the head after it, refused or not
    result.set_duration_us(MicrosecondsSince(start));
    return grpc::Status::OK;
}

grpc::Status EngineService::JournalOfSchematicOnBoard(grpc::ServerContext& context,
                                                      pb::GetJournalResponse& response)
{
    auto answer = CallWorker(context, "journal", "{}");
    if (auto* status = std::get_if<grpc::Status>(&answer)) {
        return *status;
    }
    if (auto lost = MapAnswer(context, [&] {
            response.mutable_journal_blob()->set_journal_json(ToJournalText(std::get<std::string>(answer)));
        })) {
        return *std::move(lost);
    }
    for (const std::int64_t committed : m_schematicEntryTimesMs) { // beside the journal, never in it
        response.add_committed_unix_ms(committed);
    }
    if (auto tooBig = CheckSize(context, response, error_code::k_journalTooBig, "the journal",
                                "start the engine with a larger --max-message-mb")) {
        return *std::move(tooBig);
    }
    return grpc::Status::OK;
}

grpc::Status EngineService::CloseSchematicOnBoard(grpc::ServerContext& context,
                                                  const pb::CloseSessionRequest& request)
{
    if (request.has_expect_revision() && request.expect_revision() != m_schematicRevision) {
        return ErrorStatus(context, grpc::StatusCode::FAILED_PRECONDITION,
                           MakeErrorInfo(kernel::error_code::k_staleRevision,
                                         std::format("the head is revision {}, not {}", m_schematicRevision,
                                                     request.expect_revision()),
                                         "nothing was closed: look at what changed, then close again"));
    }
    CloseOnBoardThread(); // a worker that ended can still be closed
    return grpc::Status::OK;
}

} // namespace perfboard::api
