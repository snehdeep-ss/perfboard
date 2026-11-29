// api::UnbuiltRpcs (M4-T12, BACKLOG B38): every RPC the engine does not build answers UNIMPLEMENTED with an
// ErrorInfo that names the milestone planning it. The table is checked against the proto's own service
// description, and every row is called on a real in-process server. No KiCad.
// A new RPC with no row is caught only by the end-to-end suite Unbuilt (this server has no built RPCs).

#include "perfboard/api/UnbuiltRpcs.hpp"

#include "GenericCall.hpp"
#include "perfboard/api/GrpcErrors.hpp"

#include <algorithm>
#include <filesystem>
#include <google/protobuf/descriptor.h>
#include <grpcpp/grpcpp.h>
#include <gtest/gtest.h>
#include <memory>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

namespace pb = perfboard::engine::v2;
using perfboard::api::NotImplementedError;
using perfboard::api::PlannedRpc;
using perfboard::api::PlannedRpcs;
using perfboard::api::UnbuiltRpcService;
using perfboard::test_support::CallOutcome;
using perfboard::test_support::CallWithEmptyRequest;

// The RPC names of the proto's service, in the order of the proto file.
std::vector<std::string> ProtoRpcNames()
{
    const google::protobuf::ServiceDescriptor* service =
        google::protobuf::DescriptorPool::generated_pool()->FindServiceByName(
            "perfboard.engine.v2.EngineService");
    std::vector<std::string> names;
    if (service != nullptr) {
        for (int i = 0; i < service->method_count(); ++i) {
            names.emplace_back(service->method(i)->name());
        }
    }
    return names;
}

// A server that has only the unbuilt RPCs, on a Unix socket in its own temporary folder.
class UnbuiltRpcsServerTest : public testing::Test
{
protected:
    void SetUp() override
    {
        m_folder =
            std::filesystem::temp_directory_path() / ("perfboard-unbuilt-" + std::to_string(::getpid()));
        std::filesystem::create_directories(m_folder);
        const std::string listen = "unix:" + (m_folder / "engine.sock").string();
        grpc::ServerBuilder builder;
        builder.AddListeningPort(listen, grpc::InsecureServerCredentials());
        builder.RegisterService(&m_service);
        m_server = builder.BuildAndStart();
        ASSERT_NE(m_server, nullptr);
        m_channel = grpc::CreateChannel(listen, grpc::InsecureChannelCredentials());
        m_stub = pb::EngineService::NewStub(m_channel);
    }

    void TearDown() override
    {
        if (m_server != nullptr) {
            m_server->Shutdown();
        }
        std::error_code ignored;
        std::filesystem::remove_all(m_folder, ignored);
    }

    [[nodiscard]] pb::EngineService::Stub& Stub() { return *m_stub; }
    [[nodiscard]] std::shared_ptr<grpc::Channel> Channel() const { return m_channel; }

private:
    UnbuiltRpcService m_service;
    std::filesystem::path m_folder;
    std::unique_ptr<grpc::Server> m_server;
    std::shared_ptr<grpc::Channel> m_channel;
    std::unique_ptr<pb::EngineService::Stub> m_stub;
};

TEST(UnbuiltRpcsTest, EveryRowNamesARealRpcOnceInTheOrderOfTheProto)
{
    const std::vector<std::string> protoNames = ProtoRpcNames();
    ASSERT_FALSE(protoNames.empty()) << "the service description was not found";
    std::ptrdiff_t previousAt = -1;
    for (const PlannedRpc& row : PlannedRpcs()) {
        const auto found = std::ranges::find(protoNames, std::string(row.rpc));
        ASSERT_NE(found, protoNames.end()) << row.rpc << " is not an RPC of the proto";
        const std::ptrdiff_t at = found - protoNames.begin();
        EXPECT_GT(at, previousAt) << row.rpc << " is repeated or out of the proto's order";
        previousAt = at;
    }
}

TEST(UnbuiltRpcsTest, EveryPlanSaysWhen)
{
    for (const PlannedRpc& row : PlannedRpcs()) {
        // A milestone of the roadmap: M5, M6, ..., or SK (the stage skills' calculators).
        const bool isPlanned =
            row.plan.starts_with("planned for M") || row.plan.starts_with("planned for SK");
        const bool isUnplanned = row.plan.starts_with("not on the roadmap yet");
        EXPECT_TRUE(isPlanned || isUnplanned) << row.rpc << ": " << row.plan;
    }
}

TEST(UnbuiltRpcsTest, AnRpcMissingFromTheTableSaysSo)
{
    const perfboard::kernel::ErrorInfo error = NotImplementedError("NoSuchRpc");
    EXPECT_EQ(error.code, "NOT_IMPLEMENTED");
    EXPECT_NE(error.hint.find("no plan"), std::string::npos) << error.hint;
}

TEST_F(UnbuiltRpcsServerTest, AUnaryCallGetsUnimplementedWithTheMilestone)
{
    grpc::ClientContext context;
    pb::CreateBranchResponse response;
    const grpc::Status status = Stub().CreateBranch(&context, pb::CreateBranchRequest(), &response);
    EXPECT_EQ(status.error_code(), grpc::StatusCode::UNIMPLEMENTED);
    const auto error = perfboard::api::ErrorInfoOf(context);
    if (!error.has_value()) {
        FAIL() << "no ErrorInfo";
    }
    EXPECT_EQ(error->code(), "NOT_IMPLEMENTED");
    EXPECT_EQ(error->message(), "CreateBranch is not built yet");
    EXPECT_EQ(error->hint(), "planned for M6 (placement search)");
}

TEST_F(UnbuiltRpcsServerTest, AStreamingCallGetsUnimplementedWithTheMilestone)
{
    grpc::ClientContext context;
    const std::unique_ptr<grpc::ClientReader<pb::FanoutResponse>> reader =
        Stub().Fanout(&context, pb::FanoutRequest());
    pb::FanoutResponse message;
    EXPECT_FALSE(reader->Read(&message));
    const grpc::Status status = reader->Finish();
    EXPECT_EQ(status.error_code(), grpc::StatusCode::UNIMPLEMENTED);
    const auto error = perfboard::api::ErrorInfoOf(context);
    if (!error.has_value()) {
        FAIL() << "no ErrorInfo";
    }
    EXPECT_EQ(error->code(), "NOT_IMPLEMENTED");
    EXPECT_EQ(error->hint(), "planned for M7 (routing)");
}

// Each handler must name its own RPC: a copy-and-paste slip would send a caller to the wrong milestone.
TEST_F(UnbuiltRpcsServerTest, EveryRowAnswersThroughItsOwnHandler)
{
    for (const PlannedRpc& row : PlannedRpcs()) {
        const CallOutcome outcome = CallWithEmptyRequest(Channel(), row.rpc);
        EXPECT_EQ(outcome.code, grpc::StatusCode::UNIMPLEMENTED) << row.rpc;
        if (!outcome.error.has_value()) {
            ADD_FAILURE() << row.rpc << " sent no ErrorInfo";
            continue;
        }
        EXPECT_EQ(outcome.error->code(), "NOT_IMPLEMENTED") << row.rpc;
        EXPECT_EQ(outcome.error->message(), std::string(row.rpc) + " is not built yet");
        EXPECT_EQ(outcome.error->hint(), std::string(row.plan)) << row.rpc;
    }
}

} // namespace
