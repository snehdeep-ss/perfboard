// The schematic worker's protocol, engine side (see the header). nlohmann/json stays in this file.

#include "perfboard/kernel/SchematicWorker.hpp"

#include <format>
#include <nlohmann/json.hpp>
#include <utility>
#include <variant>
#include <vector>

namespace perfboard::kernel {

namespace {

using Json = nlohmann::json;

constexpr std::string_view k_lostHint = k_workerLostHint;

// The worker's own code for a bug: after such an answer it ends itself.
constexpr std::string_view k_internalCode = "INTERNAL";

ErrorInfo MakeError(const std::string_view code, std::string message, const std::string_view hint)
{
    return ErrorInfo{std::string(code), std::move(message), {}, std::string(hint)};
}

std::string TextOf(const Json& object, const char* key)
{
    const auto found = object.find(key);
    return found != object.end() && found->is_string() ? found->get<std::string>() : std::string();
}

} // namespace

bool WorkerCallResult::IsWorkerLost() const noexcept
{
    return !IsOk() && (error.code == error_code::k_workerDied || error.code == error_code::k_workerTimeout ||
                       error.code == error_code::k_workerBadAnswer);
}

SchematicWorker::SchematicWorker(const std::filesystem::path& program)
    : m_process(std::vector<std::string>{program.string(), "serve-pipe"})
{
}

SchematicWorker::~SchematicWorker()
{
    Stop();
}

WorkerCallResult SchematicWorker::Call(const std::string_view method, const std::string_view paramsJson,
                                       const std::int32_t timeLimitMs)
{
    if (!m_lostReason.empty()) {
        return WorkerCallResult{std::nullopt, MakeError(error_code::k_workerDied, m_lostReason, k_lostHint)};
    }
    const std::uint64_t id = m_nextId++;
    const std::string line = std::format(R"({{"id":{},"method":{},"params":{}}})", id, Json(method).dump(),
                                         paramsJson.empty() ? std::string_view("{}") : paramsJson);
    if (line.find_first_of("\r\n") != std::string::npos) {
        return WorkerCallResult{
            std::nullopt, MakeError(error_code::k_requestNotOneLine, "the request holds a raw line end",
                                    "write the params as one JSON line: a line end inside a text is \\n")};
    }
    if (line.size() > k_maxRequestBytes) {
        return WorkerCallResult{std::nullopt,
                                MakeError(error_code::k_requestTooBig,
                                          std::format("the request is {} bytes; the worker takes at most {}",
                                                      line.size(), k_maxRequestBytes),
                                          "send less in one call: fewer ops, or shorter symbol texts")};
    }
    auto exchanged = m_process.Exchange(line, timeLimitMs, k_maxAnswerBytes);
    if (const auto* failure = std::get_if<WorkerFailure>(&exchanged)) {
        const bool isTimeout = failure->kind == WorkerFailure::Kind::k_TimedOut;
        return Lost(isTimeout ? error_code::k_workerTimeout : error_code::k_workerDied,
                    std::format("the schematic worker: {}", failure->detail), k_lostHint);
    }
    Json answer;
    try {
        answer = Json::parse(std::get<std::string>(exchanged));
    } catch (const Json::exception& error) {
        m_process.Stop("", 0);
        return Lost(error_code::k_workerBadAnswer,
                    std::format("the schematic worker's answer is not JSON: {}", error.what()), k_lostHint);
    }
    const auto ok = answer.find("ok");
    if (!answer.is_object() || answer.value("id", Json()) != Json(id) || ok == answer.end() ||
        !ok->is_boolean()) {
        m_process.Stop("", 0);
        return Lost(error_code::k_workerBadAnswer,
                    std::format("the schematic worker's answer is not the one to request {}", id),
                    k_lostHint);
    }
    if (ok->get<bool>()) {
        const auto result = answer.find("result");
        return WorkerCallResult{result == answer.end()
                                    ? std::string("{}")
                                    : result->dump(-1, ' ', false, Json::error_handler_t::replace),
                                {}};
    }
    const Json error = answer.value("error", Json::object());
    WorkerCallResult refused{
        std::nullopt, MakeError(TextOf(error, "code"), TextOf(error, "message"), TextOf(error, "hint"))};
    if (refused.error.code == k_internalCode) { // the worker ends itself after it: wait for that
        m_process.Stop("", WorkerProcess::k_stopGraceMs);
        m_lostReason = "the schematic worker ended after an internal error: " + refused.error.message;
    }
    return refused;
}

bool SchematicWorker::IsAlive() noexcept
{
    return m_lostReason.empty() && m_process.IsRunning();
}

void SchematicWorker::MarkLost(std::string reason) noexcept
{
    m_process.Stop("", 0);
    m_lostReason = std::move(reason);
}

void SchematicWorker::Stop() noexcept
{
    try {
        const std::string quit = std::format(R"({{"id":{},"method":"quit","params":{{}}}})", m_nextId++);
        m_process.Stop(quit, WorkerProcess::k_stopGraceMs);
    } catch (...) { // std::format may throw (memory): stop it anyway, with no last line
        m_process.Stop("", WorkerProcess::k_stopGraceMs);
    }
    if (m_lostReason.empty()) {
        m_lostReason = "the schematic worker was stopped";
    }
}

WorkerCallResult SchematicWorker::Lost(const std::string_view code, std::string message,
                                       const std::string_view hint)
{
    m_lostReason = message;
    return WorkerCallResult{std::nullopt, MakeError(code, std::move(message), hint)};
}

} // namespace perfboard::kernel
