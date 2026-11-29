// perfboard-client: runs a request file against `perfboard-engine serve` over gRPC (M3-T6).
//
//   perfboard-client run <address> <board.kicad_pcb> <requests.jsonl>
//
// Opens a session on the board, then reads the same request lines as `perfboard-engine run`
// (kernel/JsonCodec.hpp): {"apply": Transaction} → Apply, {"undo": {...}} → Undo, {"journal": {}} →
// GetJournal (printed exactly as the engine sends it, so it can be compared with `run`'s journal line),
// {"drc": RunDrcRequest} → RunDrc (M3-T7; prints {"drc": CheckReport}), {"query": QueryRequest} → Query
// (M3-T8; prints {"query": {"summary": ..., "items": <the view>}}), {"render": {"out": <file>, "request":
// RenderRequest}} → Render (D1-T3): writes the picture to <file> (relative to the current folder; the client
// writes it, never the engine) and prints {"render": {"out", "bytes", "summary", "width_px", "height_px",
// "dpi"}}, {"optimize_placement": PlacementJob} → OptimizePlacement (D1-T8): reads the stream and prints
// {"optimize_placement": JobDone, "progress": {"events": N, "max_gap_ms": G}} (G: the longest wait between
// two events, the stream's start included), {"route": RouteJob} → Route (D1-T14): the same, as {"route":
// JobDone, "progress": ...}, with a 30-minute deadline instead of the others' 10.
// {"fingerprint": {}} and {"footprints": {}} have no RPC and are skipped; any other kind is a bad line (the
// journal line carries the fingerprint). Blank lines and lines starting with '#' are skipped. Each apply /
// undo prints one line,
// {"apply": ApplyResult} or {"undo": ApplyResult}, in protobuf's JSON form. The session is closed at the end.
// The session ID is filled into every request; the file's lines don't carry one.
//
// Exit codes: 0 ok, 1 a call failed or the server can't be reached (message on stderr), 2 bad command
// line, 3 a request line was malformed. Links no KiCad.
//
// Over STRUCTURE.md's ~400 lines: one short method per request kind, in the order of the list above; apart,
// they would only be harder to check against it.

#include "perfboard/api/GrpcErrors.hpp"
#include "perfboard/engine/v2/perfboard_engine.grpc.pb.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <format>
#include <fstream>
#include <google/protobuf/util/json_util.h>
#include <grpcpp/grpcpp.h>
#include <memory>
#include <nlohmann/json.hpp>
#include <span>
#include <string>
#include <string_view>
#include <utility>

namespace {

namespace pb = perfboard::engine::v2;

constexpr int k_exitCallFailed = 1;
constexpr int k_exitBadLine = 3;

void PrintLine(const std::string& line)
{
    static_cast<void>(std::fputs((line + "\n").c_str(), stdout));
}

void PrintError(const std::string& message)
{
    static_cast<void>(std::fputs((message + "\n").c_str(), stderr));
}

// gRPC's status code names (grpc::StatusCode values 0..16).
constexpr std::array<std::string_view, 17> k_statusNames{
    "OK",        "CANCELLED",      "UNKNOWN",           "INVALID_ARGUMENT",   "DEADLINE_EXCEEDED",
    "NOT_FOUND", "ALREADY_EXISTS", "PERMISSION_DENIED", "RESOURCE_EXHAUSTED", "FAILED_PRECONDITION",
    "ABORTED",   "OUT_OF_RANGE",   "UNIMPLEMENTED",     "INTERNAL",           "UNAVAILABLE",
    "DATA_LOSS", "UNAUTHENTICATED"};

// The status as text, with the server's ErrorInfo code and hint when it sent one.
std::string Describe(const grpc::Status& status, const grpc::ClientContext& context)
{
    const auto code = static_cast<std::size_t>(status.error_code());
    std::string text = std::format("{}: {}", code < k_statusNames.size() ? k_statusNames.at(code) : "?",
                                   status.error_message());
    if (const auto error = perfboard::api::ErrorInfoOf(context)) {
        text += std::format(" [{}; hint: {}]", error->code(), error->hint());
    }
    return text;
}

// A generous deadline, so a stuck server fails the caller (e.g. smoke) instead of hanging it.
void SetDeadline(grpc::ClientContext& context, const std::chrono::minutes after = std::chrono::minutes(10))
{
    context.set_deadline(std::chrono::system_clock::now() + after);
}

// The request kinds of a request file; only these may appear (a typo is a bad line, not skipped).
bool IsKnownKind(const std::string& kind)
{
    return kind == "apply" || kind == "undo" || kind == "journal" || kind == "drc" || kind == "query" ||
           kind == "render" || kind == "optimize_placement" || kind == "route" || kind == "fingerprint" ||
           kind == "footprints";
}

std::string ToJson(const google::protobuf::Message& message)
{
    std::string json;
    google::protobuf::util::JsonPrintOptions options;
    options.preserve_proto_field_names = true; // snake_case, as in the request files
    static_cast<void>(google::protobuf::util::MessageToJsonString(message, &json, options));
    return json;
}

class Client
{
public:
    Client(const std::shared_ptr<grpc::Channel>& channel, std::string sessionId)
        : m_stub(pb::EngineService::NewStub(channel)), m_sessionId(std::move(sessionId))
    {
    }

    // One request line, already parsed: an object with one request kind. False if it failed (the reason
    // is on stderr).
    bool RunLine(const nlohmann::json& request);

private:
    bool Apply(const std::string& body);
    bool Undo(const std::string& body);
    bool Journal();
    bool Drc(const std::string& body);
    bool Query(const std::string& body);
    bool Render(const nlohmann::json& body);
    bool OptimizePlacement(const std::string& body);
    bool Route(const std::string& body);

    std::unique_ptr<pb::EngineService::Stub> m_stub;
    std::string m_sessionId;
};

bool Client::RunLine(const nlohmann::json& request)
{
    const std::string kind = request.begin().key(); // a copy: key() refers into a temporary iterator
    if (kind == "apply") {
        return Apply(request.begin().value().dump());
    }
    if (kind == "undo") {
        return Undo(request.begin().value().dump());
    }
    if (kind == "journal") {
        return Journal();
    }
    if (kind == "drc") {
        return Drc(request.begin().value().dump());
    }
    if (kind == "query") {
        return Query(request.begin().value().dump());
    }
    if (kind == "render") {
        return Render(request.begin().value());
    }
    if (kind == "optimize_placement") {
        return OptimizePlacement(request.begin().value().dump());
    }
    if (kind == "route") {
        return Route(request.begin().value().dump());
    }
    return true; // fingerprint, footprints: no RPC (skipped)
}

bool Client::Apply(const std::string& body)
{
    pb::ApplyRequest request;
    if (!google::protobuf::util::JsonStringToMessage(body, request.mutable_transaction()).ok()) {
        PrintError("apply: not a valid Transaction: " + body);
        return false;
    }
    request.mutable_transaction()->mutable_branch()->set_session_id(m_sessionId);
    grpc::ClientContext context;
    SetDeadline(context);
    pb::ApplyResponse response;
    const grpc::Status status = m_stub->Apply(&context, request, &response);
    if (!status.ok()) {
        PrintError("apply: " + Describe(status, context));
        return false;
    }
    PrintLine(R"({"apply": )" + ToJson(response.apply_result()) + "}");
    return true;
}

// Reads a job's stream to its end and prints {"<kind>": JobDone, "progress": {"events", "max_gap_ms"}}.
template <typename TResponse>
bool PrintJob(const std::string& kind, grpc::ClientContext& context, grpc::ClientReader<TResponse>& reader)
{
    TResponse event;
    pb::JobDone done;
    std::int64_t events = 0;
    double maxGapMs = 0.0;
    auto last = std::chrono::steady_clock::now();
    while (reader.Read(&event)) {
        const auto now = std::chrono::steady_clock::now();
        maxGapMs = std::max(maxGapMs, std::chrono::duration<double, std::milli>(now - last).count());
        last = now;
        ++events;
        if (event.job_event().has_done()) {
            done = event.job_event().done();
        }
    }
    const grpc::Status status = reader.Finish();
    if (!status.ok()) {
        PrintError(kind + ": " + Describe(status, context));
        return false;
    }
    PrintLine("{\"" + kind + "\": " + ToJson(done) + R"(, "progress": )" +
              nlohmann::json{{"events", events}, {"max_gap_ms", maxGapMs}}.dump() + "}");
    return true;
}

bool Client::OptimizePlacement(const std::string& body)
{
    pb::OptimizePlacementRequest request;
    if (!google::protobuf::util::JsonStringToMessage(body, request.mutable_placement_job()).ok()) {
        PrintError("optimize_placement: not a valid PlacementJob: " + body);
        return false;
    }
    request.mutable_placement_job()->mutable_branch()->set_session_id(m_sessionId);
    grpc::ClientContext context;
    SetDeadline(context);
    const std::unique_ptr<grpc::ClientReader<pb::OptimizePlacementResponse>> reader =
        m_stub->OptimizePlacement(&context, request);
    return PrintJob("optimize_placement", context, *reader);
}

bool Client::Route(const std::string& body)
{
    pb::RouteRequest request;
    if (!google::protobuf::util::JsonStringToMessage(body, request.mutable_route_job()).ok()) {
        PrintError("route: not a valid RouteJob: " + body);
        return false;
    }
    request.mutable_route_job()->mutable_branch()->set_session_id(m_sessionId);
    grpc::ClientContext context;
    SetDeadline(context, std::chrono::minutes(30)); // Freerouting may take minutes on a big board
    const std::unique_ptr<grpc::ClientReader<pb::RouteResponse>> reader = m_stub->Route(&context, request);
    return PrintJob("route", context, *reader);
}

bool Client::Undo(const std::string& body)
{
    pb::UndoRequest request;
    if (!google::protobuf::util::JsonStringToMessage(body, &request).ok()) {
        PrintError("undo: not a valid UndoRequest: " + body);
        return false;
    }
    request.mutable_branch()->set_session_id(m_sessionId);
    grpc::ClientContext context;
    SetDeadline(context);
    pb::UndoResponse response;
    const grpc::Status status = m_stub->Undo(&context, request, &response);
    if (!status.ok()) {
        PrintError("undo: " + Describe(status, context));
        return false;
    }
    PrintLine(R"({"undo": )" + ToJson(response.apply_result()) + "}");
    return true;
}

bool Client::Journal()
{
    pb::GetJournalRequest request;
    request.mutable_session_ref()->set_session_id(m_sessionId);
    grpc::ClientContext context;
    SetDeadline(context);
    pb::GetJournalResponse response;
    const grpc::Status status = m_stub->GetJournal(&context, request, &response);
    if (!status.ok()) {
        PrintError("journal: " + Describe(status, context));
        return false;
    }
    PrintLine(response.journal_blob().journal_json());
    return true;
}

bool Client::Drc(const std::string& body)
{
    pb::RunDrcRequest request;
    if (!google::protobuf::util::JsonStringToMessage(body, &request).ok()) {
        PrintError("drc: not a valid RunDrcRequest: " + body);
        return false;
    }
    request.mutable_branch()->set_session_id(m_sessionId);
    grpc::ClientContext context;
    SetDeadline(context);
    pb::RunDrcResponse response;
    const grpc::Status status = m_stub->RunDrc(&context, request, &response);
    if (!status.ok()) {
        PrintError("drc: " + Describe(status, context));
        return false;
    }
    PrintLine(R"({"drc": )" + ToJson(response.check_report()) + "}");
    return true;
}

bool Client::Query(const std::string& body)
{
    pb::QueryRequest request;
    if (!google::protobuf::util::JsonStringToMessage(body, &request).ok()) {
        PrintError("query: not a valid QueryRequest: " + body);
        return false;
    }
    request.mutable_branch()->set_session_id(m_sessionId);
    grpc::ClientContext context;
    SetDeadline(context);
    pb::QueryResponse response;
    const grpc::Status status = m_stub->Query(&context, request, &response);
    if (!status.ok()) {
        PrintError("query: " + Describe(status, context));
        return false;
    }
    // items_json is already JSON: printed as it came, so the line shows the engine's exact bytes.
    PrintLine(R"({"query": {"summary": )" + nlohmann::json(response.summary()).dump() + R"(, "items": )" +
              response.items_json() + "}}");
    return true;
}

bool Client::Render(const nlohmann::json& body)
{
    if (!body.is_object() || body.size() != 2 || !body.contains("out") || !body["out"].is_string() ||
        body["out"].get<std::string>().empty() || !body.contains("request")) {
        PrintError(R"(render: expected {"out": <file>, "request": RenderRequest}: )" + body.dump());
        return false;
    }
    pb::RenderRequest request;
    if (!google::protobuf::util::JsonStringToMessage(body["request"].dump(), &request).ok()) {
        PrintError("render: not a valid RenderRequest: " + body["request"].dump());
        return false;
    }
    request.mutable_branch()->set_session_id(m_sessionId);
    grpc::ClientContext context;
    SetDeadline(context);
    pb::RenderResponse response;
    const grpc::Status status = m_stub->Render(&context, request, &response);
    if (!status.ok()) {
        PrintError("render: " + Describe(status, context));
        return false;
    }
    const std::string out = body["out"].get<std::string>();
    std::ofstream file(out, std::ios::binary | std::ios::trunc);
    file << response.image();
    file.close(); // a write error can show only at the flush
    if (!file) {
        PrintError("render: can't write " + out);
        return false;
    }
    PrintLine(nlohmann::json{{"render",
                              {{"out", out},
                               {"bytes", response.image().size()},
                               {"summary", response.summary()},
                               {"width_px", response.width_px()},
                               {"height_px", response.height_px()},
                               {"dpi", response.dpi()}}}}
                  .dump());
    return true;
}

// Opens the session; returns its ID, or an empty string (the reason is on stderr).
std::string OpenSession(const std::shared_ptr<grpc::Channel>& channel, const std::filesystem::path& board)
{
    if (!channel->WaitForConnected(std::chrono::system_clock::now() + std::chrono::seconds(30))) {
        PrintError("no engine answers");
        return {};
    }
    const std::unique_ptr<pb::EngineService::Stub> stub = pb::EngineService::NewStub(channel);
    pb::OpenSessionRequest request;
    request.set_kicad_project_path(board.string());
    grpc::ClientContext context;
    SetDeadline(context);
    pb::OpenSessionResponse response;
    const grpc::Status status = stub->OpenSession(&context, request, &response);
    if (!status.ok()) {
        PrintError("open: " + Describe(status, context));
        return {};
    }
    return response.session_info().session_id();
}

void CloseSession(pb::EngineService::Stub& stub, const std::string& sessionId)
{
    pb::CloseSessionRequest request;
    request.mutable_session_ref()->set_session_id(sessionId);
    grpc::ClientContext context;
    SetDeadline(context);
    pb::CloseSessionResponse response;
    const grpc::Status status = stub.CloseSession(&context, request, &response);
    if (!status.ok()) {
        PrintError("close: " + Describe(status, context));
    }
}

struct RunArguments
{
    std::string address;
    std::filesystem::path board;
    std::filesystem::path requests;
};

int Run(const RunArguments& arguments)
{
    std::ifstream in(arguments.requests);
    if (!in) {
        PrintError("can't read " + arguments.requests.string());
        return k_exitCallFailed;
    }
    // No receive limit: the server already caps every message (--max-message-mb), and a journal can be
    // bigger than gRPC's 4 MB default.
    grpc::ChannelArguments channelArguments;
    channelArguments.SetMaxReceiveMessageSize(-1);
    const std::shared_ptr<grpc::Channel> channel =
        grpc::CreateCustomChannel(arguments.address, grpc::InsecureChannelCredentials(), channelArguments);
    const std::string sessionId = OpenSession(channel, arguments.board);
    if (sessionId.empty()) {
        return k_exitCallFailed;
    }
    Client client(channel, sessionId);
    int exitCode = 0;
    std::string line;
    for (int number = 1; std::getline(in, line); ++number) {
        if (line.find_first_not_of(" \t\r") == std::string::npos || line.front() == '#') {
            continue;
        }
        const nlohmann::json parsed = nlohmann::json::parse(line, nullptr, /* allow_exceptions */ false);
        if (!parsed.is_object() || parsed.size() != 1 || !IsKnownKind(parsed.begin().key())) {
            PrintError(
                std::format("line {}: expected one object with one request kind (apply, undo, journal, drc, "
                            "query, render, fingerprint or footprints)",
                            number));
            exitCode = k_exitBadLine;
            continue;
        }
        if (!client.RunLine(parsed) && exitCode == 0) {
            exitCode = k_exitCallFailed;
        }
    }
    CloseSession(*pb::EngineService::NewStub(channel), sessionId);
    return exitCode;
}

} // namespace

int main(int argc, char** argv)
{
    // No exception may leave main (docs/CODING_STANDARD.md §3.3, Zone C).
    try {
        const std::span<char*> args(argv, static_cast<std::size_t>(argc));
        if (args.size() != 5 || std::string_view(args[1]) != "run") {
            PrintError("usage: perfboard-client run <address> <board.kicad_pcb> <requests.jsonl>");
            return 2;
        }
        const int exitCode = Run({args[2], args[3], args[4]});
        static_cast<void>(std::fflush(stdout));
        return exitCode;
    } catch (const std::exception& error) {
        PrintError(std::string("error: ") + error.what());
    } catch (...) {
        PrintError("error: unknown exception");
    }
    return k_exitCallFailed;
}
