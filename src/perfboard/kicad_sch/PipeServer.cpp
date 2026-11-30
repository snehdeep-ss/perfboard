// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad_sch/PipeServer.hpp"

#include "perfboard/core/EngineException.hpp"
#include "perfboard/core/ErrorCode.hpp"
#include "perfboard/kicad_sch/ProjectFolder.hpp"
#include "perfboard/schematic/ErcJson.hpp"
#include "perfboard/schematic/PipeProtocol.hpp"
#include "perfboard/schematic/SchematicJournal.hpp"
#include "perfboard/schematic/SheetView.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <csignal>
#include <exception>
#include <filesystem>
#include <format>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <unistd.h>
#include <utility>
#include <variant>
#include <vector>

namespace perfboard::kicad_sch {

namespace {

namespace code = schematic::pipe_error_code;
using schematic::SchErrorInfo;

constexpr std::size_t k_readChunkBytes = std::size_t{64} * 1024;

// One request line at a time from a file descriptor, never holding more than the longest line allowed.
class LineReader
{
public:
    explicit LineReader(const int fd) : m_fd(fd) {}

    // The next line: true with `line` set; `isTooLong` set instead when the line was longer than
    // k_maxPipeRequestBytes (it was skipped). False at the end of the input.
    bool Next(std::string& line, bool& isTooLong)
    {
        isTooLong = false;
        std::size_t skipped = 0; // bytes thrown away of a line that is too long
        while (true) {
            if (const std::size_t end = m_buffer.find('\n'); end != std::string::npos) {
                line = m_buffer.substr(0, end);
                m_buffer.erase(0, end + 1);
                isTooLong = skipped > 0 || line.size() > schematic::k_maxPipeRequestBytes;
                return true;
            }
            if (m_buffer.size() > schematic::k_maxPipeRequestBytes) {
                skipped += m_buffer.size();
                m_buffer.clear();
            }
            std::array<char, k_readChunkBytes> chunk{};
            const ssize_t count = read(m_fd, chunk.data(), chunk.size());
            if (count > 0) {
                m_buffer.append(chunk.data(), static_cast<std::size_t>(count));
            } else if (count == 0 || errno != EINTR) {
                return false; // the end (an unfinished last line is no request)
            }
        }
    }

private:
    int m_fd;
    std::string m_buffer;
};

// Writes the line and a newline; false if it can't (the engine is gone).
bool WriteLine(const int fd, std::string line)
{
    line += '\n';
    std::size_t written = 0;
    while (written < line.size()) {
        const std::string_view rest = std::string_view(line).substr(written);
        const ssize_t count = write(fd, rest.data(), rest.size());
        if (count < 0 && errno == EINTR) {
            continue;
        }
        if (count <= 0) {
            return false;
        }
        written += static_cast<std::size_t>(count);
    }
    return true;
}

// The root sheet of a project given by its root sheet, its project file or its folder.
std::filesystem::path RootSheetOf(const std::filesystem::path& given)
{
    if (std::filesystem::is_directory(given)) {
        return ProjectRootIn(given);
    }
    if (given.extension() == ".kicad_pro") {
        return std::filesystem::path(given).replace_extension(".kicad_sch");
    }
    return given;
}

// A session's error as the pipe's code: "not_found" as "NOT_FOUND", and the sheet methods' own words.
std::string PipeCode(const std::string_view method, const core::ErrorCode errorCode)
{
    const bool isSheetMethod = method == "sheet" || method == "render";
    if (isSheetMethod && errorCode == core::ErrorCode::k_NotFound) {
        return std::string(code::k_unknownSheet);
    }
    if (method == "render" && errorCode == core::ErrorCode::k_InvalidArgument) {
        return std::string(code::k_badRender);
    }
    std::string text(core::ToString(errorCode));
    std::ranges::transform(text, text.begin(),
                           [](const char c) { return static_cast<char>(std::toupper(c)); });
    return text;
}

std::string HintFor(const std::string_view method)
{
    if (method == "sheet" || method == "render") {
        return R"(name a sheet the project has: its path ("/", "/power/") or its name ("power"))";
    }
    if (method == "open") {
        return "give a KiCad project: its root .kicad_sch, its .kicad_pro or its folder";
    }
    return "nothing was changed: correct the request and send it again";
}

// One request's work on the session; its result's JSON line.
class Server
{
public:
    explicit Server(SessionStamp stamp) : m_stamp(std::move(stamp)) {}

    // The answer line to one request; sets `isDone` after quit. Throws what the session throws.
    std::string Answer(const schematic::PipeRequest& request, bool& isDone)
    {
        if (request.method == "quit") {
            isDone = true;
            return schematic::ToPipeResult(request.id, request.method, "{}");
        }
        if (request.method == "open") {
            return Open(request);
        }
        if (!m_session) {
            return schematic::ToPipeError(request.id, request.method,
                                          SchErrorInfo{std::string(code::k_noProject), "no project is open",
                                                       R"(open one first: {"method": "open", ...})"});
        }
        return schematic::ToPipeResult(request.id, request.method, Result(request));
    }

    [[nodiscard]] bool IsBroken() const noexcept { return m_session && m_session->IsBroken(); }

private:
    std::string Open(const schematic::PipeRequest& request)
    {
        if (m_session) {
            return schematic::ToPipeError(request.id, request.method,
                                          SchErrorInfo{std::string(code::k_projectOpen),
                                                       "a project is open already",
                                                       "a worker holds one project: start another worker"});
        }
        const auto& params = std::get<schematic::OpenParams>(request.params);
        schematic::SchematicJournalHeader header =
            params.isNew ? MakeNewProjectHeader(m_stamp)
                         : MakeOpenedProjectHeader(std::filesystem::absolute(RootSheetOf(params.projectPath)),
                                                   m_stamp);
        m_session = std::make_unique<SchematicSession>(std::move(header));
        return schematic::ToPipeResult(request.id, request.method,
                                       schematic::ToOpenResultJson(m_session->GetHeadRevision(),
                                                                   m_session->IsReadOnly(),
                                                                   m_session->GetRootSheet().string()));
    }

    std::string Result(const schematic::PipeRequest& request)
    {
        SchematicSession& session = *m_session;
        if (const auto* apply = std::get_if<schematic::ApplyParams>(&request.params)) {
            return AnswerRequest(session, request.id, schematic::SchematicRequest(apply->transaction));
        }
        if (const auto* undo = std::get_if<schematic::UndoParams>(&request.params)) {
            return AnswerRequest(session, request.id,
                                 schematic::SchematicRequest(schematic::UndoToRequest{undo->revision}));
        }
        if (const auto* layout = std::get_if<schematic::LayoutParams>(&request.params)) {
            return AnswerRequest(session, request.id,
                                 schematic::SchematicRequest(schematic::LayoutRequest{layout->sheets}));
        }
        if (const auto* sheet = std::get_if<schematic::SheetParams>(&request.params)) {
            return schematic::ToSheetResultJson(session.ViewSheet(sheet->sheet), sheet->maxItems);
        }
        if (const auto* render = std::get_if<schematic::RenderParams>(&request.params)) {
            return schematic::ToRenderResultJson(
                session.PlotSheet(render->sheet, render->isSvg, render->widthPx));
        }
        if (request.method == "erc") {
            return schematic::ToErcJsonLine(session.RunErc());
        }
        if (const auto* save = std::get_if<schematic::SaveCopyParams>(&request.params)) {
            std::vector<std::string> notes;
            std::optional<schematic::SchDowngrade> downgrade;
            const std::map<std::string, std::string> files =
                session.SaveCopyFilesFor(*save, notes, downgrade);
            return schematic::ToSavedFilesJson(files, notes, downgrade);
        }
        // journal (ReadPipeRequest knows no other method)
        return schematic::ToJournalResultJson(schematic::ToJournalText(session.GetJournalConst()),
                                              session.GetJournalConst().GetEntriesConst().size());
    }

    SessionStamp m_stamp;
    std::unique_ptr<SchematicSession> m_session;
};

// A bug's answer to `request`, the last line: the worker ends after it (exit code 1).
int LastAnswer(const int answerFd, const schematic::PipeRequest& request, const std::string& what)
{
    static_cast<void>(
        WriteLine(answerFd, schematic::ToPipeError(request.id, request.method,
                                                   SchErrorInfo{std::string(code::k_internal), what,
                                                                "the worker ends: open the schematic "
                                                                "again in a new one (its journal "
                                                                "replays it)"})));
    return 1;
}

} // namespace

int TakeStdoutForAnswers()
{
    const int answers = dup(STDOUT_FILENO);
    if (answers < 0 || dup2(STDERR_FILENO, STDOUT_FILENO) < 0) {
        throw core::EngineException(core::ErrorCode::k_IoError,
                                    "can't take the standard output for the answers");
    }
    return answers;
}

namespace {

// The answer to one line read; the exit code when the server ends after it.
std::optional<int> AnswerLine(Server& server, const std::string& line, const bool isTooLong,
                              const int answerFd)
{
    if (isTooLong) {
        const SchErrorInfo error{std::string(code::k_requestTooBig),
                                 std::format("a request line is over {} bytes; it was skipped unread",
                                             schematic::k_maxPipeRequestBytes),
                                 "send less in one request"};
        return WriteLine(answerFd, schematic::ToPipeError(std::nullopt, "", error)) ? std::nullopt
                                                                                    : std::optional(0);
    }
    auto read = schematic::ReadPipeRequest(line);
    if (auto* refusal = std::get_if<schematic::PipeRefusal>(&read)) {
        return WriteLine(answerFd, schematic::ToPipeError(refusal->id, refusal->method, refusal->error))
                   ? std::nullopt
                   : std::optional(0);
    }
    const auto& request = std::get<schematic::PipeRequest>(read);
    bool isDone = false;
    std::string answer;
    try {
        answer = server.Answer(request, isDone);
    } catch (const core::EngineException& error) {
        if (error.GetCode() == core::ErrorCode::k_Internal || server.IsBroken()) {
            return LastAnswer(answerFd, request, error.what());
        }
        answer = schematic::ToPipeError(
            request.id, request.method,
            SchErrorInfo{PipeCode(request.method, error.GetCode()), error.what(), HintFor(request.method)});
    } catch (const std::exception& error) {
        return LastAnswer(answerFd, request, error.what());
    }
    if (!WriteLine(answerFd, std::move(answer)) || isDone) {
        return 0;
    }
    return std::nullopt;
}

} // namespace

// NOLINTNEXTLINE(bugprone-easily-swappable-parameters): the input, then the answers, as a pipe runs
int ServePipe(const int inputFd, const int answerFd, const SessionStamp& stamp) noexcept
{
    // A write to an engine that is gone fails with EPIPE (and ends the loop), never with a signal.
    static_cast<void>(std::signal(SIGPIPE, SIG_IGN));
    try {
        Server server(stamp);
        LineReader reader(inputFd);
        std::string line;
        bool isTooLong = false;
        while (reader.Next(line, isTooLong)) {
            const std::optional<int> exitCode = AnswerLine(server, line, isTooLong, answerFd);
            if (exitCode) {
                return *exitCode;
            }
        }
        return 0; // the engine closed our input
    } catch (const std::exception& error) {
        static_cast<void>(WriteLine(
            answerFd, schematic::ToPipeError(std::nullopt, "",
                                             SchErrorInfo{std::string(code::k_internal), error.what(),
                                                          "the worker ends: open the "
                                                          "schematic again in a new one"})));
    } catch (...) {
        static_cast<void>(
            WriteLine(answerFd, schematic::ToPipeError(std::nullopt, "",
                                                       SchErrorInfo{std::string(code::k_internal),
                                                                    "an error that is not a standard "
                                                                    "exception",
                                                                    "the worker ends"})));
    }
    return 1;
}

} // namespace perfboard::kicad_sch
