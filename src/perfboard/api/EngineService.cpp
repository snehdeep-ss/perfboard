// The service's core: construction, the board thread and session checks, and the session RPCs. The other
// RPCs are in EngineServiceEdits.cpp (Apply, Undo, GetJournal), EngineServiceViews.cpp (Query, RunDrc,
// Render), EngineServiceJobs.cpp (OptimizePlacement, D1-T8; Route, D1-T14) and EngineServiceOutputs.cpp
// (Export, D1-T17d).

#include "perfboard/api/EngineService.hpp"

#include "perfboard/api/ClosestNames.hpp"
#include "perfboard/api/GrpcErrors.hpp"
#include "perfboard/api/ProtoMapping.hpp"
#include "perfboard/api/RootPaths.hpp"
#include "perfboard/api/SchematicMapping.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"
#include "perfboard/model/Regions.hpp"

#include <chrono>
#if defined(__GLIBC__)
#include <malloc.h>
#endif
#include <exception>
#include <format>
#include <system_error>
#include <utility>

namespace perfboard::api {

namespace {

namespace pb = engine::v2;

constexpr double k_nm2PerMm2 = 1e12;

// A board path a caller sent, made canonical and checked against the board root.
struct CheckedPath
{
    std::filesystem::path path;
    grpc::StatusCode code = grpc::StatusCode::OK; // OK: `path` is usable; else `error` says why
    kernel::ErrorInfo error;
};

// The board's path checked against the root (RootPaths.hpp), then its kind.
CheckedPath CheckBoardPath(const std::string& requested, const std::filesystem::path& root)
{
    const PathInRoot resolved = ResolveInRoot(requested, root);
    if (resolved.problem == PathInRoot::Problem::k_NotFound) {
        return {{},
                grpc::StatusCode::NOT_FOUND,
                MakeErrorInfo(error_code::k_boardNotFound, "no board at " + requested,
                              "give the path of an existing .kicad_pcb file inside the board root")};
    }
    if (resolved.problem == PathInRoot::Problem::k_OutsideRoot) {
        return {{},
                grpc::StatusCode::PERMISSION_DENIED,
                MakeErrorInfo(
                    error_code::k_boardOutsideRoot, requested + " is outside the board root",
                    "the engine opens only boards inside the folder it was started with (--board-root)")};
    }
    const std::filesystem::path& path = resolved.path;
    if (path.extension() != ".kicad_pcb" || !std::filesystem::is_regular_file(path)) {
        return {{},
                grpc::StatusCode::INVALID_ARGUMENT,
                MakeErrorInfo(error_code::k_badBoardPath, requested + " is not a .kicad_pcb file",
                              "give the path of the board file; its project is found next to it")};
    }
    return {path, grpc::StatusCode::OK, {}};
}

// Fields of OpenSessionRequest that M3 can't honour are refused, never ignored (M3-Q13).
std::optional<kernel::ErrorInfo> CheckOpenFields(const pb::OpenSessionRequest& request,
                                                 const std::string& engineVersion)
{
    if (request.from_case() == pb::OpenSessionRequest::kNewDesign) {
        return MakeErrorInfo(error_code::k_unsupportedField, "new_design is not supported yet",
                             "open an existing board with kicad_project_path");
    }
    if (request.from_case() != pb::OpenSessionRequest::kKicadProjectPath) {
        return MakeErrorInfo(error_code::k_badBoardPath, "no board or schematic given",
                             "set kicad_project_path to a .kicad_pcb file, or new_schematic or "
                             "schematic_project_path for a schematic");
    }
    if (request.has_fab()) {
        return MakeErrorInfo(error_code::k_unsupportedField, "fab profiles are not supported yet",
                             "leave fab unset; the board's own design rules are used");
    }
    if (request.seed() != 0) {
        return MakeErrorInfo(error_code::k_unsupportedSeed, "seed must be 0",
                             "the engine's ID seed is a fixed constant (exact undo and replay depend on it)");
    }
    if (!request.pin_engine_version().empty() && request.pin_engine_version() != engineVersion) {
        return MakeErrorInfo(error_code::k_engineVersionMismatch,
                             "this engine is '" + engineVersion + "', not '" + request.pin_engine_version() +
                                 "'",
                             "start the engine version you pinned, or leave pin_engine_version empty");
    }
    return std::nullopt;
}

// A generator for session IDs, seeded from the system's entropy source (never KiCad's KIID, M3-Q12).
std::mt19937_64 SeededGenerator()
{
    std::random_device entropy;
    std::seed_seq seed{entropy(), entropy(), entropy(), entropy()};
    return std::mt19937_64(seed);
}

} // namespace

EngineService::EngineService(BoardThread& board, ServiceOptions options)
    : m_board(&board), m_options(std::move(options)),
      m_engineVersion("engine " + m_options.facts.engineCommit + ", KiCad " + m_options.facts.kicadCommit),
      m_engineFacts(ToProto(m_options.facts)), m_idGenerator(SeededGenerator())
{
    std::error_code failed;
    m_options.boardRoot = std::filesystem::canonical(m_options.boardRoot, failed);
    if (failed || !std::filesystem::is_directory(m_options.boardRoot)) {
        throw core::EngineException(core::ErrorCode::k_InvalidArgument,
                                    "the board root is not an existing folder: " +
                                        m_options.boardRoot.string());
    }
}

EngineService::~EngineService() = default;

grpc::Status EngineService::OnBoard(grpc::ServerContext& context,
                                    const std::function<grpc::Status()>& work) noexcept
{
    try {
        grpc::Status status;
        const bool hasRun = m_board->Run([&] {
            // Any failure inside KiCad or the kernel: the board's state is unknown from here on.
            const auto fail = [&](const std::string& what) {
                if (m_session) {
                    m_isBroken = true;
                }
                status = ErrorStatus(
                    context, grpc::StatusCode::INTERNAL,
                    MakeErrorInfo(error_code::k_internal, what,
                                  m_session ? "close the session (only CloseSession works now)" : ""));
            };
            try {
                status = work();
                RecordEntryTimes();
            } catch (const std::exception& error) { // core::EngineException included
                fail(error.what());
            } catch (...) {
                fail("unknown error");
            }
        });
        if (!hasRun) {
            return ErrorStatus(context, grpc::StatusCode::UNAVAILABLE,
                               MakeErrorInfo(error_code::k_serverStopping, "the engine is shutting down",
                                             "start the engine again and open a new session"));
        }
        return status;
    } catch (const std::exception& error) {
        return {grpc::StatusCode::INTERNAL, std::string("internal error: ") + error.what()};
    } catch (...) {
        return {grpc::StatusCode::INTERNAL, "internal error"};
    }
}

std::optional<grpc::Status> EngineService::CheckSession(grpc::ServerContext& context,
                                                        const std::string& sessionId) const
{
    if (IsSchematicSession(sessionId)) { // M8b-T8
        return ErrorStatus(
            context, grpc::StatusCode::FAILED_PRECONDITION,
            MakeErrorInfo(error_code::k_wrongSessionKind, "this is a schematic session",
                          "a board call needs a board session (OpenSession with "
                          "kicad_project_path); a schematic session answers ApplySchematic, RunErc, "
                          "Undo, Query.sheet, Render (VIEW_SCHEMATIC) and Export"));
    }
    if (!m_session || sessionId != m_sessionId) {
        return ErrorStatus(
            context, grpc::StatusCode::NOT_FOUND,
            MakeErrorInfo(error_code::k_unknownSession, "no open session with ID '" + sessionId + "'",
                          "use the session_id OpenSession returned; a closed session is gone"));
    }
    if (m_isBroken) {
        return ErrorStatus(context, grpc::StatusCode::FAILED_PRECONDITION,
                           MakeErrorInfo(error_code::k_sessionBroken, "an earlier call failed inside KiCad",
                                         "close the session and open the board again"));
    }
    return std::nullopt;
}

std::optional<grpc::Status> EngineService::CheckBranch(grpc::ServerContext& context,
                                                       const pb::BranchRef& branch) const
{
    if (auto problem = CheckSession(context, branch.session_id())) {
        return problem;
    }
    if (!branch.branch_id().empty() && branch.branch_id() != "main") {
        return ErrorStatus(context, grpc::StatusCode::NOT_FOUND,
                           MakeErrorInfo(error_code::k_unknownBranch,
                                         "no branch '" + branch.branch_id() + "'",
                                         "M3 has one branch: leave branch_id empty or use \"main\""));
    }
    return std::nullopt;
}

// L1-T4: the facts of the board just opened. A failure to read them never fails the open: the facts then say
// why, and the client warns that the board may be outside what perfboard is made for. The read only reads, so
// the session is as loaded either way. B848: the nets whose names read alike come from our model, so they are
// there either way.
pb::OpenFacts EngineService::ReadOpenFactsOrWhyNot()
{
    pb::OpenFacts facts;
    try {
        facts = ToProto(m_session->ReadOpenFacts(), m_session->GetModelConst());
    } catch (const std::exception& error) {
        facts = OpenFactsNotRead(error.what());
    } catch (...) { // KiCad's IO_ERROR is no std::exception
        facts = OpenFactsNotRead("an error that is not a standard exception (KiCad's?)");
    }
    for (std::string& name : ReadAlikeNetNames(m_session->GetModelConst().GetDesignConst().netNames)) {
        facts.add_read_alike_nets(std::move(name));
    }
    return facts;
}

pb::SessionInfo EngineService::MakeSessionInfo(const bool withHashes)
{
    pb::SessionInfo info;
    info.set_session_id(m_sessionId);
    info.set_main_branch_id("main");
    info.set_kind(pb::SESSION_KIND_BOARD); // M8b-T8
    info.set_revision(m_session->GetHeadRevision());
    info.set_engine_version(m_engineVersion);
    *info.mutable_engine_facts() = m_engineFacts; // L1-T10
    *info.mutable_metrics() = MakeMetrics();
    info.set_journal_entries(m_session->GetJournalConst().GetEntriesConst().size());
    info.set_journal_bytes(m_session->GetJournalConst().GetBytes()); // an estimate (kernel::MeasureEntry)
    std::int32_t copperLayers = 0;
    for (const kicad::BoardInspector::BoardLayer& layer : LayersAtHead()) {
        *info.add_layers() = ToProto(layer);
        copperLayers += layer.isCopper ? 1 : 0;
    }
    info.set_copper_layer_count(copperLayers);
    if (const std::optional<model::Box> box = m_session->GetModelConst().GetOutlineBox()) {
        *info.mutable_outline_box() = ToProto(*box);
        info.set_outline_area_mm2(info.metrics().board_area_mm2()); // MakeMetrics filled it (FillHeadMetrics)
    }
    if (withHashes) {
        *info.mutable_hashes() = ToProto(m_session->ComputeHashes());
    }
    if (m_openFacts) {
        *info.mutable_open_facts() = *m_openFacts;
    }
    return info;
}

const std::vector<kicad::BoardInspector::BoardLayer>& EngineService::LayersAtHead()
{
    if (m_layersRevision != m_session->GetHeadRevision()) {
        m_layers = m_session->ListLayers();
        m_layersRevision = m_session->GetHeadRevision();
    }
    return m_layers;
}

void EngineService::RecordEntryTimes()
{
    if (!m_session) {
        m_entryTimesMs.clear();
        return;
    }
    const std::size_t entries = m_session->GetJournalConst().GetEntriesConst().size();
    if (m_entryTimesMs.size() < entries) {
        const auto sinceEpoch = std::chrono::system_clock::now().time_since_epoch();
        m_entryTimesMs.resize(entries,
                              std::chrono::duration_cast<std::chrono::milliseconds>(sinceEpoch).count());
    }
}

void EngineService::FillHeadMetrics(pb::DesignMetrics& metrics) const
{
    const model::Board& board = m_session->GetModelConst();
    if (board.GetOutlineBox()) {
        metrics.set_board_area_mm2(model::OutlineAreaNm2(board.GetOutlineRings()) / k_nm2PerMm2);
    }
    *metrics.mutable_pours() = ToProto(m_session->GetPourAgeConst()); // M5-T9
}

pb::DesignMetrics EngineService::MakeMetrics() const
{
    pb::DesignMetrics metrics = ToProto(m_session->GetMetricsConst());
    FillHeadMetrics(metrics);
    // M5-T15 (B254): counted at each ask, not after each edit (an ApplyResult leaves them unset).
    const kicad::BoardInspector::ItemCounts counts = m_session->CountItems();
    metrics.set_zone_count(static_cast<std::int32_t>(counts.pours));
    metrics.set_filled_zone_count(static_cast<std::int32_t>(counts.filledPours));
    metrics.set_parts_with_copper(static_cast<std::int32_t>(counts.partsWithCopper));
    if (m_drcRevision && *m_drcRevision == m_session->GetHeadRevision()) {
        metrics.set_drc_errors(m_drcErrors);
        metrics.set_drc_warnings(m_drcWarnings);
    }
    return metrics; // else unset: "not checked at this revision", never a false "0 errors"
}

std::string EngineService::NewSessionId()
{
    // A random version-4 UUID (RFC 9562): 122 random bits, never written into a journal.
    std::array<std::uint8_t, 16> bytes{};
    for (std::size_t i = 0; i < bytes.size(); i += 8) {
        const std::uint64_t random = m_idGenerator();
        for (std::size_t k = 0; k < 8; ++k) {
            bytes.at(i + k) = static_cast<std::uint8_t>(random >> (8 * k));
        }
    }
    bytes[6] = static_cast<std::uint8_t>((bytes[6] & 0x0FU) | 0x40U); // version 4
    bytes[8] = static_cast<std::uint8_t>((bytes[8] & 0x3FU) | 0x80U); // variant
    std::string text;
    for (std::size_t i = 0; i < bytes.size(); ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) {
            text += '-';
        }
        text += std::format("{:02x}", bytes.at(i));
    }
    return text;
}

grpc::Status EngineService::OpenSession(grpc::ServerContext* context, const pb::OpenSessionRequest* request,
                                        pb::OpenSessionResponse* response) noexcept
{
    try {
        if (request->from_case() == pb::OpenSessionRequest::kNewSchematic ||
            request->from_case() == pb::OpenSessionRequest::kSchematicProjectPath) {
            return OpenSchematic(*context, *request, *response); // M8b-T8, EngineServiceSchematic.cpp
        }
        if (const auto error = CheckOpenFields(*request, m_engineVersion)) {
            return ErrorStatus(*context, grpc::StatusCode::INVALID_ARGUMENT, *error);
        }
        const CheckedPath board = CheckBoardPath(request->kicad_project_path(), m_options.boardRoot);
        if (board.code != grpc::StatusCode::OK) {
            return ErrorStatus(*context, board.code, board.error);
        }
        return OnBoard(*context, [&]() -> grpc::Status {
            if (m_session || m_schematic) {
                return ErrorStatus(
                    *context, grpc::StatusCode::FAILED_PRECONDITION,
                    MakeErrorInfo(error_code::k_sessionOpen, "a session is already open",
                                  "close it first: one engine process holds one board (start more "
                                  "engines for more boards)"));
            }
            try {
                kernel::SessionOptions options{m_options.facts.engineCommit, m_options.facts.kicadCommit,
                                               false, m_options.maxJournalEntries};
                options.routerLauncher = m_options.routerLauncher;
                options.isCrossCheckingLoom = m_options.isCrossCheckingLoom;
                options.maxJournalBytes = m_options.maxJournalBytes;
                m_session = std::make_unique<kernel::Session>(board.path, std::move(options));
            } catch (const core::EngineException&) { // L1-F3: parts that share an ID, or not a board
                const LoadRefusal refused = ToLoadRefusal(std::current_exception());
                return ErrorStatus(*context,
                                   refused.isSharedPartIds ? grpc::StatusCode::FAILED_PRECONDITION
                                                           : grpc::StatusCode::INVALID_ARGUMENT,
                                   refused.error);
            }
            m_openFacts = ReadOpenFactsOrWhyNot();
            m_sessionId = NewSessionId();
            m_isBroken = false;
            *response->mutable_session_info() = MakeSessionInfo();
            return grpc::Status::OK;
        });
    } catch (const std::exception& error) {
        return {grpc::StatusCode::INTERNAL, std::string("internal error: ") + error.what()};
    }
}

grpc::Status EngineService::CloseSession(grpc::ServerContext* context, const pb::CloseSessionRequest* request,
                                         pb::CloseSessionResponse* /*response*/) noexcept
{
    return OnBoard(*context, [&]() -> grpc::Status {
        if (IsSchematicSession(request->session_ref().session_id())) {
            return CloseSchematicOnBoard(*context, *request); // M8b-T8
        }
        if (!m_session || request->session_ref().session_id() != m_sessionId) {
            return ErrorStatus(
                *context, grpc::StatusCode::NOT_FOUND,
                MakeErrorInfo(error_code::k_unknownSession,
                              "no open session with ID '" + request->session_ref().session_id() + "'",
                              "use the session_id OpenSession returned; a closed session is gone"));
        }
        if (request->has_expect_revision() && request->expect_revision() != m_session->GetHeadRevision()) {
            return ErrorStatus(*context, grpc::StatusCode::FAILED_PRECONDITION,
                               MakeErrorInfo(kernel::error_code::k_staleRevision,
                                             "the head is revision " +
                                                 std::to_string(m_session->GetHeadRevision()) + ", not " +
                                                 std::to_string(request->expect_revision()),
                                             "nothing was closed: look at what changed, then close again"));
        }
        CloseOnBoardThread(); // a broken session can still be closed
#if defined(__GLIBC__)
        // M5-T13 (B444): the closed board's memory was freed on KiCad's pool threads too, and glibc keeps
        // freed pages in each thread's heap; hand every heap's free pages back, so an engine that opens board
        // after board doesn't keep each board's leftovers (measured: the M5 plan's "M5-T13 notes"). It costs
        // the close about 4.5 ms (median of 90 closes on cm5 and on One-Air-Max), never an edit.
        static_cast<void>(malloc_trim(0));
#endif
        return grpc::Status::OK;
    });
}

grpc::Status EngineService::GetSessionInfo(grpc::ServerContext* context,
                                           const pb::GetSessionInfoRequest* request,
                                           pb::GetSessionInfoResponse* response) noexcept
{
    return OnBoard(*context, [&]() -> grpc::Status {
        if (IsSchematicSession(request->session_ref().session_id())) { // M8b-T8
            if (request->with_fingerprint()) {
                return ErrorStatus(*context, grpc::StatusCode::INVALID_ARGUMENT,
                                   MakeErrorInfo(error_code::k_unsupportedField,
                                                 "with_fingerprint is for a board session",
                                                 "leave it unset; the schematic's journal has each sheet's "
                                                 "sha256 (GetJournal)"));
            }
            *response->mutable_session_info() = MakeSchematicSessionInfo();
            return grpc::Status::OK;
        }
        if (auto problem = CheckSession(*context, request->session_ref().session_id())) {
            return *std::move(problem);
        }
        *response->mutable_session_info() = MakeSessionInfo(request->with_fingerprint());
        return grpc::Status::OK;
    });
}

grpc::Status EngineService::GetMetrics(grpc::ServerContext* context, const pb::GetMetricsRequest* request,
                                       pb::GetMetricsResponse* response) noexcept
{
    return OnBoard(*context, [&]() -> grpc::Status {
        if (auto problem = CheckBranch(*context, request->branch_ref())) {
            return *std::move(problem);
        }
        *response->mutable_design_metrics() = MakeMetrics();
        return grpc::Status::OK;
    });
}

void EngineService::CloseOnBoardThread() noexcept
{
    m_schematic.reset(); // M8b-T8: asks the worker to quit and waits for it (then kills it)
    m_schematicRevision = 0;
    m_isSchematicReadOnly = false;
    m_isNewSchematic = false;
    m_schematicName.clear();
    m_schematicEntryTimesMs.clear();
    m_session.reset(); // unloads the board without saving (BoardLoader)
    m_sessionId.clear();
    m_isBroken = false;
    m_drcRevision.reset();
    m_entryTimesMs.clear();
    m_layersRevision.reset(); // the next session's revision 0 is another board
    m_layers.clear();
    m_openFacts.reset();
}

} // namespace perfboard::api
