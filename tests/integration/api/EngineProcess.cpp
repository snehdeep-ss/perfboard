#include "EngineProcess.hpp"

#include <chrono>
#include <csignal>
#include <cstdint>
#include <fcntl.h>
#include <fstream>
#include <grpcpp/grpcpp.h>
#include <sstream>
#include <stdexcept>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>

namespace perfboard::e2e {

std::filesystem::path EngineBinary()
{
    return PERFBOARD_ENGINE_BIN;
}

std::filesystem::path RepoRoot()
{
    return PERFBOARD_REPO_ROOT;
}

std::vector<std::filesystem::path> CorpusBoards(const std::string& tier)
{
    std::ifstream list(RepoRoot() / "tests/boards/corpus.txt");
    std::vector<std::filesystem::path> boards;
    std::string line;
    while (std::getline(list, line)) {
        std::istringstream fields(line);
        std::string lineTier;
        std::string path;
        if (fields >> lineTier >> path && lineTier == tier) {
            boards.push_back(RepoRoot() / path);
        }
    }
    return boards;
}

namespace {

// Pointers to the texts, then a null: an argv or envp for exec. The texts must outlive the list.
std::vector<char*> NullEnded(std::vector<std::string>& texts)
{
    std::vector<char*> list;
    list.reserve(texts.size() + 1);
    for (std::string& text : texts) {
        list.push_back(text.data());
    }
    list.push_back(nullptr);
    return list;
}

// The extra settings, then the test's own environment (getenv takes the first match, so the extra ones win).
std::vector<char*> ChildEnvironment(std::vector<std::string>& extra)
{
    std::vector<char*> envp = NullEnded(extra);
    envp.pop_back();
    // NOLINTNEXTLINE(cppcoreguidelines-pro-bounds-pointer-arithmetic): environ is POSIX's null-ended C array
    for (char** inherited = environ; *inherited != nullptr; ++inherited) {
        envp.push_back(*inherited);
    }
    envp.push_back(nullptr);
    return envp;
}

} // namespace

EngineProcess::EngineProcess(const std::filesystem::path& boardRoot,
                             const std::vector<std::string>& extraArgs,
                             const ExtraEnvironment& extraEnvironment)
{
    std::string folder = (std::filesystem::temp_directory_path() / "perfboard-e2e-XXXXXX").string();
    if (mkdtemp(folder.data()) == nullptr) {
        throw std::runtime_error("can't make a temporary folder");
    }
    m_folder = folder;
    m_socket = m_folder / "engine.sock";
    const std::string binary = EngineBinary().string();
    const std::string listen = "unix:" + m_socket.string();
    const std::string log = (m_folder / "engine.log").string();

    // Everything the child needs is made before fork(): a child of a process with threads (gRPC's) may only
    // call async-signal-safe functions, so no memory allocation after it.
    std::vector<std::string> args{binary, "serve", "--board-root", boardRoot.string(), "--listen", listen};
    args.insert(args.end(), extraArgs.begin(), extraArgs.end());
    const std::vector<char*> argv = NullEnded(args);
    std::vector<std::string> settings = extraEnvironment.settings;
    const std::vector<char*> envp = ChildEnvironment(settings);

    m_pid = fork();
    if (m_pid < 0) {
        throw std::runtime_error("fork failed");
    }
    if (m_pid == 0) {                             // the child: the engine, its output into the log
        const int out = creat(log.c_str(), 0644); // open(..., O_WRONLY | O_CREAT | O_TRUNC)
        if (out >= 0) {
            dup2(out, STDOUT_FILENO);
            dup2(out, STDERR_FILENO);
        }
        execve(binary.c_str(), argv.data(), envp.data());
        _exit(127);
    }
    // The engine listens within a few hundred ms. gRPC's first try comes before that, and by default it then
    // waits 1 s before the next: retry every 20 to 100 ms instead (SK-T7: each suite started 1 s late).
    grpc::ChannelArguments arguments;
    arguments.SetInt(GRPC_ARG_INITIAL_RECONNECT_BACKOFF_MS, 20);
    arguments.SetInt(GRPC_ARG_MIN_RECONNECT_BACKOFF_MS, 20);
    arguments.SetInt(GRPC_ARG_MAX_RECONNECT_BACKOFF_MS, 100);
    m_channel = grpc::CreateCustomChannel(listen, grpc::InsecureChannelCredentials(), arguments);
    if (!m_channel->WaitForConnected(std::chrono::system_clock::now() + std::chrono::seconds(60))) {
        Stop();
        throw std::runtime_error("the engine did not start; see " + log);
    }
    m_stub = engine::v2::EngineService::NewStub(m_channel);
}

EngineProcess::~EngineProcess()
{
    if (m_pid > 0) {
        static_cast<void>(Stop());
    }
    std::error_code ignored;
    std::filesystem::remove_all(m_folder, ignored);
}

std::int64_t EngineProcess::ResidentBytes() const
{
    std::ifstream statm("/proc/" + std::to_string(m_pid) + "/statm");
    std::int64_t totalPages = 0;
    std::int64_t residentPages = 0;
    statm >> totalPages >> residentPages;
    return residentPages * sysconf(_SC_PAGESIZE);
}

int EngineProcess::Stop()
{
    if (m_pid <= 0) {
        return -1;
    }
    // Our own connection closed first: while a client holds one open, the server's shutdown waits out its
    // deadline (5 s; SK-T7). A call still running keeps its own, as a real client's would.
    m_stub.reset();
    m_channel.reset();
    kill(m_pid, SIGTERM);
    int status = 0;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    pid_t waited = 0;
    while ((waited = waitpid(m_pid, &status, WNOHANG)) == 0) {
        if (std::chrono::steady_clock::now() > deadline) {
            kill(m_pid, SIGKILL);
            waitpid(m_pid, &status, 0);
            m_pid = -1;
            return -1;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    m_pid = -1;
    if (waited < 0) { // waitpid failed: we don't know how it ended
        return -1;
    }
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

} // namespace perfboard::e2e
