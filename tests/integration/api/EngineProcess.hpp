// EngineProcess: starts `perfboard-engine serve` in a temporary folder for the end-to-end tests and talks
// to it over its Unix socket. The test program links no KiCad: only the generated client code.

#pragma once

#include "perfboard/engine/v2/perfboard_engine.grpc.pb.h"

#include <filesystem>
#include <memory>
#include <string>
#include <sys/types.h>
#include <vector>

namespace perfboard::e2e {

// "NAME=value" settings an engine gets on top of the test's own environment (M5-T13: the soak test's
// allocator setting). A type of its own, so it can't be swapped with the extra arguments.
struct ExtraEnvironment
{
    std::vector<std::string> settings;
};

class EngineProcess
{
public:
    // Starts the engine with --board-root `boardRoot`, `extraArgs` after serve's own and `extraEnvironment`
    // on top of the test's, and waits until it accepts calls (up to 60 s). Throws std::runtime_error if it
    // doesn't start.
    explicit EngineProcess(const std::filesystem::path& boardRoot,
                           const std::vector<std::string>& extraArgs = {},
                           const ExtraEnvironment& extraEnvironment = {});
    ~EngineProcess(); // stops it if still running

    EngineProcess(const EngineProcess&) = delete;
    EngineProcess& operator=(const EngineProcess&) = delete;
    EngineProcess(EngineProcess&&) = delete;
    EngineProcess& operator=(EngineProcess&&) = delete;

    [[nodiscard]] engine::v2::EngineService::Stub& Stub() { return *m_stub; }
    [[nodiscard]] std::shared_ptr<grpc::Channel> Channel() const { return m_channel; } // for generic calls
    [[nodiscard]] const std::filesystem::path& GetSocketConst() const noexcept { return m_socket; }
    [[nodiscard]] const std::filesystem::path& GetFolderConst() const noexcept
    {
        return m_folder;
    } // for temp files

    // The engine's process ID (M8b-T8: its schematic worker is a child of it).
    [[nodiscard]] pid_t GetPid() const noexcept { return m_pid; }

    // The engine's resident memory now, in bytes (/proc/<pid>/statm).
    [[nodiscard]] std::int64_t ResidentBytes() const;

    // Closes this object's connection (Stub() and Channel() are gone after it), sends SIGTERM and waits up to
    // 10 s, then SIGKILL; returns the exit code (-1 if it didn't exit normally in time: a hanging shutdown
    // fails the test instead of hanging the test run).
    int Stop();

private:
    std::filesystem::path m_folder;
    std::filesystem::path m_socket;
    pid_t m_pid = -1;
    std::shared_ptr<grpc::Channel> m_channel;
    std::unique_ptr<engine::v2::EngineService::Stub> m_stub;
};

// Paths from the build (CMake): the engine program and the repository.
[[nodiscard]] std::filesystem::path EngineBinary();
[[nodiscard]] std::filesystem::path RepoRoot();

// The corpus boards of `tier` (tests/boards/corpus.txt), absolute paths in list order.
[[nodiscard]] std::vector<std::filesystem::path> CorpusBoards(const std::string& tier);

} // namespace perfboard::e2e
