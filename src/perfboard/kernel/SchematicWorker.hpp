// SchematicWorker: the engine's side of one schematic session (M8b-T8, ADR-0030 points 1 and 2; the rules:
// "M8b-T8: the API rules" in docs/plan/milestones/M8b-schematic-engine.md). It starts `perfboard-schematic
// serve-pipe` (a WorkerProcess: one worker per session, ADR-0004) and makes each call one request line and
// one answer line of the worker's pipe protocol (src/perfboard/kicad_sch/README.md, "The pipe protocol"):
//
//   out:  {"id": n, "method": "<method>", "params": {...}}
//   back: {"id": n, "method": "<method>", "ok": true, "result": {...}}
//      or {"id": n, "method": "<method>", "ok": false, "error": {"code", "message", "hint"}}
//
// The params and the result are JSON texts in the worker's own forms; the API maps them to the proto and
// back (api/SchematicMapping.hpp). Every failure becomes a CallResult with an ErrorInfo, never an exception:
// - REQUEST_TOO_BIG: the request line is longer than k_maxRequestBytes (nothing was sent);
// - REQUEST_NOT_ONE_LINE: the params hold a raw line end, which would split the line (nothing was sent);
// - WORKER_DIED: the worker ended (crashed, killed, or ended itself after an INTERNAL answer), now or before;
// - WORKER_TIMEOUT: no answer within the call's time limit (the worker was stopped);
// - WORKER_BAD_ANSWER: an answer that is not the protocol's, or for another request (the worker was
//   stopped).
// After any of the last three the session is over: every later call answers WORKER_DIED (k_workerLostHint:
// the journal lives in the worker, so in M8b-1 nothing replays the work; the caller sends it again).
//
// No KiCad here (perfboard_kernel); not thread-safe (the engine's board thread calls it).

#pragma once

#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/kernel/WorkerProcess.hpp"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <string_view>
#include <sys/types.h>

namespace perfboard::kernel {

namespace error_code {
inline constexpr std::string_view k_workerDied = "WORKER_DIED";
inline constexpr std::string_view k_workerTimeout = "WORKER_TIMEOUT";
inline constexpr std::string_view k_workerBadAnswer = "WORKER_BAD_ANSWER";
inline constexpr std::string_view k_requestTooBig = "REQUEST_TOO_BIG";
inline constexpr std::string_view k_requestNotOneLine =
    "REQUEST_NOT_ONE_LINE"; // params holding a raw line end
} // namespace error_code

// The hint of every call after the worker is lost (the reviewer's wording, M8b-T8).
inline constexpr std::string_view k_workerLostHint =
    "the session is gone with its worker; open a new session and send your transactions again (the journal "
    "is "
    "not kept outside the worker in M8b-1)";

// One call's outcome: the result's JSON text, or why there is none (the worker's own refusal, or one of the
// codes above).
struct WorkerCallResult
{
    std::optional<std::string> resultJson; // set: the call succeeded
    ErrorInfo error;                       // when resultJson is empty

    [[nodiscard]] bool IsOk() const noexcept { return resultJson.has_value(); }
    // Whether the failure is the worker's end, not the request's own refusal.
    [[nodiscard]] bool IsWorkerLost() const noexcept;
};

class SchematicWorker
{
public:
    static constexpr std::size_t k_maxRequestBytes = std::size_t{8} << 20U;  // the M8b-T8 rule 5
    static constexpr std::size_t k_maxAnswerBytes = std::size_t{256} << 20U; // a picture or files, as Base64
    static constexpr std::int32_t k_defaultTimeLimitMs = 60'000;             // the M8b-T8 rule 5
    static constexpr std::int32_t k_replayTimeLimitMs = 300'000;             // an undo replays the journal

    // Starts `program serve-pipe`. Throws core::EngineException as WorkerProcess does (k_NotFound: no such
    // program; k_IoError: it can't be started).
    explicit SchematicWorker(const std::filesystem::path& program);
    ~SchematicWorker(); // Stop()

    SchematicWorker(const SchematicWorker&) = delete;
    SchematicWorker& operator=(const SchematicWorker&) = delete;
    SchematicWorker(SchematicWorker&&) = delete;
    SchematicWorker& operator=(SchematicWorker&&) = delete;

    // One request: `method` with `paramsJson` (a JSON object's text), answered within `timeLimitMs`.
    [[nodiscard]] WorkerCallResult Call(std::string_view method, std::string_view paramsJson,
                                        std::int32_t timeLimitMs = k_defaultTimeLimitMs);

    // Whether the worker still serves (false once it ended, was stopped or a call lost it).
    [[nodiscard]] bool IsAlive() noexcept;
    // The worker's process ID (for tests that kill it on purpose).
    [[nodiscard]] pid_t GetPid() const noexcept { return m_process.GetPid(); }

    // Marks the worker lost for `reason` (the engine could not read its answer) and kills it: every later
    // call answers WORKER_DIED.
    void MarkLost(std::string reason) noexcept;

    // Asks the worker to quit and waits for it (then kills it, after WorkerProcess::k_stopGraceMs).
    void Stop() noexcept;

private:
    [[nodiscard]] WorkerCallResult Lost(std::string_view code, std::string message, std::string_view hint);

    WorkerProcess m_process;
    std::uint64_t m_nextId = 1;
    std::string m_lostReason; // set once the worker is lost: every later call says it
};

} // namespace perfboard::kernel
