// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/ChildProcess.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <fcntl.h>
#include <spawn.h>
#include <sys/wait.h>
#include <system_error>
#include <thread>
#include <unistd.h>

namespace perfboard::kicad {

namespace {

using Clock = std::chrono::steady_clock;

std::string ErrorText(const int errorNumber)
{
    return std::error_code(errorNumber, std::generic_category()).message();
}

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

// Starts the program: standard input from /dev/null, its output into the log, in `workDir`, in its own
// process group (so a stop reaches all it started). Returns its process ID, or 0 with `error` set.
pid_t Spawn(const ChildSpec& spec, std::string& error)
{
    std::vector<std::string> argv = spec.argv;
    std::vector<std::string> env = spec.environment;
    const std::vector<char*> argvPointers = Pointers(argv);
    const std::vector<char*> envPointers = Pointers(env);
    posix_spawn_file_actions_t actions;
    if (const int problem = posix_spawn_file_actions_init(&actions); problem != 0) {
        error = ErrorText(problem);
        return 0;
    }
    posix_spawnattr_t attributes;
    if (const int problem = posix_spawnattr_init(&attributes); problem != 0) {
        posix_spawn_file_actions_destroy(&actions);
        error = ErrorText(problem);
        return 0;
    }
    // Each returns 0 or an error number; a braced list runs them in this order.
    const std::array<int, 6> steps{
        posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0),
        posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, spec.logPath.c_str(),
                                         O_WRONLY | O_CREAT | O_TRUNC, 0644),
        posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO),
        posix_spawn_file_actions_addchdir_np(&actions, spec.workDir.c_str()),
        posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETPGROUP),
        posix_spawnattr_setpgroup(&attributes, 0)};
    const auto* failed = std::ranges::find_if(steps, [](const int step) { return step != 0; });
    pid_t pid = 0;
    const int problem = failed != steps.end() ? *failed
                                              : posix_spawnp(&pid, argvPointers[0], &actions, &attributes,
                                                             argvPointers.data(), envPointers.data());
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attributes);
    if (problem != 0) {
        error = ErrorText(problem);
        return 0;
    }
    return pid;
}

} // namespace

ChildResult RunChild(const ChildSpec& spec)
{
    ChildResult result;
    const Clock::time_point start = Clock::now();
    const auto elapsedMs = [start] {
        return std::chrono::duration<double, std::milli>(Clock::now() - start).count();
    };
    const pid_t pid = Spawn(spec, result.error);
    if (pid == 0) {
        result.durationMs = elapsedMs();
        return result;
    }
    result.isStarted = true;

    int status = 0;
    while (true) {
        const pid_t ended = waitpid(pid, &status, WNOHANG);
        if (ended == pid) {
            break;
        }
        const bool isWaitFailed = ended < 0 && errno != EINTR;
        if (isWaitFailed) {
            result.error = "waiting for it failed: " + ErrorText(errno);
        }
        result.isTimedOut = spec.timeLimitMs > 0 && elapsedMs() > static_cast<double>(spec.timeLimitMs);
        result.isCancelled = spec.cancel != nullptr && spec.cancel->load();
        if (isWaitFailed || result.isTimedOut || result.isCancelled) {
            kill(-pid, SIGKILL); // the whole group
            waitpid(pid, &status, 0);
            result.durationMs = elapsedMs();
            return result; // exitCode stays -1
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    if (WIFEXITED(status)) {
        result.exitCode = WEXITSTATUS(status);
    }
    result.durationMs = elapsedMs();
    return result;
}

} // namespace perfboard::kicad
