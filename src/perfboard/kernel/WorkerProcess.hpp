// WorkerProcess: a long-lived child program the engine talks to over two pipes, one line out and one line
// back at a time (M8b-T8, ADR-0030 point 1: the schematic worker). Freerouting's child runs to its end
// (kicad/ChildProcess.hpp); this one stays up between requests.
//
// - Started with posix_spawn: its standard input and output are pipes to the engine; its standard error is
//   the engine's own (the engine's log); its environment is the engine's; it runs in its own process group,
//   so a terminal's Ctrl-C reaches only the engine, which stops it.
// - Exchange: one request line out, one answer line back, within a time limit. A worker that does not answer
//   in time, or whose answer grows past the limit with no end of line, is killed (its state is not known),
//   and from then on every Exchange fails at once.
// - A worker that ends (it crashed, or someone killed it) is seen as the end of its output, or as a broken
//   pipe when the engine writes; the engine never gets SIGPIPE for it (blocked on the calling thread while it
//   writes).
// - If the engine itself dies, the worker reads the end of its input and ends.
//
// Not thread-safe: one caller at a time (the engine's board thread). No KiCad here.

#pragma once

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <sys/types.h>
#include <variant>
#include <vector>

namespace perfboard::kernel {

// Why an exchange gave no answer line.
struct WorkerFailure
{
    enum class Kind : std::uint8_t {
        k_Died,     // the worker ended before or while it answered (DescribeEnd says how)
        k_TimedOut, // no answer within the time limit: the worker was killed
        k_TooBig,   // the answer grew past its limit with no end of line: the worker was killed
    };
    Kind kind = Kind::k_Died;
    std::string detail; // plain words: what happened
};

class WorkerProcess
{
public:
    // Starts argv[0] (a path to a program, not looked up on PATH) with argv. Throws core::EngineException:
    // k_NotFound if there is no program file there that may be run, k_IoError if it can't be started.
    explicit WorkerProcess(std::vector<std::string> argv);
    ~WorkerProcess(); // Stop("", k_stopGraceMs)

    WorkerProcess(const WorkerProcess&) = delete;
    WorkerProcess& operator=(const WorkerProcess&) = delete;
    WorkerProcess(WorkerProcess&&) = delete;
    WorkerProcess& operator=(WorkerProcess&&) = delete;

    static constexpr std::int32_t k_stopGraceMs = 5'000;

    // Writes `line` and a newline (the line must hold no newline), then waits for one line back (returned
    // without its newline) within `timeLimitMs` for the two together. Never throws for the worker's own
    // failure: the result says what happened.
    [[nodiscard]] std::variant<std::string, WorkerFailure>
    Exchange(std::string_view line, std::int32_t timeLimitMs, std::size_t maxAnswerBytes);

    // Writes `lastLine` and a newline if it is not empty (without waiting for room in the pipe), closes the
    // worker's input, waits up to `graceMs` for it to end, then kills its process group. Does nothing once
    // it has ended.
    void Stop(std::string_view lastLine, std::int32_t graceMs) noexcept;

    // Whether it still runs (an ended worker is reaped here).
    [[nodiscard]] bool IsRunning() noexcept;
    [[nodiscard]] pid_t GetPid() const noexcept { return m_pid; }
    // How it ended, in words ("it exited with code 1", "a signal ended it (9)"); "it is running" before.
    [[nodiscard]] std::string DescribeEnd() const;

private:
    // When an exchange must be done, and its limit in words.
    struct Deadline
    {
        std::chrono::steady_clock::time_point at;
        std::int32_t limitMs = 0;
    };

    // Writes `out` whole by the deadline; the failure, if any.
    [[nodiscard]] std::optional<WorkerFailure> Send(std::string_view out, const Deadline& deadline);
    // Reads one line by the deadline.
    [[nodiscard]] std::variant<std::string, WorkerFailure> Receive(const Deadline& deadline,
                                                                   std::size_t maxAnswerBytes);
    // Kills the worker: it did not answer in time.
    [[nodiscard]] WorkerFailure TimedOut(const Deadline& deadline, std::string_view stage);
    // Kills the process group, waits for the worker and closes the pipes.
    void Kill() noexcept;
    // Waits up to `graceMs` for the worker to end by itself, then kills it; closes the pipes.
    void WaitForEnd(std::int32_t graceMs) noexcept;
    void ClosePipes() noexcept;
    [[nodiscard]] WorkerFailure Died(std::string_view when);

    pid_t m_pid = -1;
    int m_toWorker = -1;   // its standard input (ours to write)
    int m_fromWorker = -1; // its standard output (ours to read)
    bool m_hasEnded = false;
    int m_endStatus = 0;  // waitpid's status once it ended
    std::string m_buffer; // bytes read past the last answer line
};

} // namespace perfboard::kernel
