// EngineService's edits (M3-T6): Apply, Undo, GetJournal. Since M5-T9 an Apply or Undo with
// checks.scoped_drc carries its edit's check (DrcMapping's AddEditCheck).

#include "perfboard/api/DrcMapping.hpp"
#include "perfboard/api/EngineService.hpp"
#include "perfboard/api/GrpcErrors.hpp"
#include "perfboard/api/ProtoMapping.hpp"
#include "perfboard/kernel/RequestRunner.hpp"

#include <cstdint>
#include <exception>
#include <string>
#include <variant>

namespace perfboard::api {

namespace {

namespace pb = engine::v2;

} // namespace

grpc::Status EngineService::Apply(grpc::ServerContext* context, const pb::ApplyRequest* request,
                                  pb::ApplyResponse* response) noexcept
{
    try {
        // Mapped on the gRPC thread (no KiCad); a malformed message never reaches the board thread. So a
        // malformed message with a wrong session ID gets INVALID_ARGUMENT, not UNKNOWN_SESSION.
        auto converted = ToKernel(request->transaction());
        if (const auto* error = std::get_if<kernel::ErrorInfo>(&converted)) {
            return ErrorStatus(*context, grpc::StatusCode::INVALID_ARGUMENT, *error);
        }
        const kernel::Transaction& transaction = std::get<kernel::Transaction>(converted);
        return OnBoard(*context, [&]() -> grpc::Status {
            // The branch ID is the planner's (UNKNOWN_BRANCH as a transaction error, as in M2).
            if (auto problem = CheckSession(*context, request->transaction().branch().session_id())) {
                return *std::move(problem);
            }
            const kernel::ApplyResult result = m_session->Apply(transaction);
            *response->mutable_apply_result() = ToProto(result);
            AddEditCheck(result, transaction.checks.scopedDrc, m_session->GetModelConst(),
                         *response->mutable_apply_result());
            FillHeadMetrics(*response->mutable_apply_result()->mutable_metrics());
            return grpc::Status::OK;
        });
    } catch (const std::exception& error) {
        return {grpc::StatusCode::INTERNAL, std::string("internal error: ") + error.what()};
    } catch (...) {
        return {grpc::StatusCode::INTERNAL, "internal error"};
    }
}

grpc::Status EngineService::Undo(grpc::ServerContext* context, const pb::UndoRequest* request,
                                 pb::UndoResponse* response) noexcept
{
    return OnBoard(*context, [&]() -> grpc::Status {
        if (IsSchematicSession(request->branch().session_id())) {
            return UndoSchematicOnBoard(*context, *request, *response); // M8b-T8
        }
        if (auto problem = CheckBranch(*context, request->branch())) {
            return *std::move(problem);
        }
        const UndoCall undo = ToKernel(*request);
        const kernel::ApplyResult result = m_session->Undo(undo.toRevision, undo.intent, undo.checks);
        *response->mutable_apply_result() = ToProto(result);
        AddEditCheck(result, undo.checks.scopedDrc, m_session->GetModelConst(),
                     *response->mutable_apply_result());
        FillHeadMetrics(*response->mutable_apply_result()->mutable_metrics());
        return grpc::Status::OK;
    });
}

grpc::Status EngineService::GetJournal(grpc::ServerContext* context, const pb::GetJournalRequest* request,
                                       pb::GetJournalResponse* response) noexcept
{
    return OnBoard(*context, [&]() -> grpc::Status {
        if (IsSchematicSession(request->session_ref().session_id())) {
            return JournalOfSchematicOnBoard(*context, *response); // M8b-T8: the worker's journal text
        }
        if (auto problem = CheckSession(*context, request->session_ref().session_id())) {
            return *std::move(problem);
        }
        // Exactly the line `perfboard-engine run` prints for {"journal": {}} (header, entries, fingerprint).
        response->mutable_journal_blob()->set_journal_json(
            kernel::AnswerRequest(*m_session, kernel::JournalRequest{}));
        for (const std::int64_t committed : m_entryTimesMs) { // beside the journal, never in it (D1-T17d)
            response->add_committed_unix_ms(committed);
        }
        if (response->ByteSizeLong() > m_options.maxMessageBytes) { // the whole message, field tags included
            const std::size_t bytes = response->ByteSizeLong();
            response->Clear();
            return ErrorStatus(
                *context, grpc::StatusCode::RESOURCE_EXHAUSTED,
                MakeErrorInfo(error_code::k_journalTooBig,
                              "the journal is " + std::to_string(bytes) + " bytes, over the message limit",
                              "start the engine with a larger --max-message-mb (paging comes later)"));
        }
        return grpc::Status::OK;
    });
}

} // namespace perfboard::api
