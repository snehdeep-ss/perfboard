// EngineService's RunDrc: a full DRC (M3-T7), or (M5-T8b) a scoped DRC of parts named or of the parts in a
// region (kernel::Session::RunScopedDrc). Every report says what it checked and what it didn't (DrcMapping).

#include "perfboard/api/DrcMapping.hpp"
#include "perfboard/api/EngineService.hpp"
#include "perfboard/api/GrpcErrors.hpp"
#include "perfboard/api/ProtoMapping.hpp"
#include "perfboard/kernel/TransactionPlanner.hpp"

#include <cstddef>
#include <exception>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <variant>

namespace perfboard::api {

namespace {

namespace pb = engine::v2;

// A problem with a RunDrc request found before it reaches the board thread.
struct DrcProblem
{
    grpc::StatusCode code;
    kernel::ErrorInfo error;
};

// Checks a RunDrc request without the board: no schematic parity, and "no rule disabled" only for a full DRC.
// Whether every rule was checked (fail_on_disabled_rules) is known only after the check (RunDrc). The scope
// is DrcMapping's ToDrcScope.
std::optional<DrcProblem> CheckDrc(const pb::RunDrcRequest& request)
{
    if (request.max_findings_per_type() < 0) {
        return DrcProblem{grpc::StatusCode::INVALID_ARGUMENT,
                          MakeErrorInfo(error_code::k_badMaxItems, "max_findings_per_type is negative",
                                        "use 0 for every finding, or a positive number")};
    }
    if (request.include_schematic_parity()) {
        return DrcProblem{grpc::StatusCode::INVALID_ARGUMENT,
                          MakeErrorInfo(error_code::k_unsupportedField,
                                        "schematic parity is not supported yet",
                                        "leave include_schematic_parity unset")};
    }
    if (request.fail_on_disabled_rules() && (request.scope_case() == pb::RunDrcRequest::kRegion ||
                                             request.scope_case() == pb::RunDrcRequest::kItems)) {
        return DrcProblem{
            grpc::StatusCode::INVALID_ARGUMENT,
            MakeErrorInfo(error_code::k_unsupportedField,
                          "fail_on_disabled_rules needs a full DRC: a scoped check always leaves types to it",
                          "run a full DRC with fail_on_disabled_rules, or leave it unset")};
    }
    return std::nullopt;
}

// Why a report breaks "no rule disabled", in words: the rules not checked, and (M5-T6) the libraries whose
// parts weren't checked, with how many parts, so a refused caller still learns what the check found out.
std::string DisabledRulesText(const pb::CheckReport& report)
{
    std::string text = "these rules weren't checked:";
    for (int i = 0; i < report.disabled_rules_size(); ++i) {
        text += (i == 0 ? " " : ", ") + report.disabled_rules(i);
    }
    for (int i = 0; i < report.libraries_not_checked_size(); ++i) {
        const pb::LibraryNotChecked& library = report.libraries_not_checked(i);
        text += std::format("{}{} ({} parts: {})", i == 0 ? "; footprint libraries not checked: " : ", ",
                            library.library(), library.parts(), library.reason());
    }
    return text;
}

// The status for a scoped check the kernel refused, by its code: a scope not built yet (UNSUPPORTED_SCOPE:
// tracks, vias, nets), one a scoped check never takes or that is too big (REF_KIND_NOT_ALLOWED,
// SCOPE_TOO_BIG), no such part (UNKNOWN_REF, EMPTY_SCOPE). A code the kernel adds later is INTERNAL until it
// is named here.
grpc::StatusCode ScopeRefusalStatus(const kernel::ErrorInfo& error)
{
    namespace kernel_code = kernel::error_code;
    if (error.code == kernel_code::k_unsupportedScope) {
        return grpc::StatusCode::UNIMPLEMENTED;
    }
    if (error.code == kernel_code::k_refKindNotAllowed || error.code == kernel_code::k_scopeTooBig) {
        return grpc::StatusCode::INVALID_ARGUMENT;
    }
    if (error.code == kernel_code::k_unknownRef || error.code == kernel_code::k_emptyScope) {
        return grpc::StatusCode::NOT_FOUND;
    }
    return grpc::StatusCode::INTERNAL;
}

// DRC_FAILED: KiCad's DRC stopped part-way (the session stays usable).
grpc::Status DrcFailed(grpc::ServerContext& context, const std::string& failure)
{
    return ErrorStatus(context, grpc::StatusCode::INTERNAL,
                       MakeErrorInfo(error_code::k_drcFailed, "KiCad's DRC stopped part-way: " + failure,
                                     "try again; the board is unchanged (a DRC never edits it)"));
}

pb::CheckScope ScopeOf(const kernel::DrcScope& scope)
{
    switch (scope.kind) {
    case kernel::DrcScope::Kind::k_Items:
        return pb::CHECK_SCOPE_ITEMS;
    case kernel::DrcScope::Kind::k_Region:
        return pb::CHECK_SCOPE_REGION;
    }
    return pb::CHECK_SCOPE_UNSPECIFIED; // not reached: every kind is above
}

} // namespace

grpc::Status EngineService::RunFullDrcOnBoard(grpc::ServerContext& context, const pb::RunDrcRequest& request,
                                              pb::RunDrcResponse& response)
{
    const kicad::BoardInspector::DrcResult result = m_session->RunDrc();
    if (!result.failure.empty()) { // partial findings are not a report anyone should trust
        m_drcRevision.reset();
        return DrcFailed(context, result.failure);
    }
    *response.mutable_check_report() = ToFullReport(
        result,
        {.allTypes = m_session->GetDrcTypesConst(), .schematicTypes = m_session->GetSchematicDrcTypesConst()},
        m_session->GetModelConst(), request.max_findings_per_type(), m_session->GetPourAgeConst().IsStale());
    const pb::CheckReport& report = response.check_report();
    // The "0 rules disabled" guarantee (M5-T6): the board's ignored rules, and the library checks when some
    // part couldn't be checked, are known only now.
    if (request.fail_on_disabled_rules() && report.disabled_rules_size() > 0) {
        const std::string text = DisabledRulesText(report);
        response.Clear();
        return ErrorStatus(context, grpc::StatusCode::FAILED_PRECONDITION,
                           MakeErrorInfo(error_code::k_rulesDisabled, text,
                                         "see board_disabled_rules and libraries_not_checked in a report "
                                         "without fail_on_disabled_rules"));
    }
    *response.mutable_check_report()->mutable_pours() = ToProto(m_session->GetPourAgeConst()); // M5-T9
    m_drcRevision = m_session->GetHeadRevision();
    m_drcErrors = report.errors();
    m_drcWarnings = report.warnings();
    return grpc::Status::OK;
}

grpc::Status EngineService::RunScopedDrcOnBoard(grpc::ServerContext& context, const kernel::DrcScope& scope,
                                                const pb::RunDrcRequest& request,
                                                pb::RunDrcResponse& response)
{
    const kernel::ScopedDrcAnswer answer = m_session->RunScopedDrc(scope);
    if (answer.error) {
        return ErrorStatus(context, ScopeRefusalStatus(*answer.error), *answer.error);
    }
    if (!answer.check.drc.failure.empty()) {
        return DrcFailed(context, answer.check.drc.failure);
    }
    *response.mutable_check_report() =
        ToScopedReport(answer, ScopeOf(scope), m_session->GetModelConst(), request.max_findings_per_type(),
                       m_session->GetPourAgeConst().IsStale());
    *response.mutable_check_report()->mutable_pours() = ToProto(m_session->GetPourAgeConst()); // M5-T9
    return grpc::Status::OK;
}

grpc::Status EngineService::RunDrc(grpc::ServerContext* context, const pb::RunDrcRequest* request,
                                   pb::RunDrcResponse* response) noexcept
{
    try {
        if (auto problem = CheckDrc(*request)) {
            return ErrorStatus(*context, problem->code, problem->error);
        }
        const std::variant<std::optional<kernel::DrcScope>, kernel::ErrorInfo> scope = ToDrcScope(*request);
        if (const auto* error = std::get_if<kernel::ErrorInfo>(&scope)) {
            return ErrorStatus(*context, grpc::StatusCode::INVALID_ARGUMENT, *error);
        }
        const auto& scoped = std::get<std::optional<kernel::DrcScope>>(scope);
        return OnBoard(*context, [&]() -> grpc::Status {
            if (auto problem = CheckBranch(*context, request->branch())) {
                return *std::move(problem);
            }
            grpc::Status status = scoped ? RunScopedDrcOnBoard(*context, *scoped, *request, *response)
                                         : RunFullDrcOnBoard(*context, *request, *response);
            if (!status.ok()) {
                return status;
            }
            if (const std::size_t bytes = response->ByteSizeLong(); bytes > m_options.maxMessageBytes) {
                response->Clear();
                return ErrorStatus(
                    *context, grpc::StatusCode::RESOURCE_EXHAUSTED,
                    MakeErrorInfo(
                        error_code::k_reportTooBig,
                        "the report is " + std::to_string(bytes) + " bytes, over the message limit",
                        "set max_findings_per_type, or start the engine with a larger --max-message-mb"));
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
