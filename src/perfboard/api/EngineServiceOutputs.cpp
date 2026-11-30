// EngineService's outputs: Export, the format "kicad" only (D1-T17d; the other formats are M8c's), also for
// an older KiCad through KiCad's own downgrade (L1-T3; a schematic's since M8b3-T6, in the worker).

#include "perfboard/api/EngineService.hpp"
#include "perfboard/api/GrpcErrors.hpp"
#include "perfboard/api/ProtoMapping.hpp"
#include "perfboard/kicad/BoardDowngrade.hpp"

#include <cstddef>
#include <exception>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace perfboard::api {

namespace {

namespace pb = engine::v2;

constexpr std::string_view k_kicadFormat = "kicad";

// What a request asks that the engine can't do, as a status; nothing when it can (no board needed to tell).
std::optional<grpc::Status> RefusedAsk(grpc::ServerContext& context, const pb::ExportRequest& request)
{
    if (request.formats().empty()) {
        return ErrorStatus(context, grpc::StatusCode::INVALID_ARGUMENT,
                           MakeErrorInfo(error_code::k_noFormat, "no format asked for",
                                         "ask for the format \"kicad\" (the only one built yet)"));
    }
    for (const std::string& format : request.formats()) {
        if (format != k_kicadFormat) {
            return ErrorStatus(context, grpc::StatusCode::UNIMPLEMENTED,
                               MakeErrorInfo(error_code::k_notImplemented,
                                             "the export format \"" + format + "\" is not built yet",
                                             "planned for M8c (demo); only \"kicad\" is built"));
        }
    }
    if (!request.fab_preset().empty()) {
        return ErrorStatus(context, grpc::StatusCode::INVALID_ARGUMENT,
                           MakeErrorInfo(error_code::k_unsupportedField, "fab_preset is not supported yet",
                                         "leave it empty: the \"kicad\" format has no preset (M8c)"));
    }
    if (request.kicad_target().empty() && request.accept_loss()) {
        return ErrorStatus(context, grpc::StatusCode::INVALID_ARGUMENT,
                           MakeErrorInfo(error_code::k_unsupportedField, "accept_loss without a kicad_target",
                                         "accept_loss is for files written for an older KiCad: name the "
                                         "kicad_target too, or leave accept_loss out"));
    }
    if (!request.kicad_target().empty() && !kernel::Session::IsKicadTarget(request.kicad_target())) {
        return ErrorStatus(context, grpc::StatusCode::INVALID_ARGUMENT,
                           MakeErrorInfo(error_code::k_unknownKicadTarget,
                                         "KiCad can't write files for \"" + request.kicad_target() + "\"",
                                         "ask for one of " + kernel::Session::KicadTargetNames() +
                                             ", or no kicad_target for the newest format only"));
    }
    return std::nullopt;
}

pb::KicadDowngrade::Outcome ToProto(const kicad::DowngradeOutcome outcome)
{
    switch (outcome) {
    case kicad::DowngradeOutcome::k_Written:
        return pb::KicadDowngrade::OUTCOME_WRITTEN;
    case kicad::DowngradeOutcome::k_RefusedLoss:
        return pb::KicadDowngrade::OUTCOME_REFUSED_LOSS;
    case kicad::DowngradeOutcome::k_RefusedBlocked:
        return pb::KicadDowngrade::OUTCOME_REFUSED_BLOCKED;
    case kicad::DowngradeOutcome::k_RefusedNoRule:
        return pb::KicadDowngrade::OUTCOME_REFUSED_NO_RULE;
    }
    return pb::KicadDowngrade::OUTCOME_UNSPECIFIED; // not reached: every outcome is handled above
}

pb::DowngradeChange::Kind ToProto(const kicad::DowngradeChangeKind kind)
{
    switch (kind) {
    case kicad::DowngradeChangeKind::k_Approximate:
        return pb::DowngradeChange::KIND_APPROXIMATE;
    case kicad::DowngradeChangeKind::k_LeaveOut:
        return pb::DowngradeChange::KIND_LEAVE_OUT;
    case kicad::DowngradeChangeKind::k_Block:
        return pb::DowngradeChange::KIND_BLOCK;
    }
    return pb::DowngradeChange::KIND_UNSPECIFIED; // not reached: every kind is handled above
}

void ToProto(kicad::Downgrade downgrade, pb::KicadDowngrade& out)
{
    out.set_target(downgrade.target.name);
    out.set_file_version(downgrade.target.boardFileVersion);
    out.set_outcome(ToProto(downgrade.outcome));
    for (kicad::ExportedFile& file : downgrade.files) {
        (*out.mutable_files())[file.name] = std::move(file.bytes);
    }
    for (kicad::DowngradeChange& change : downgrade.changes) {
        pb::DowngradeChange& made = *out.add_changes();
        made.set_kind(ToProto(change.kind));
        made.set_feature(std::move(change.feature));
        made.set_detail(std::move(change.detail));
        made.set_count(change.count);
    }
    out.set_reason(std::move(downgrade.reason));
    for (std::string& note : downgrade.notes) {
        out.add_notes(std::move(note));
    }
}

} // namespace

grpc::Status EngineService::Export(grpc::ServerContext* context, const pb::ExportRequest* request,
                                   pb::ExportResponse* response) noexcept
{
    try {
        if (std::optional<grpc::Status> refused = RefusedAsk(*context, *request)) {
            return *std::move(refused);
        }
        return OnBoard(*context, [&]() -> grpc::Status {
            if (IsSchematicSession(request->branch().session_id())) {
                return ExportSchematicOnBoard(*context, *request, *response); // M8b-T8
            }
            if (auto problem = CheckBranch(*context, request->branch())) {
                return *std::move(problem);
            }
            kernel::Session::KicadExport exported;
            // An export never edits the board, so a failed one leaves the session usable (as a failed
            // render). The older KiCad's board is made from the exported files, never from the session's.
            try {
                if (request->kicad_target().empty()) {
                    exported.files = m_session->ExportKicadFiles();
                } else {
                    exported =
                        m_session->ExportKicadFilesFor({request->kicad_target(), request->accept_loss()});
                    ToProto(std::move(exported.downgrade), *response->mutable_downgrade());
                }
            } catch (const std::exception& error) {
                response->Clear();
                return ErrorStatus(*context, grpc::StatusCode::INTERNAL,
                                   MakeErrorInfo(error_code::k_exportFailed, error.what(),
                                                 "the board is unchanged; try again"));
            }
            for (kicad::ExportedFile& file : exported.files) {
                (*response->mutable_files())[file.name] = std::move(file.bytes);
            }
            // the whole message, field tags included
            if (const std::size_t bytes = response->ByteSizeLong(); bytes > m_options.maxMessageBytes) {
                response->Clear();
                return ErrorStatus(
                    *context, grpc::StatusCode::RESOURCE_EXHAUSTED,
                    MakeErrorInfo(error_code::k_exportTooBig,
                                  "the files are " + std::to_string(bytes) + " bytes, over the message limit",
                                  "start the engine with a larger --max-message-mb"));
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
