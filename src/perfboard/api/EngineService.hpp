// EngineService: the gRPC service (proto EngineService). Sessions (M3-T5: OpenSession, CloseSession,
// GetSessionInfo, GetMetrics), edits (M3-T6: Apply, Undo, GetJournal), a full DRC (M3-T7: RunDrc), the
// AI views (M3-T8/T9: Query), pictures (D1-T3: Render), the placement search (D1-T8: OptimizePlacement) and
// the route step (D1-T14: Route), both streamed (EngineServiceJobs.cpp), the calculators (SK-T7:
// Calculate, EngineServiceCalc.cpp, with no session) and the physics estimates (M5-T18: Analyze,
// EngineServiceAnalyze.cpp); every other RPC answers
// UNIMPLEMENTED with an ErrorInfo naming its planned milestone (UnbuiltRpcService, M4-T12) until it is built.
// A transaction the planner refuses is a normal answer (status OK, ApplyResult.transaction_error or per-op
// errors); a malformed one (ProtoMapping) is INVALID_ARGUMENT.
//
// One open session per process (M3-Q1, ADR-0013). Handlers run on gRPC's threads: they check the request
// (no KiCad) and hand everything that touches the board to the BoardThread, then wait. All session state
// below is used only on the board thread. No exception leaves a handler (Zone C): call-level problems are
// gRPC statuses with an ErrorInfo (GrpcErrors.hpp). If KiCad fails inside a call, the session is marked
// broken and only CloseSession works (as kernel::Session refuses further calls).
//
// Paths: a remote caller must not make the engine read any file, so a board path (a relative one is taken
// inside the board root) is made canonical (symlinks resolved) and must lie inside the board root.
//
// M8b-T8: a session is a board or a schematic (OpenSession's new_schematic or schematic_project_path). A
// schematic session holds a worker program (kernel::SchematicWorker, ADR-0030) that does the KiCad work; its
// handlers are in EngineServiceSchematic.cpp, and the RPCs both kinds answer (Undo, GetJournal,
// GetSessionInfo, CloseSession, Query.sheet, Render VIEW_SCHEMATIC, Export) turn to them when the session is
// a schematic. A board RPC on a schematic session, or the other way, is WRONG_SESSION_KIND. Still one open
// session per process.
//
// Uses kernel::Session, so it links KiCad: built as perfboard_api_service, used by the engine program. It
// never links KiCad's schematic half: the worker is another program.

#pragma once

#include "perfboard/api/BoardThread.hpp"
#include "perfboard/api/EngineFacts.hpp"
#include "perfboard/api/UnbuiltRpcs.hpp"
#include "perfboard/engine/v2/perfboard_engine.grpc.pb.h"
#include "perfboard/kernel/SchematicWorker.hpp"
#include "perfboard/kernel/Session.hpp"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace perfboard::api {

inline constexpr std::uint64_t k_defaultMaxJournalEntries = 20'000;    // per session (M3-T10; about 46 MB)
inline constexpr std::uint64_t k_maxJournalEntriesLimit = 100'000'000; // the largest --max-journal-entries
inline constexpr std::uint64_t k_maxJournalMbLimit = 1'000'000;        // the largest --max-journal-mb (1 TB)

struct ServiceOptions
{
    std::filesystem::path boardRoot; // only boards inside it may be opened (canonical)
    // L1-T10: what this engine is (its version, commits, source address and KiCad's file facts), for every
    // SessionInfo (engine_facts); its commits also go into the journal header and engine_version.
    EngineFacts facts;
    std::size_t maxMessageBytes = std::size_t{64} << 20U;         // GetJournal refuses a longer journal line
    std::uint64_t maxJournalEntries = k_defaultMaxJournalEntries; // 0: no limit
    std::filesystem::path
        routerLauncher; // Freerouting's, for Route (D1-T14, B152); empty: ROUTER_UNAVAILABLE
    // M7b-T9: every session's Loom routes are cross-checked (kernel::SessionOptions::isCrossCheckingLoom;
    // `perfboard-engine serve --loom-cross-check`): for count sheets, not for timed runs.
    bool isCrossCheckingLoom = false;
    // M8b-T8: the schematic worker program (`perfboard-schematic`, beside `perfboard-engine` in bin/),
    // started once per schematic session; empty or missing: a schematic OpenSession answers
    // SCHEMATIC_WORKER_UNAVAILABLE.
    std::filesystem::path schematicWorker;
    // L1-F2 (B623): each session's undo memory, by the journal's own count (kernel::SessionOptions::
    // maxJournalBytes; `serve --max-journal-mb`); 0: no limit.
    std::uint64_t maxJournalBytes = kernel::k_defaultMaxJournalBytes;
};

class EngineService final : public UnbuiltRpcService
{
public:
    // `board` must outlive the service. Throws core::EngineException (k_InvalidArgument) if the board root
    // is not an existing folder.
    EngineService(BoardThread& board, ServiceOptions options);
    ~EngineService() override;

    EngineService(const EngineService&) = delete;
    EngineService& operator=(const EngineService&) = delete;
    EngineService(EngineService&&) = delete;
    EngineService& operator=(EngineService&&) = delete;

    grpc::Status OpenSession(grpc::ServerContext* context, const engine::v2::OpenSessionRequest* request,
                             engine::v2::OpenSessionResponse* response) noexcept override;
    grpc::Status CloseSession(grpc::ServerContext* context, const engine::v2::CloseSessionRequest* request,
                              engine::v2::CloseSessionResponse* response) noexcept override;
    grpc::Status GetSessionInfo(grpc::ServerContext* context,
                                const engine::v2::GetSessionInfoRequest* request,
                                engine::v2::GetSessionInfoResponse* response) noexcept override;
    grpc::Status GetMetrics(grpc::ServerContext* context, const engine::v2::GetMetricsRequest* request,
                            engine::v2::GetMetricsResponse* response) noexcept override;
    grpc::Status Apply(grpc::ServerContext* context, const engine::v2::ApplyRequest* request,
                       engine::v2::ApplyResponse* response) noexcept override;
    grpc::Status Undo(grpc::ServerContext* context, const engine::v2::UndoRequest* request,
                      engine::v2::UndoResponse* response) noexcept override;
    grpc::Status GetJournal(grpc::ServerContext* context, const engine::v2::GetJournalRequest* request,
                            engine::v2::GetJournalResponse* response) noexcept override;
    // An AI view (M3-T8/T9): footprints by refdes / uuid or by region, a net, or every unrouted connection.
    // Other kinds: UNSUPPORTED_QUERY.
    grpc::Status Query(grpc::ServerContext* context, const engine::v2::QueryRequest* request,
                       engine::v2::QueryResponse* response) noexcept override;
    // A full DRC at the head. Known limit (BACKLOG B41): after edits it checks the zone fills from load time
    // (no refill yet, B7), so findings near moved parts can be wrong either way. A DRC that stops part-way
    // (DRC_FAILED) leaves the session usable: it never edits the board. M5-T8b: with an items or region
    // scope, a scoped DRC of those parts (EngineServiceDrc.cpp), whose report lists what it didn't check.
    grpc::Status RunDrc(grpc::ServerContext* context, const engine::v2::RunDrcRequest* request,
                        engine::v2::RunDrcResponse* response) noexcept override;
    // M5-T18 (EngineServiceAnalyze.cpp, AnalyzeMapping): the physics estimates on the board at the head
    // (kernel::Session::Analyze): LOOP_AREA, RETURN_PATH and TOO_THIN, the whole board, a region or the parts
    // and nets named; other kinds UNSUPPORTED_ANALYSIS (UNIMPLEMENTED). Reads only.
    grpc::Status Analyze(grpc::ServerContext* context, const engine::v2::AnalyzeRequest* request,
                         engine::v2::AnalyzeResponse* response) noexcept override;
    // A picture of the board at the head, PNG or SVG (D1-T3; kicad::BoardRenderer).
    grpc::Status Render(grpc::ServerContext* context, const engine::v2::RenderRequest* request,
                        engine::v2::RenderResponse* response) noexcept override;
    // The board at the head as KiCad files (D1-T17d): the format "kicad" only; any other is NOT_IMPLEMENTED
    // (M8c). An answer over the message limit: RESOURCE_EXHAUSTED.
    grpc::Status Export(grpc::ServerContext* context, const engine::v2::ExportRequest* request,
                        engine::v2::ExportResponse* response) noexcept override;
    // A calculator run (SK-T7, CalcMapping.hpp): no session and no board, so it runs on the gRPC thread that
    // received it and never waits for the board thread: it answers while a placement or a route runs. A
    // refusal is UNIMPLEMENTED (NOT_IMPLEMENTED, UNSUPPORTED_CASE) or INVALID_ARGUMENT, its ErrorInfo naming
    // the input; an answer over the message limit, RESOURCE_EXHAUSTED.
    grpc::Status Calculate(grpc::ServerContext* context, const engine::v2::CalculateRequest* request,
                           engine::v2::CalculateResponse* response) noexcept override;
    // M8b-T8 (EngineServiceSchematic.cpp): a schematic transaction, by the worker's planner, drawing and
    // proof; a refusal is a normal answer, as Apply's.
    grpc::Status ApplySchematic(grpc::ServerContext* context,
                                const engine::v2::ApplySchematicRequest* request,
                                engine::v2::ApplySchematicResponse* response) noexcept override;
    // M8b2-T8 (EngineServiceSchematicLayout.cpp): the named sheets of the schematic laid out again at once by
    // the tidy rules (sheets: a sheet's name, "/" the root page; none: every page), one journal entry of its
    // own; the answer is an ApplyResult with one result ("layout"), its note naming the sheets; a refusal
    // (UNKNOWN_SHEET, SHEET_FULL, READ_ONLY_PROJECT, ...) is a normal answer with nothing changed, as
    // Apply's.
    grpc::Status LayoutSchematic(grpc::ServerContext* context,
                                 const engine::v2::LayoutSchematicRequest* request,
                                 engine::v2::LayoutSchematicResponse* response) noexcept override;
    // M8b-T8: KiCad's ERC on the schematic at the head, in the worker.
    grpc::Status RunErc(grpc::ServerContext* context, const engine::v2::RunErcRequest* request,
                        engine::v2::RunErcResponse* response) noexcept override;

    // A placement job (D1-T8): Progress events at least once a second, then one JobDone with the winner's
    // ApplyResult (one journal entry, exactly as `run`'s optimize_placement makes it) or the refusal, and the
    // placement report. A call cancelled during the search commits nothing. More than one candidate, or
    // strategy labels: UNSUPPORTED_FIELD (branches, M6).
    grpc::Status
    OptimizePlacement(grpc::ServerContext* context, const engine::v2::OptimizePlacementRequest* request,
                      grpc::ServerWriter<engine::v2::OptimizePlacementResponse>* writer) noexcept override;

    // A route (D1-T14): Freerouting on the board at the head, its session taken in as ONE journal entry
    // (exactly as `run`'s route makes it). Progress events at least once a second while Freerouting runs,
    // then one JobDone with the ApplyResult (or the refusal) and the route report. A call cancelled before
    // the session is taken in stops Freerouting and changes nothing (JOB_CANCELLED). nets, classes,
    // allowed_layers, or more than one candidate: UNSUPPORTED_FIELD (M7, M6).
    grpc::Status Route(grpc::ServerContext* context, const engine::v2::RouteRequest* request,
                       grpc::ServerWriter<engine::v2::RouteResponse>* writer) noexcept override;

    // Before serving: the flag that asks the server to stop (EngineServer's Serve). A running placement or
    // route job looks at it with its progress and is cancelled when it is set (commits nothing), so a stop
    // never waits for a long job.
    void WatchStop(const std::atomic<bool>& stopRequested) noexcept { m_stopRequested = &stopRequested; }

    // On the board thread, at shutdown: closes the open session, if any (unloads without saving).
    void CloseOnBoardThread() noexcept;

private:
    // Runs `work` on the board thread and returns its status; every failure becomes a status (Zone C).
    grpc::Status OnBoard(grpc::ServerContext& context, const std::function<grpc::Status()>& work) noexcept;
    // Board thread: the problem with `sessionId` (wrong, none open, broken), or nothing if it is usable.
    [[nodiscard]] std::optional<grpc::Status> CheckSession(grpc::ServerContext& context,
                                                           const std::string& sessionId) const;
    // Board thread: CheckSession, then the branch: M3 has one, "main" (empty means main).
    [[nodiscard]] std::optional<grpc::Status> CheckBranch(grpc::ServerContext& context,
                                                          const engine::v2::BranchRef& branch) const;
    // Board thread, a session is open. `withHashes`: also the board's fingerprint and SHA-256 (KiCad writes
    // the board in memory for them).
    [[nodiscard]] engine::v2::SessionInfo MakeSessionInfo(bool withHashes = false);
    // L1-T4: the open board's facts, or why they could not be read (board thread).
    [[nodiscard]] engine::v2::OpenFacts ReadOpenFactsOrWhyNot();
    // Board thread, a session is open: the board's layers at the head (D1-T17d), worked out once per head
    // revision (it walks every item: about 0.3 ms on One-Air-Max).
    [[nodiscard]] const std::vector<kicad::BoardInspector::BoardLayer>& LayersAtHead();
    // Board thread, after each piece of work: a UTC time for each journal entry made since (D1-T17d); none
    // once the session is closed.
    void RecordEntryTimes();
    // Board thread: the metrics at the head, with the DRC counts only if the last RunDrc checked the head.
    [[nodiscard]] engine::v2::DesignMetrics MakeMetrics() const;
    // Board thread: `metrics.board_area_mm2` from the model's outline at the head (D1-T17d), if it has one,
    // and `metrics.pours`, the pours' age at the head (M5-T9); for every DesignMetrics the service sends
    // (kicad::BoardMetrics holds neither).
    void FillHeadMetrics(engine::v2::DesignMetrics& metrics) const;
    [[nodiscard]] std::string NewSessionId(); // board thread
    // Board thread, RunDrc (EngineServiceDrc.cpp): a full DRC into `response`, its counts kept for the
    // metrics; or why not (DRC_FAILED, RULES_DISABLED).
    [[nodiscard]] grpc::Status RunFullDrcOnBoard(grpc::ServerContext& context,
                                                 const engine::v2::RunDrcRequest& request,
                                                 engine::v2::RunDrcResponse& response);
    // Board thread, RunDrc (M5-T8b): a scoped DRC of `scope` into `response`; or why not (UNSUPPORTED_SCOPE,
    // UNKNOWN_REF, EMPTY_SCOPE, DRC_FAILED). It never sets the metrics' DRC counts: only a full DRC does.
    [[nodiscard]] grpc::Status RunScopedDrcOnBoard(grpc::ServerContext& context,
                                                   const kernel::DrcScope& scope,
                                                   const engine::v2::RunDrcRequest& request,
                                                   engine::v2::RunDrcResponse& response);

    // --- M8b-T8: schematic sessions (EngineServiceSchematic.cpp); all on the board thread but the first ---
    // OpenSession for new_schematic or schematic_project_path: the request checked, then the worker started.
    [[nodiscard]] grpc::Status OpenSchematic(grpc::ServerContext& context,
                                             const engine::v2::OpenSessionRequest& request,
                                             engine::v2::OpenSessionResponse& response);
    // Whether `sessionId` is the open schematic session's.
    [[nodiscard]] bool IsSchematicSession(const std::string& sessionId) const noexcept;
    // The problem with `sessionId` for a schematic RPC (a board session: WRONG_SESSION_KIND; none:
    // UNKNOWN_SESSION), or nothing.
    [[nodiscard]] std::optional<grpc::Status>
    CheckSchematicSession(grpc::ServerContext& context, const engine::v2::BranchRef& branch) const;
    // One call to the worker: its result's JSON text, or the call's status (the worker's refusal, or its
    // end).
    [[nodiscard]] std::variant<std::string, grpc::Status>
    CallWorker(grpc::ServerContext& context, std::string_view method, std::string_view paramsJson,
               std::int32_t timeLimitMs = kernel::SchematicWorker::k_defaultTimeLimitMs);
    [[nodiscard]] engine::v2::SessionInfo MakeSchematicSessionInfo() const;
    // Runs `map` on a worker's answer; if it throws (an answer the engine can't read), the session is lost
    // (SchematicWorker::MarkLost) and the status is INTERNAL with WORKER_BAD_ANSWER.
    [[nodiscard]] std::optional<grpc::Status> MapAnswer(grpc::ServerContext& context,
                                                        const std::function<void()>& map);
    // The head after an ApplySchematic or Undo, and a commit time for each journal entry it made.
    void RecordSchematicHead(std::uint64_t revision);
    [[nodiscard]] grpc::Status QuerySheetOnBoard(grpc::ServerContext& context,
                                                 const engine::v2::QueryRequest& request,
                                                 engine::v2::QueryResponse& response);
    [[nodiscard]] grpc::Status RenderSheetOnBoard(grpc::ServerContext& context,
                                                  const engine::v2::RenderRequest& request,
                                                  engine::v2::RenderResponse& response);
    [[nodiscard]] grpc::Status ExportSchematicOnBoard(grpc::ServerContext& context,
                                                      const engine::v2::ExportRequest& request,
                                                      engine::v2::ExportResponse& response);
    [[nodiscard]] grpc::Status UndoSchematicOnBoard(grpc::ServerContext& context,
                                                    const engine::v2::UndoRequest& request,
                                                    engine::v2::UndoResponse& response);
    [[nodiscard]] grpc::Status JournalOfSchematicOnBoard(grpc::ServerContext& context,
                                                         engine::v2::GetJournalResponse& response);
    // CloseSession of the schematic session (its expect_revision checked first).
    [[nodiscard]] grpc::Status CloseSchematicOnBoard(grpc::ServerContext& context,
                                                     const engine::v2::CloseSessionRequest& request);
    // A message over the message limit: RESOURCE_EXHAUSTED with `code`, the response cleared.
    [[nodiscard]] std::optional<grpc::Status> CheckSize(grpc::ServerContext& context,
                                                        google::protobuf::Message& response,
                                                        std::string_view code, std::string_view what,
                                                        std::string_view hint) const;

    BoardThread* m_board; // never null
    ServiceOptions m_options;
    std::string m_engineVersion;
    engine::v2::EngineFacts m_engineFacts; // L1-T10: m_options.facts as every SessionInfo carries them
    // Board thread only:
    std::unique_ptr<kernel::Session> m_session;
    std::string m_sessionId;
    bool m_isBroken = false;
    std::optional<std::uint64_t> m_drcRevision; // the revision the last RunDrc checked
    std::int32_t m_drcErrors = 0;               // its counts, as reported (library checks left out, M3-Q14)
    std::int32_t m_drcWarnings = 0;
    // When each journal entry was committed (D1-T17d): UTC ms since 1970, beside the journal, never in it.
    std::vector<std::int64_t> m_entryTimesMs;
    std::optional<std::uint64_t> m_layersRevision; // the head revision m_layers is from (LayersAtHead)
    std::vector<kicad::BoardInspector::BoardLayer> m_layers;
    std::optional<engine::v2::OpenFacts> m_openFacts; // L1-T4: read at open, in every SessionInfo after
    // M8b-T8: the schematic session, if one is open (then m_session is null; m_sessionId is its ID).
    std::unique_ptr<kernel::SchematicWorker> m_schematic;
    std::uint64_t m_schematicRevision =
        0; // its head, from the worker's answers (one journal entry a revision)
    bool m_isSchematicReadOnly = false;
    bool m_isNewSchematic = false;
    std::string m_schematicName; // NewSchematic.name, or "perfboard"
    // When each schematic journal entry was committed (UTC ms since 1970), beside the worker's journal.
    std::vector<std::int64_t> m_schematicEntryTimesMs;
    std::mt19937_64 m_idGenerator; // session IDs (M3-Q12): seeded from std::random_device, never KiCad's KIID
    std::atomic<std::uint64_t> m_jobCount{0};           // job IDs ("placement-1", ...): any thread
    const std::atomic<bool>* m_stopRequested = nullptr; // set before serving, then only read (WatchStop)
};

} // namespace perfboard::api
