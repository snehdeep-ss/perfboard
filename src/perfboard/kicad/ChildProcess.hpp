// ChildProcess: runs one external program (Freerouting, D1-T13) and waits for it, with a time limit and a
// cancel flag. The program gets its own process group, so a stop kills everything it started; its standard
// input is /dev/null and its output goes to a log file. No KiCad here; internal to the kicad library (the
// router is its only user).
//
// License: GPL-3.0-or-later (links KiCad).

#pragma once

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace perfboard::kicad {

struct ChildResult
{
    bool isStarted = false;  // false: it could not be started (`error` says why)
    bool isTimedOut = false; // stopped at the time limit
    bool isCancelled = false;
    int exitCode = -1; // when it ended by itself: its exit code (-1 if a signal ended it or waiting failed)
    std::string error; // why it could not be started, or why waiting for it failed
    double durationMs = 0.0; // wall time (timing only)
};

struct ChildSpec
{
    std::vector<std::string> argv; // argv[0] is looked up on the engine's PATH
    // Its whole environment, "NAME=value": nothing of the engine's own is passed on, so nothing in the
    // engine's environment (a _JAVA_OPTIONS, a locale) can change what the program does.
    std::vector<std::string> environment;
    std::filesystem::path workDir;
    std::filesystem::path logPath;             // its standard output and error
    std::int32_t timeLimitMs = 0;              // 0: none
    const std::atomic<bool>* cancel = nullptr; // set to stop it; may be null
};

// Starts the program and waits for it (polling every 20 ms). Never throws for the program's own failure:
// the result says what happened.
[[nodiscard]] ChildResult RunChild(const ChildSpec& spec);

} // namespace perfboard::kicad
