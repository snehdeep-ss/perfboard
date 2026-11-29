// AnalyzeCalls (M5-T18): what the Analyze end-to-end suites share: one open board session, an Analyze call
// with its status and ErrorInfo, the currents read from a `hello --currents` file into the proto's form.

#pragma once

#include "perfboard/engine/v2/perfboard_engine.grpc.pb.h"

#include <filesystem>
#include <string>
#include <vector>

namespace perfboard::e2e {

// The outcome of one call: its status and the ErrorInfo the server sent with it (if any).
struct AnalyzeCall
{
    grpc::StatusCode code = grpc::StatusCode::OK;
    std::string errorCode;
    std::string hint;
    engine::v2::AnalyzeResult result;
    double ms = 0.0; // the whole call, as the client waits for it
};

// One open board session, closed with the object.
class AnalyzeSession
{
public:
    AnalyzeSession(engine::v2::EngineService::Stub& stub, const std::filesystem::path& board);
    ~AnalyzeSession();
    AnalyzeSession(const AnalyzeSession&) = delete;
    AnalyzeSession& operator=(const AnalyzeSession&) = delete;
    AnalyzeSession(AnalyzeSession&&) = delete;
    AnalyzeSession& operator=(AnalyzeSession&&) = delete;

    // A request for `kinds` on the whole board.
    [[nodiscard]] engine::v2::AnalyzeRequest
    Request(const std::vector<engine::v2::AnalysisKind>& kinds) const;
    [[nodiscard]] AnalyzeCall Analyze(const engine::v2::AnalyzeRequest& request) const;

private:
    engine::v2::EngineService::Stub* m_stub;
    std::string m_id;
};

// The three kinds built, in the proto's number order.
[[nodiscard]] std::vector<engine::v2::AnalysisKind> BuiltKinds();

// The nets of a `hello --currents` file ({"nets": [{net, current_ma, temperature_rise_c}]}, each number
// {value, source}) in the proto's form.
[[nodiscard]] std::vector<engine::v2::NetCurrent> ReadCurrentsFile(const std::filesystem::path& file);

// A message's bytes, protobuf's deterministic form.
[[nodiscard]] std::string Bytes(const google::protobuf::Message& message);

} // namespace perfboard::e2e
