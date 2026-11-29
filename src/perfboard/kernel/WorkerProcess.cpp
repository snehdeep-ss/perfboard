#include "perfboard/kernel/WorkerProcess.hpp"

#include "perfboard/core/EngineException.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <fcntl.h>
#include <format>
#include <limits>
#include <optional>
#include <poll.h>
#include <pthread.h>
#include <spawn.h>
#include <sys/wait.h>
#include <system_error>
#include <thread>
#include <unistd.h>
#include <utility>

namespace perfboard::kernel {

namespace {

using Clock = std::chrono::steady_clock;

constexpr std::size_t k_readChunkBytes = std::size_t{64} * 1024;
constexpr std::chrono::milliseconds k_reapStep{10};

std::string ErrorText(const int errorNumber)
{
    return std::error_code(errorNumber, std::generic_category()).message();
}

// The time left until `deadline`, in whole ms for poll() (0 once it has passed).
int MsLeft(const Clock::time_point deadline)
{
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
    return static_cast<int>(std::clamp<std::int64_t>(left, 0, std::numeric_limits<int>::max()));
}

// SIGPIPE blocked on this thread while it lives; one that a write to a closed pipe raised meanwhile is taken
// away before the old mask comes back, so it never reaches the engine.
class SigpipeBlock
{
public:
    SigpipeBlock()
    {
        sigemptyset(&m_pipe);
        sigaddset(&m_pipe, SIGPIPE);
        pthread_sigmask(SIG_BLOCK, &m_pipe, &m_old);
    }
    ~SigpipeBlock()
    {
        if (m_hasBrokenPipe) {
            const timespec none{};
            static_cast<void>(sigtimedwait(&m_pipe, nullptr, &none));
        }
        pthread_sigmask(SIG_SETMASK, &m_old, nullptr);
    }
    SigpipeBlock(const SigpipeBlock&) = delete;
    SigpipeBlock& operator=(const SigpipeBlock&) = delete;
    SigpipeBlock(SigpipeBlock&&) = delete;
    SigpipeBlock& operator=(SigpipeBlock&&) = delete;

    void NoteBrokenPipe() noexcept { m_hasBrokenPipe = true; }

private:
    sigset_t m_pipe{};
    sigset_t m_old{};
    bool m_hasBrokenPipe = false;
};

// posix_spawn takes NULL-terminated arrays of char*; the strings outlive the call.
std::vector<char*> Pointers(std::vector<std::string>& strings)
{
    std::vector<char*> pointers;
    pointers.reserve(strings.size() + 1);
    for (std::string& text : strings) {
        pointers.push_back(text.data());
    }
    pointers.push_back(nullptr);
    return pointers;
}

// Only the engine's end of a pipe: each end is its own open file, so the worker's end stays blocking.
void SetNonBlocking(const int fd) noexcept
{
    // NOLINTNEXTLINE(cppcoreguidelines-pro-type-vararg): POSIX fcntl takes its argument as a vararg
    static_cast<void>(fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK));
}

void CloseFd(int& fd) noexcept
{
    if (fd >= 0) {
        static_cast<void>(close(fd));
        fd = -1;
    }
}

} // namespace

WorkerProcess::WorkerProcess(std::vector<std::string> argv)
{
    if (argv.empty() || access(argv.front().c_str(), X_OK) != 0) {
        throw core::EngineException(core::ErrorCode::k_NotFound,
                                    "no program that may be run at " + (argv.empty() ? "" : argv.front()));
    }
    std::array<int, 2> toWorker{-1, -1};
    std::array<int, 2> fromWorker{-1, -1};
    if (pipe2(toWorker.data(), O_CLOEXEC) != 0 || pipe2(fromWorker.data(), O_CLOEXEC) != 0) {
        const int problem = errno;
        CloseFd(toWorker[0]);
        CloseFd(toWorker[1]);
        throw core::EngineException(core::ErrorCode::k_IoError, "can't make a pipe: " + ErrorText(problem));
    }
    posix_spawn_file_actions_t actions;
    posix_spawnattr_t attributes;
    posix_spawn_file_actions_init(&actions);
    posix_spawnattr_init(&attributes);
    // dup2 onto another number clears close-on-exec there, so the worker keeps exactly these two.
    const std::array<int, 4> steps{posix_spawn_file_actions_adddup2(&actions, toWorker[0], STDIN_FILENO),
                                   posix_spawn_file_actions_adddup2(&actions, fromWorker[1], STDOUT_FILENO),
                                   posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP),
                                   posix_spawnattr_setpgroup(&attributes, 0)};
    const auto* failed = std::ranges::find_if(steps, [](const int step) { return step != 0; });
    const std::vector<char*> argvPointers = Pointers(argv);
    const int problem = failed != steps.end() ? *failed
                                              : posix_spawn(&m_pid, argvPointers[0], &actions, &attributes,
                                                            argvPointers.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attributes);
    CloseFd(toWorker[0]);
    CloseFd(fromWorker[1]);
    if (problem != 0) {
        CloseFd(toWorker[1]);
        CloseFd(fromWorker[0]);
        m_pid = -1;
        throw core::EngineException(core::ErrorCode::k_IoError,
                                    "can't start " + argv.front() + ": " + ErrorText(problem));
    }
    m_toWorker = toWorker[1];
    m_fromWorker = fromWorker[0];
    // Never blocked by a worker that stops reading or writing: every wait is a poll with the time left.
    SetNonBlocking(m_toWorker);
    SetNonBlocking(m_fromWorker);
}

WorkerProcess::~WorkerProcess()
{
    Stop("", k_stopGraceMs);
}

// NOLINTBEGIN(bugprone-easily-swappable-parameters): a time and a size, named by their units
std::variant<std::string, WorkerFailure> WorkerProcess::Exchange(const std::string_view line,
                                                                 const std::int32_t timeLimitMs,
                                                                 const std::size_t maxAnswerBytes)
// NOLINTEND(bugprone-easily-swappable-parameters)
{
    if (!IsRunning()) {
        return Died("before the request");
    }
    const Deadline deadline{Clock::now() + std::chrono::milliseconds(timeLimitMs), timeLimitMs};
    std::string out(line);
    out += '\n';
    if (std::optional<WorkerFailure> failure = Send(out, deadline)) {
        return *std::move(failure);
    }
    return Receive(deadline, maxAnswerBytes);
}

WorkerFailure WorkerProcess::TimedOut(const Deadline& deadline, const std::string_view stage)
{
    Kill();
    return WorkerFailure{
        WorkerFailure::Kind::k_TimedOut,
        std::format("no answer within {} ms ({}); the worker was stopped", deadline.limitMs, stage)};
}

std::optional<WorkerFailure> WorkerProcess::Send(const std::string_view out, const Deadline& deadline)
{
    SigpipeBlock block;
    std::size_t written = 0;
    while (written < out.size()) {
        const std::string_view rest = out.substr(written);
        const ssize_t count = write(m_toWorker, rest.data(), rest.size());
        if (count > 0) {
            written += static_cast<std::size_t>(count);
            continue;
        }
        if (count < 0 && errno == EPIPE) {
            block.NoteBrokenPipe();
            WaitForEnd(k_stopGraceMs);
            return Died("while the request was sent");
        }
        if (count < 0 && errno != EAGAIN && errno != EINTR) {
            Kill();
            return WorkerFailure{WorkerFailure::Kind::k_Died,
                                 "can't write to the worker: " + ErrorText(errno)};
        }
        pollfd room{m_toWorker, POLLOUT, 0};
        if (poll(&room, 1, MsLeft(deadline.at)) == 0) {
            return TimedOut(deadline, "it did not take the request");
        }
    }
    return std::nullopt;
}

std::variant<std::string, WorkerFailure> WorkerProcess::Receive(const Deadline& deadline,
                                                                const std::size_t maxAnswerBytes)
{
    while (true) {
        if (const std::size_t end = m_buffer.find('\n'); end != std::string::npos) {
            std::string answer = m_buffer.substr(0, end);
            m_buffer.erase(0, end + 1);
            return answer;
        }
        if (m_buffer.size() > maxAnswerBytes) {
            Kill();
            return WorkerFailure{
                WorkerFailure::Kind::k_TooBig,
                std::format("the answer passed {} bytes with no end of line; the worker was stopped",
                            maxAnswerBytes)};
        }
        pollfd ready{m_fromWorker, POLLIN, 0};
        const int polled = poll(&ready, 1, MsLeft(deadline.at));
        if (polled == 0) {
            return TimedOut(deadline, "it did not answer");
        }
        if (polled < 0 && errno != EINTR) {
            Kill();
            return WorkerFailure{WorkerFailure::Kind::k_Died,
                                 "can't wait for the worker: " + ErrorText(errno)};
        }
        std::array<char, k_readChunkBytes> chunk{};
        // Never more than one byte past the limit: enough to know the answer is too big.
        const std::size_t room = std::min(chunk.size(), maxAnswerBytes + 1 - m_buffer.size());
        const ssize_t count = read(m_fromWorker, chunk.data(), room);
        if (count > 0) {
            m_buffer.append(chunk.data(), static_cast<std::size_t>(count));
        } else if (count == 0) {
            WaitForEnd(k_stopGraceMs);
            return Died("while it answered");
        } else if (errno != EAGAIN && errno != EINTR) {
            Kill();
            return WorkerFailure{WorkerFailure::Kind::k_Died,
                                 "can't read the worker's answer: " + ErrorText(errno)};
        }
    }
}

void WorkerProcess::Stop(const std::string_view lastLine, const std::int32_t graceMs) noexcept
{
    if (m_pid < 0 || m_hasEnded) {
        ClosePipes();
        return;
    }
    if (!lastLine.empty() && m_toWorker >= 0) {
        SigpipeBlock block;
        std::string out(lastLine);
        out += '\n';
        if (write(m_toWorker, out.data(), out.size()) < 0 && errno == EPIPE) {
            block.NoteBrokenPipe();
        }
    }
    CloseFd(m_toWorker); // its input ends: a worker that reads it ends too
    WaitForEnd(graceMs);
}

bool WorkerProcess::IsRunning() noexcept
{
    if (m_pid < 0 || m_hasEnded) {
        return false;
    }
    int status = 0;
    if (waitpid(m_pid, &status, WNOHANG) == m_pid) {
        m_hasEnded = true;
        m_endStatus = status;
        ClosePipes();
        return false;
    }
    return true;
}

std::string WorkerProcess::DescribeEnd() const
{
    if (!m_hasEnded) {
        return "it is running";
    }
    if (WIFEXITED(m_endStatus)) {
        return std::format("it exited with code {}", WEXITSTATUS(m_endStatus));
    }
    if (WIFSIGNALED(m_endStatus)) {
        return std::format("a signal ended it ({})", WTERMSIG(m_endStatus));
    }
    return "it ended";
}

void WorkerProcess::Kill() noexcept
{
    if (m_pid > 0 && !m_hasEnded) {
        static_cast<void>(kill(-m_pid, SIGKILL)); // the whole group
        int status = 0;
        if (waitpid(m_pid, &status, 0) == m_pid) {
            m_endStatus = status;
        }
        m_hasEnded = true;
    }
    ClosePipes();
}

void WorkerProcess::WaitForEnd(const std::int32_t graceMs) noexcept
{
    const Clock::time_point deadline = Clock::now() + std::chrono::milliseconds(graceMs);
    while (IsRunning()) {
        if (Clock::now() >= deadline) {
            Kill();
            return;
        }
        std::this_thread::sleep_for(k_reapStep);
    }
    ClosePipes();
}

void WorkerProcess::ClosePipes() noexcept
{
    CloseFd(m_toWorker);
    CloseFd(m_fromWorker);
}

WorkerFailure WorkerProcess::Died(const std::string_view when)
{
    static_cast<void>(IsRunning()); // reaps it if it ended
    return WorkerFailure{WorkerFailure::Kind::k_Died,
                         std::format("the worker ended {}: {}", when, DescribeEnd())};
}

} // namespace perfboard::kernel
