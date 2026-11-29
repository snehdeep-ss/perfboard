// EngineService's Analyze (M5-T18): the physics estimates on the board at the head
// (kernel::Session::Analyze), the request and the answer mapped by AnalyzeMapping.

#include "perfboard/api/AnalyzeMapping.hpp"
#include "perfboard/api/ClosestNames.hpp"
#include "perfboard/api/EngineService.hpp"
#include "perfboard/api/GrpcErrors.hpp"
#include "perfboard/api/ProtoMapping.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"

#include <exception>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

namespace perfboard::api {

namespace {

namespace pb = engine::v2;

// A scope the kernel refused: a group or a region name (REF_KIND_NOT_ALLOWED), or a part or net the board
// hasn't (UNKNOWN_REF). Another code is INTERNAL until it is named here.
grpc::StatusCode ScopeRefusalStatus(const kernel::ErrorInfo& error)
{
    if (error.code == kernel::error_code::k_refKindNotAllowed) {
        return grpc::StatusCode::INVALID_ARGUMENT;
    }
    if (error.code == kernel::error_code::k_unknownRef) {
        return grpc::StatusCode::NOT_FOUND;
    }
    return grpc::StatusCode::INTERNAL;
}

// B848: AMBIGUOUS_NET for the first net the ask names as KiCad shows it that two or more nets read as (none
// named exactly so); nothing when there is none.
std::optional<kernel::ErrorInfo> AmbiguousNet(const std::vector<std::string>& netNames,
                                              const kernel::AnalysisAsk& ask)
{
    std::vector<std::string> named;
    for (const kernel::ItemRef& item : ask.items) {
        if (item.kind == kernel::ItemRef::Kind::k_Net) {
            named.push_back(item.value);
        }
    }
    for (const analysis::NetCurrent& current : ask.currents) {
        named.push_back(current.net);
    }
    for (const std::string& name : named) {
        if (const std::vector<std::string> nets = NetsReadingAs(netNames, name); nets.size() > 1) {
            return MakeErrorInfo(error_code::k_ambiguousNet, AmbiguousNetMessage(name, nets),
                                 std::string(k_ambiguousNetHint));
        }
    }
    return std::nullopt;
}

// B837: each net the ask names, as the board names it (BoardNetName: either form of a name is taken).
void UseBoardNetNames(const std::vector<std::string>& netNames, kernel::AnalysisAsk& ask)
{
    for (kernel::ItemRef& item : ask.items) {
        if (item.kind == kernel::ItemRef::Kind::k_Net) {
            item.value = BoardNetName(netNames, item.value);
        }
    }
    for (analysis::NetCurrent& current : ask.currents) {
        current.net = BoardNetName(netNames, current.net);
    }
}

} // namespace

grpc::Status EngineService::Analyze(grpc::ServerContext* context, const pb::AnalyzeRequest* request,
                                    pb::AnalyzeResponse* response) noexcept
{
    try {
        std::variant<kernel::AnalysisAsk, AnalyzeRefusal> asked = ToAnalysisAsk(*request);
        if (const auto* refusal = std::get_if<AnalyzeRefusal>(&asked)) {
            return ErrorStatus(*context, refusal->status, refusal->error);
        }
        auto& ask = std::get<kernel::AnalysisAsk>(asked);
        return OnBoard(*context, [&]() -> grpc::Status {
            if (auto problem = CheckBranch(*context, request->branch())) {
                return *std::move(problem);
            }
            const std::vector<std::string>& netNames = m_session->GetModelConst().GetDesignConst().netNames;
            if (const std::optional<kernel::ErrorInfo> ambiguous = AmbiguousNet(netNames, ask)) {
                return ErrorStatus(*context, grpc::StatusCode::INVALID_ARGUMENT, *ambiguous);
            }
            UseBoardNetNames(netNames, ask);
            const kernel::AnalysisAnswer answer = m_session->Analyze(ask);
            if (answer.error) {
                return ErrorStatus(*context, ScopeRefusalStatus(*answer.error), *answer.error);
            }
            *response->mutable_analyze_result() =
                ToProto(answer, ask, m_session->GetModelConst(), m_session->GetCopperConst());
            if (auto tooBig = CheckSize(*context, *response, error_code::k_reportTooBig, "the analysis",
                                        "ask for fewer kinds or a smaller scope, or start the engine with a "
                                        "larger --max-message-mb")) {
                return *std::move(tooBig);
            }
            return grpc::Status::OK;
        });
    } catch (const std::exception& error) {
        return {grpc::StatusCode::INTERNAL, std::string("internal error: ") + error.what()};
    } catch (...) {
        return {grpc::StatusCode::INTERNAL, "internal error"};
    }
}

} // namespace perfboard::api
