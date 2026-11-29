// End-to-end check of the RPCs not built yet (M4-T12, BACKLOG B38): one engine, every RPC of the proto called
// once with an empty request. An RPC in the table of planned RPCs must answer UNIMPLEMENTED with an ErrorInfo
// (NOT_IMPLEMENTED and the milestone as the hint). Every other RPC is built and must answer anything but
// UNIMPLEMENTED. So a new RPC in the proto with no table row, and a built RPC whose row was left behind,
// both fail here.

#include "EngineProcess.hpp"
#include "GenericCall.hpp"
#include "perfboard/api/UnbuiltRpcs.hpp"

#include <filesystem>
#include <google/protobuf/descriptor.h>
#include <gtest/gtest.h>
#include <map>
#include <string>

namespace {

namespace pb = perfboard::engine::v2;
using perfboard::api::PlannedRpcs;
using perfboard::e2e::EngineProcess;
using perfboard::e2e::RepoRoot;
using perfboard::test_support::CallOutcome;
using perfboard::test_support::CallWithEmptyRequest;

TEST(UnbuiltTest, EveryRpcIsBuiltOrAnswersNotImplementedWithAMilestone)
{
    const google::protobuf::ServiceDescriptor* service =
        google::protobuf::DescriptorPool::generated_pool()->FindServiceByName(
            "perfboard.engine.v2.EngineService");
    ASSERT_NE(service, nullptr);
    std::map<std::string, std::string> plans; // RPC name → hint
    for (const perfboard::api::PlannedRpc& row : PlannedRpcs()) {
        plans.emplace(std::string(row.rpc), std::string(row.plan));
    }
    const EngineProcess engine(RepoRoot() / "third_party/kicad/demos");

    int builtCount = 0;
    int unbuiltCount = 0;
    for (int i = 0; i < service->method_count(); ++i) {
        const std::string name(service->method(i)->name());
        const CallOutcome outcome = CallWithEmptyRequest(engine.Channel(), name);
        const auto planned = plans.find(name);
        if (planned == plans.end()) {
            EXPECT_NE(outcome.code, grpc::StatusCode::UNIMPLEMENTED)
                << name << " is neither built nor in the table of planned RPCs (UnbuiltRpcs.cpp)";
            ++builtCount;
            continue;
        }
        EXPECT_EQ(outcome.code, grpc::StatusCode::UNIMPLEMENTED)
            << name << " is in the table of planned RPCs but the engine answers it: remove its row";
        ++unbuiltCount;
        if (!outcome.error.has_value()) {
            ADD_FAILURE() << name << " sent no ErrorInfo";
            continue;
        }
        EXPECT_EQ(outcome.error->code(), "NOT_IMPLEMENTED") << name;
        EXPECT_EQ(outcome.error->hint(), planned->second) << name;
    }
    EXPECT_EQ(unbuiltCount, static_cast<int>(plans.size())) << "a row names an RPC the proto does not have";
    EXPECT_GT(builtCount, 0);
}

} // namespace
