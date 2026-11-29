#include "perfboard/api/UnbuiltRpcs.hpp"

#include "perfboard/api/GrpcErrors.hpp"

#include <algorithm>
#include <array>
#include <string>

namespace perfboard::api {

namespace {

namespace pb = engine::v2;

// The milestones' names, as in docs/plan/ROADMAP.md. An RPC that no document gives to a milestone says so
// (BACKLOG B72) instead of getting a guess. Two judgement calls, from the task map in the proto: Fanout and
// Finish go with routing (M7), and CancelJob with M6's long jobs (D1-T8's OptimizePlacement stops when its
// call is cancelled).
constexpr std::string_view k_planM6 = "planned for M6 (placement search)";
constexpr std::string_view k_planM7 = "planned for M7 (routing)";
constexpr std::string_view k_planM8b = "planned for M8b (schematic engine)";
constexpr std::string_view k_planM9 = "planned for M9 (Evidence Pack)";
constexpr std::string_view k_planNone = "not on the roadmap yet (BACKLOG B72)";

// In the order of the proto.
constexpr std::array k_plannedRpcs = {
    PlannedRpc{"CreateBranch", k_planM6},
    PlannedRpc{"ListBranches", k_planM6},
    PlannedRpc{"PromoteBranch", k_planM6},
    PlannedRpc{"DiscardBranch", k_planM6},
    PlannedRpc{"TagRevision", k_planNone},
    PlannedRpc{"DiffRevisions", k_planNone},
    PlannedRpc{"VerifyFootprint", k_planM9},
    PlannedRpc{"GenerateFootprint", k_planNone},
    PlannedRpc{"Simulate", k_planM8b},
    PlannedRpc{"SyncSchematicToBoard", k_planM8b},
    PlannedRpc{"ImportMechanical", k_planNone},
    PlannedRpc{"Evaluate", k_planM6},
    PlannedRpc{"Fanout", k_planM7},
    PlannedRpc{"Finish", k_planM7},
    PlannedRpc{"CancelJob", k_planM6},
    PlannedRpc{"BuildReviewBundle", k_planNone},
    PlannedRpc{"BuildEvidencePack", k_planM9},
};

} // namespace

std::span<const PlannedRpc> PlannedRpcs()
{
    return k_plannedRpcs;
}

kernel::ErrorInfo NotImplementedError(const std::string_view rpc)
{
    const auto* const found = std::ranges::find(k_plannedRpcs, rpc, &PlannedRpc::rpc);
    const std::string_view plan = found != k_plannedRpcs.end() ? found->plan : "no plan is recorded for it";
    return {std::string(error_code::k_notImplemented),
            std::string(rpc) + " is not built yet",
            {},
            std::string(plan)};
}

grpc::Status NotImplementedStatus(grpc::ServerContext& context, const std::string_view rpc)
{
    return ErrorStatus(context, grpc::StatusCode::UNIMPLEMENTED, NotImplementedError(rpc));
}

grpc::Status UnbuiltRpcService::CreateBranch(grpc::ServerContext* context,
                                             const pb::CreateBranchRequest* /*request*/,
                                             pb::CreateBranchResponse* /*response*/) noexcept
{
    return NotImplementedStatus(*context, "CreateBranch");
}

grpc::Status UnbuiltRpcService::ListBranches(grpc::ServerContext* context,
                                             const pb::ListBranchesRequest* /*request*/,
                                             pb::ListBranchesResponse* /*response*/) noexcept
{
    return NotImplementedStatus(*context, "ListBranches");
}

grpc::Status UnbuiltRpcService::PromoteBranch(grpc::ServerContext* context,
                                              const pb::PromoteBranchRequest* /*request*/,
                                              pb::PromoteBranchResponse* /*response*/) noexcept
{
    return NotImplementedStatus(*context, "PromoteBranch");
}

grpc::Status UnbuiltRpcService::DiscardBranch(grpc::ServerContext* context,
                                              const pb::DiscardBranchRequest* /*request*/,
                                              pb::DiscardBranchResponse* /*response*/) noexcept
{
    return NotImplementedStatus(*context, "DiscardBranch");
}

grpc::Status UnbuiltRpcService::TagRevision(grpc::ServerContext* context,
                                            const pb::TagRevisionRequest* /*request*/,
                                            pb::TagRevisionResponse* /*response*/) noexcept
{
    return NotImplementedStatus(*context, "TagRevision");
}

grpc::Status UnbuiltRpcService::DiffRevisions(grpc::ServerContext* context,
                                              const pb::DiffRevisionsRequest* /*request*/,
                                              pb::DiffRevisionsResponse* /*response*/) noexcept
{
    return NotImplementedStatus(*context, "DiffRevisions");
}

grpc::Status UnbuiltRpcService::VerifyFootprint(grpc::ServerContext* context,
                                                const pb::VerifyFootprintRequest* /*request*/,
                                                pb::VerifyFootprintResponse* /*response*/) noexcept
{
    return NotImplementedStatus(*context, "VerifyFootprint");
}

grpc::Status UnbuiltRpcService::GenerateFootprint(grpc::ServerContext* context,
                                                  const pb::GenerateFootprintRequest* /*request*/,
                                                  pb::GenerateFootprintResponse* /*response*/) noexcept
{
    return NotImplementedStatus(*context, "GenerateFootprint");
}

grpc::Status UnbuiltRpcService::Simulate(grpc::ServerContext* context, const pb::SimulateRequest* /*request*/,
                                         pb::SimulateResponse* /*response*/) noexcept
{
    return NotImplementedStatus(*context, "Simulate");
}

grpc::Status UnbuiltRpcService::SyncSchematicToBoard(grpc::ServerContext* context,
                                                     const pb::SyncSchematicToBoardRequest* /*request*/,
                                                     pb::SyncSchematicToBoardResponse* /*response*/) noexcept
{
    return NotImplementedStatus(*context, "SyncSchematicToBoard");
}

grpc::Status UnbuiltRpcService::ImportMechanical(grpc::ServerContext* context,
                                                 const pb::ImportMechanicalRequest* /*request*/,
                                                 pb::ImportMechanicalResponse* /*response*/) noexcept
{
    return NotImplementedStatus(*context, "ImportMechanical");
}

grpc::Status UnbuiltRpcService::Evaluate(grpc::ServerContext* context, const pb::EvaluateRequest* /*request*/,
                                         pb::EvaluateResponse* /*response*/) noexcept
{
    return NotImplementedStatus(*context, "Evaluate");
}

grpc::Status UnbuiltRpcService::Fanout(grpc::ServerContext* context, const pb::FanoutRequest* /*request*/,
                                       grpc::ServerWriter<pb::FanoutResponse>* /*writer*/) noexcept
{
    return NotImplementedStatus(*context, "Fanout");
}

grpc::Status UnbuiltRpcService::Finish(grpc::ServerContext* context, const pb::FinishRequest* /*request*/,
                                       grpc::ServerWriter<pb::FinishResponse>* /*writer*/) noexcept
{
    return NotImplementedStatus(*context, "Finish");
}

grpc::Status UnbuiltRpcService::CancelJob(grpc::ServerContext* context,
                                          const pb::CancelJobRequest* /*request*/,
                                          pb::CancelJobResponse* /*response*/) noexcept
{
    return NotImplementedStatus(*context, "CancelJob");
}

grpc::Status UnbuiltRpcService::BuildReviewBundle(grpc::ServerContext* context,
                                                  const pb::BuildReviewBundleRequest* /*request*/,
                                                  pb::BuildReviewBundleResponse* /*response*/) noexcept
{
    return NotImplementedStatus(*context, "BuildReviewBundle");
}

grpc::Status UnbuiltRpcService::BuildEvidencePack(grpc::ServerContext* context,
                                                  const pb::BuildEvidencePackRequest* /*request*/,
                                                  pb::BuildEvidencePackResponse* /*response*/) noexcept
{
    return NotImplementedStatus(*context, "BuildEvidencePack");
}

} // namespace perfboard::api
