// EngineService's re-layout of a schematic (M8b2-T8, "tidy the whole sheet"; the lead's rules: T2.11 T8 of
// docs/plan/milestones/M8b2-readable-drawing.md). LayoutSchematic maps to the worker's `layout` method: the
// named sheets laid out again at once, one journal entry of its own, the answer a transaction's ApplyResult
// with one result ("layout") whose note names the sheets and says every part on them may have moved. Split
// from EngineServiceSchematic.cpp by meaning. A Zone C boundary: no exception leaves it.

#include "perfboard/api/EngineService.hpp"
#include "perfboard/api/GrpcErrors.hpp"
#include "perfboard/api/SchematicMapping.hpp"

#include <chrono>
#include <exception>
#include <string>
#include <variant>

namespace perfboard::api {

namespace {

namespace pb = engine::v2;

using Clock = std::chrono::steady_clock;

} // namespace

grpc::Status EngineService::LayoutSchematic(grpc::ServerContext* context,
                                            const pb::LayoutSchematicRequest* request,
                                            pb::LayoutSchematicResponse* response) noexcept
{
    try {
        const Clock::time_point start = Clock::now();
        return OnBoard(*context, [&]() -> grpc::Status {
            if (auto problem = CheckSchematicSession(*context, request->branch())) {
                return *std::move(problem);
            }
            auto answer = CallWorker(*context, "layout", LayoutParams(request->sheets()));
            if (auto* status = std::get_if<grpc::Status>(&answer)) {
                return *status;
            }
            pb::ApplyResult& result = *response->mutable_apply_result();
            if (auto lost = MapAnswer(
                    *context, [&] { result = ToApplyResult(std::get<std::string>(answer), m_sessionId); })) {
                return *std::move(lost);
            }
            RecordSchematicHead(result.new_revision()); // the head after it, refused or not
            result.set_duration_us(
                std::chrono::duration_cast<std::chrono::microseconds>(Clock::now() - start).count());
            return grpc::Status::OK;
        });
    } catch (const std::exception& error) {
        return {grpc::StatusCode::INTERNAL, std::string("internal error: ") + error.what()};
    } catch (...) {
        return {grpc::StatusCode::INTERNAL, "internal error"};
    }
}

} // namespace perfboard::api
