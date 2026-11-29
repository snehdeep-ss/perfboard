// UnbuiltRpcs: the RPCs of the proto that the engine does not build yet (M4-T12, BACKLOG B38). The generated
// service answers such a call with gRPC's plain UNIMPLEMENTED and no ErrorInfo. Here each one answers
// UNIMPLEMENTED with an ErrorInfo (code NOT_IMPLEMENTED, a hint naming the milestone that plans it), like
// every other call-level error (GrpcErrors.hpp), so a caller always learns what to do.
//
// PlannedRpcs() is the one place that says which RPC waits for which milestone (from docs/plan/ROADMAP.md;
// RPCs no document plans say so, BACKLOG B72). When a milestone builds an RPC, it gets its own handler in
// EngineService and its row goes from this table. Tests keep the table honest:
// tests/unit/api/UnbuiltRpcsTest.cpp (every row names a real RPC, no repeats) and the end-to-end suite
// Unbuilt (every RPC of the proto is either built or answers NOT_IMPLEMENTED).
//
// No KiCad: the table and UnbuiltRpcService are part of perfboard_api.

#pragma once

#include "perfboard/engine/v2/perfboard_engine.grpc.pb.h"
#include "perfboard/kernel/Transaction.hpp"

#include <grpcpp/grpcpp.h>
#include <span>
#include <string_view>

namespace perfboard::api {

// One RPC the engine does not build yet, and when it is planned.
struct PlannedRpc
{
    std::string_view rpc;  // the RPC's name in the proto, e.g. "CreateBranch"
    std::string_view plan; // the hint a caller gets, e.g. "planned for M6 (placement search)"
};

// Every unbuilt RPC, in the order of the proto.
[[nodiscard]] std::span<const PlannedRpc> PlannedRpcs();

// The ErrorInfo for a call to the unbuilt `rpc`: code NOT_IMPLEMENTED, the plan as the hint. An RPC that is
// not in the table (a bug of ours) gets the same code and a hint that says so.
[[nodiscard]] kernel::ErrorInfo NotImplementedError(std::string_view rpc);

// UNIMPLEMENTED with NotImplementedError(rpc) in the trailing metadata.
[[nodiscard]] grpc::Status NotImplementedStatus(grpc::ServerContext& context, std::string_view rpc);

// The generated service with every unbuilt RPC overridden to answer NotImplementedStatus. EngineService
// derives from it and overrides the RPCs the engine builds.
class UnbuiltRpcService : public engine::v2::EngineService::Service
{
public:
    grpc::Status CreateBranch(grpc::ServerContext* context, const engine::v2::CreateBranchRequest* request,
                              engine::v2::CreateBranchResponse* response) noexcept override;
    grpc::Status ListBranches(grpc::ServerContext* context, const engine::v2::ListBranchesRequest* request,
                              engine::v2::ListBranchesResponse* response) noexcept override;
    grpc::Status PromoteBranch(grpc::ServerContext* context, const engine::v2::PromoteBranchRequest* request,
                               engine::v2::PromoteBranchResponse* response) noexcept override;
    grpc::Status DiscardBranch(grpc::ServerContext* context, const engine::v2::DiscardBranchRequest* request,
                               engine::v2::DiscardBranchResponse* response) noexcept override;
    grpc::Status TagRevision(grpc::ServerContext* context, const engine::v2::TagRevisionRequest* request,
                             engine::v2::TagRevisionResponse* response) noexcept override;
    grpc::Status DiffRevisions(grpc::ServerContext* context, const engine::v2::DiffRevisionsRequest* request,
                               engine::v2::DiffRevisionsResponse* response) noexcept override;
    grpc::Status VerifyFootprint(grpc::ServerContext* context,
                                 const engine::v2::VerifyFootprintRequest* request,
                                 engine::v2::VerifyFootprintResponse* response) noexcept override;
    grpc::Status GenerateFootprint(grpc::ServerContext* context,
                                   const engine::v2::GenerateFootprintRequest* request,
                                   engine::v2::GenerateFootprintResponse* response) noexcept override;
    grpc::Status Simulate(grpc::ServerContext* context, const engine::v2::SimulateRequest* request,
                          engine::v2::SimulateResponse* response) noexcept override;
    grpc::Status SyncSchematicToBoard(grpc::ServerContext* context,
                                      const engine::v2::SyncSchematicToBoardRequest* request,
                                      engine::v2::SyncSchematicToBoardResponse* response) noexcept override;
    grpc::Status ImportMechanical(grpc::ServerContext* context,
                                  const engine::v2::ImportMechanicalRequest* request,
                                  engine::v2::ImportMechanicalResponse* response) noexcept override;
    grpc::Status Evaluate(grpc::ServerContext* context, const engine::v2::EvaluateRequest* request,
                          engine::v2::EvaluateResponse* response) noexcept override;
    grpc::Status Fanout(grpc::ServerContext* context, const engine::v2::FanoutRequest* request,
                        grpc::ServerWriter<engine::v2::FanoutResponse>* writer) noexcept override;
    grpc::Status Finish(grpc::ServerContext* context, const engine::v2::FinishRequest* request,
                        grpc::ServerWriter<engine::v2::FinishResponse>* writer) noexcept override;
    grpc::Status CancelJob(grpc::ServerContext* context, const engine::v2::CancelJobRequest* request,
                           engine::v2::CancelJobResponse* response) noexcept override;
    grpc::Status BuildReviewBundle(grpc::ServerContext* context,
                                   const engine::v2::BuildReviewBundleRequest* request,
                                   engine::v2::BuildReviewBundleResponse* response) noexcept override;
    grpc::Status BuildEvidencePack(grpc::ServerContext* context,
                                   const engine::v2::BuildEvidencePackRequest* request,
                                   engine::v2::BuildEvidencePackResponse* response) noexcept override;
};

} // namespace perfboard::api
