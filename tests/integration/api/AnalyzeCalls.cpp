#include "AnalyzeCalls.hpp"

#include "perfboard/api/GrpcErrors.hpp"

#include <chrono>
#include <fstream>
#include <google/protobuf/io/coded_stream.h>
#include <google/protobuf/io/zero_copy_stream_impl_lite.h>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <optional>

namespace perfboard::e2e {

namespace {

namespace pb = engine::v2;

void SetCited(const nlohmann::json& in, pb::CitedNumber& out)
{
    out.set_value(in.at("value").get<double>());
    const nlohmann::json& source = in.at("source");
    out.mutable_source()->set_kind(source.at("kind").get<std::string>());
    out.mutable_source()->set_title(source.at("title").get<std::string>());
    out.mutable_source()->set_locator(source.at("locator").get<std::string>());
    out.mutable_source()->set_quote(source.value("quote", std::string()));
}

} // namespace

AnalyzeSession::AnalyzeSession(pb::EngineService::Stub& stub, const std::filesystem::path& board)
    : m_stub(&stub)
{
    pb::OpenSessionRequest request;
    request.set_kicad_project_path(board.string());
    pb::OpenSessionResponse response;
    grpc::ClientContext context;
    const grpc::Status status = stub.OpenSession(&context, request, &response);
    EXPECT_TRUE(status.ok()) << status.error_message() << " " << board;
    m_id = response.session_info().session_id();
}

AnalyzeSession::~AnalyzeSession()
{
    pb::CloseSessionRequest request;
    request.mutable_session_ref()->set_session_id(m_id);
    pb::CloseSessionResponse response;
    grpc::ClientContext context;
    static_cast<void>(m_stub->CloseSession(&context, request, &response));
}

pb::AnalyzeRequest AnalyzeSession::Request(const std::vector<pb::AnalysisKind>& kinds) const
{
    pb::AnalyzeRequest request;
    request.mutable_branch()->set_session_id(m_id);
    for (const pb::AnalysisKind kind : kinds) {
        request.add_kinds(kind);
    }
    request.set_full(true);
    return request;
}

AnalyzeCall AnalyzeSession::Analyze(const pb::AnalyzeRequest& request) const
{
    AnalyzeCall call;
    grpc::ClientContext context;
    pb::AnalyzeResponse response;
    const auto start = std::chrono::steady_clock::now();
    const grpc::Status status = m_stub->Analyze(&context, request, &response);
    call.ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
    call.code = status.error_code();
    if (const std::optional<pb::ErrorInfo> error = api::ErrorInfoOf(context)) {
        call.errorCode = error->code();
        call.hint = error->hint();
    }
    call.result = response.analyze_result();
    return call;
}

std::vector<pb::AnalysisKind> BuiltKinds()
{
    return {pb::ANALYSIS_KIND_RETURN_PATH, pb::ANALYSIS_KIND_LOOP_AREA, pb::ANALYSIS_KIND_TOO_THIN};
}

std::vector<pb::NetCurrent> ReadCurrentsFile(const std::filesystem::path& file)
{
    std::ifstream in(file);
    const nlohmann::json root = nlohmann::json::parse(in);
    std::vector<pb::NetCurrent> currents;
    for (const nlohmann::json& net : root.at("nets")) {
        pb::NetCurrent current;
        current.set_net(net.at("net").get<std::string>());
        SetCited(net.at("current_ma"), *current.mutable_current_ma());
        SetCited(net.at("temperature_rise_c"), *current.mutable_temperature_rise_c());
        currents.push_back(std::move(current));
    }
    return currents;
}

std::string Bytes(const google::protobuf::Message& message)
{
    std::string bytes;
    { // the streams write their last bytes when they close
        google::protobuf::io::StringOutputStream stream(&bytes);
        google::protobuf::io::CodedOutputStream coded(&stream);
        coded.SetSerializationDeterministic(true);
        EXPECT_TRUE(message.SerializeToCodedStream(&coded));
    }
    return bytes;
}

} // namespace perfboard::e2e
