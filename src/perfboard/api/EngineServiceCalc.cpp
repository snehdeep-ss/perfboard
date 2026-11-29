// EngineService's calculators: Calculate (SK-T7). It needs no session and no board, so it runs on the gRPC
// thread that received the call and never touches the board thread or the session state: it answers while a
// placement or a route runs. No exception leaves it (Zone C).

#include "perfboard/api/CalcMapping.hpp"
#include "perfboard/api/EngineService.hpp"
#include "perfboard/api/GrpcErrors.hpp"
#include "perfboard/api/ProtoMapping.hpp"

#include <cstddef>
#include <exception>
#include <string>
#include <utility>
#include <variant>

namespace perfboard::api {

namespace pb = engine::v2;

grpc::Status EngineService::Calculate(grpc::ServerContext* context, const pb::CalculateRequest* request,
                                      pb::CalculateResponse* response) noexcept
{
    try {
        std::variant<pb::CalculateResponse, CalcRefusal> answer = RunCalculation(*request);
        if (const auto* refusal = std::get_if<CalcRefusal>(&answer)) {
            return ErrorStatus(*context, refusal->status, refusal->error);
        }
        *response = std::get<pb::CalculateResponse>(std::move(answer));
        if (const std::size_t bytes = response->ByteSizeLong(); bytes > m_options.maxMessageBytes) {
            response->Clear();
            return ErrorStatus(
                *context, grpc::StatusCode::RESOURCE_EXHAUSTED,
                MakeErrorInfo(error_code::k_answerTooBig,
                              "the answer is " + std::to_string(bytes) + " bytes, over the message limit",
                              "shorten the inputs' sources (titles, quotes) or the lists"));
        }
        return grpc::Status::OK;
    } catch (const std::exception& error) {
        return ErrorStatus(*context, grpc::StatusCode::INTERNAL,
                           MakeErrorInfo(error_code::k_internal, error.what(), "try again"));
    } catch (...) {
        return {grpc::StatusCode::INTERNAL, "internal error"};
    }
}

} // namespace perfboard::api
