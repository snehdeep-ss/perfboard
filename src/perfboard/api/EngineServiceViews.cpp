// EngineService's views: Query (the AI views, M3-T8/T9, M4-T10) and Render (D1-T3). RunDrc is in
// EngineServiceDrc.cpp.

#include "perfboard/api/AiViews.hpp"
#include "perfboard/api/ClosestNames.hpp"
#include "perfboard/api/EngineService.hpp"
#include "perfboard/api/GrpcErrors.hpp"
#include "perfboard/api/ProtoMapping.hpp"
#include "perfboard/api/RenderMapping.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/BoardRenderer.hpp"

#include <algorithm>
#include <array>
#include <exception>
#include <format>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::api {

namespace {

namespace pb = engine::v2;

// How many of the board's net names an UNKNOWN_NET hint offers.
constexpr std::size_t k_closestNets = 3;

// UNKNOWN_NET for `name`, with the board's closest net names as the hint (D1-T15).
grpc::Status UnknownNet(grpc::ServerContext& context, const std::string& name, const model::Board& board)
{
    return ErrorStatus(context, grpc::StatusCode::NOT_FOUND,
                       MakeErrorInfo(error_code::k_unknownNet, "no net named '" + name + "'",
                                     UnknownNetHint(name, board.GetDesignConst().netNames, k_closestNets)));
}

// B848: AMBIGUOUS_NET when `name` is how two or more nets read and none is named exactly so; nothing else.
std::optional<grpc::Status> RefuseAmbiguousNet(grpc::ServerContext& context, const std::string& name,
                                               const model::Board& board)
{
    const std::vector<std::string> nets = NetsReadingAs(board.GetDesignConst().netNames, name);
    if (nets.size() < 2) {
        return std::nullopt;
    }
    return ErrorStatus(context, grpc::StatusCode::INVALID_ARGUMENT,
                       MakeErrorInfo(error_code::k_ambiguousNet, AmbiguousNetMessage(name, nets),
                                     std::string(k_ambiguousNetHint)));
}

// B848: RefuseAmbiguousNet for each net an items query names.
std::optional<grpc::Status> RefuseAmbiguousNets(grpc::ServerContext& context, const pb::ItemSet& items,
                                                const model::Board& board)
{
    for (const pb::ItemRef& ref : items.items()) {
        if (ref.ref_case() == pb::ItemRef::kNet) {
            if (auto refused = RefuseAmbiguousNet(context, ref.net(), board)) {
                return refused;
            }
        }
    }
    return std::nullopt;
}

// A problem with a Query or Render request found before it reaches the board thread.
struct QueryProblem
{
    grpc::StatusCode code;
    kernel::ErrorInfo error;
};

std::optional<QueryProblem> CheckItemQuery(const pb::ItemSet& items)
{
    if (items.items().empty()) {
        return QueryProblem{
            grpc::StatusCode::INVALID_ARGUMENT,
            MakeErrorInfo(error_code::k_emptyQuery, "the items query names no item", "name at least one")};
    }
    for (const pb::ItemRef& ref : items.items()) {
        if (ref.ref_case() == pb::ItemRef::REF_NOT_SET) {
            return QueryProblem{grpc::StatusCode::INVALID_ARGUMENT,
                                MakeErrorInfo(error_code::k_emptyRef, "an item has no reference",
                                              "set refdes, uuid, net, group or region")};
        }
    }
    return std::nullopt;
}

// Checks a Query request without the board: the kinds M3 answers (items, region, net, unrouted) and their
// fields.
std::optional<QueryProblem> CheckQuery(const pb::QueryRequest& request)
{
    if (request.max_items() < 0) {
        return QueryProblem{
            grpc::StatusCode::INVALID_ARGUMENT,
            MakeErrorInfo(error_code::k_badMaxItems, "max_items is negative",
                          std::format("use 0 for the default ({}) or a positive cap", k_defaultMaxItems))};
    }
    switch (request.q_case()) {
    case pb::QueryRequest::kItems:
        return CheckItemQuery(request.items());
    case pb::QueryRequest::kRegion:
        if (request.region().min().x_nm() > request.region().max().x_nm() ||
            request.region().min().y_nm() > request.region().max().y_nm()) {
            return QueryProblem{grpc::StatusCode::INVALID_ARGUMENT,
                                MakeErrorInfo(error_code::k_badRegion, "the region's min is above its max",
                                              "give min as the smaller x and y")};
        }
        return std::nullopt;
    case pb::QueryRequest::kNet:
        if (request.net().empty()) {
            return QueryProblem{
                grpc::StatusCode::INVALID_ARGUMENT,
                MakeErrorInfo(error_code::k_emptyQuery, "the net query names no net", "give a net name")};
        }
        return std::nullopt;
    case pb::QueryRequest::kUnrouted:
    case pb::QueryRequest::kRegions:
    case pb::QueryRequest::kDecoupling:
        return std::nullopt;
    case pb::QueryRequest::kConstraints:
        return QueryProblem{
            grpc::StatusCode::UNIMPLEMENTED,
            MakeErrorInfo(error_code::k_unsupportedQuery, "the constraints query is not supported yet",
                          "it comes with AddConstraint (M5/M6); for rule areas, groups and sheets, "
                          "use the regions query")};
    case pb::QueryRequest::kSheet: // M8b-T8: a schematic session's (EngineServiceSchematic.cpp)
        return std::nullopt;
    case pb::QueryRequest::Q_NOT_SET:
        break;
    }
    return QueryProblem{grpc::StatusCode::INVALID_ARGUMENT,
                        MakeErrorInfo(error_code::k_emptyQuery, "no query kind is set",
                                      "set items, region, net, unrouted, regions or decoupling; on a "
                                      "schematic session, sheet")};
}

// D1-T15: at most k_maxHighlightNets highlighted nets, each named once (the names are checked on the board).
std::optional<QueryProblem> CheckHighlightNets(const pb::RenderRequest& request)
{
    if (const auto& nets = request.highlight_nets();
        static_cast<std::size_t>(nets.size()) > kicad::BoardRenderer::k_maxHighlightNets) {
        return QueryProblem{grpc::StatusCode::INVALID_ARGUMENT,
                            MakeErrorInfo(error_code::k_badRender,
                                          std::format("{} highlighted nets", nets.size()),
                                          std::format("at most {}, one colour each",
                                                      kicad::BoardRenderer::k_maxHighlightNets))};
    }
    for (int i = 0; i < request.highlight_nets_size(); ++i) {
        const std::string& net = request.highlight_nets(i);
        const auto first = std::find(request.highlight_nets().begin(), request.highlight_nets().end(), net);
        if (net.empty() || first != request.highlight_nets().begin() + i) {
            return QueryProblem{grpc::StatusCode::INVALID_ARGUMENT,
                                MakeErrorInfo(error_code::k_badRender,
                                              net.empty() ? "a highlighted net has no name"
                                                          : "the net '" + net + "' is highlighted twice",
                                              "name each net once, as KiCad shows it")};
        }
    }
    return std::nullopt;
}

// Checks a Render request without the board (D1-T3): the board view only, PNG or SVG, the highlighted nets
// (D1-T15: at most 8, named, each once), the region and the width. Layers and net names are checked on the
// board (only it knows them).
std::optional<QueryProblem> CheckRender(const pb::RenderRequest& request)
{
    switch (request.view()) {
    case pb::RenderRequest::VIEW_UNSPECIFIED:
    case pb::RenderRequest::VIEW_BOARD:
        break;
    case pb::RenderRequest::VIEW_SCHEMATIC: // M8b-T8: checked with the schematic session's own rules
        if (request.width_px() < 0 || request.width_px() > kicad::BoardRenderer::k_maxWidthPx) {
            return QueryProblem{grpc::StatusCode::INVALID_ARGUMENT,
                                MakeErrorInfo(error_code::k_badWidth,
                                              std::format("width_px {} is out of range", request.width_px()),
                                              std::format("use 0 for the default ({} px) or 1-{}",
                                                          kicad::BoardRenderer::k_defaultWidthPx,
                                                          kicad::BoardRenderer::k_maxWidthPx))};
        }
        return std::nullopt;
    case pb::RenderRequest::VIEW_BOARD_3D:
        return QueryProblem{grpc::StatusCode::UNIMPLEMENTED,
                            MakeErrorInfo(error_code::k_unsupportedView, "3D pictures are not planned yet",
                                          "use VIEW_BOARD")};
    default:
        return QueryProblem{
            grpc::StatusCode::INVALID_ARGUMENT,
            MakeErrorInfo(error_code::k_badEnum, "view is not a View value", "use VIEW_BOARD")};
    }
    if (request.format() != pb::RenderRequest::FORMAT_UNSPECIFIED &&
        request.format() != pb::RenderRequest::FORMAT_PNG &&
        request.format() != pb::RenderRequest::FORMAT_SVG) {
        return QueryProblem{grpc::StatusCode::INVALID_ARGUMENT,
                            MakeErrorInfo(error_code::k_badEnum, "format is not a Format value",
                                          "use FORMAT_PNG or FORMAT_SVG")};
    }
    if (auto problem = CheckHighlightNets(request)) {
        return problem;
    }
    if (!request.sheet().empty()) {
        return QueryProblem{grpc::StatusCode::INVALID_ARGUMENT,
                            MakeErrorInfo(error_code::k_unsupportedField,
                                          "sheet is for a schematic picture (VIEW_SCHEMATIC)",
                                          "leave sheet unset for a board picture")};
    }
    if (request.has_region() && (request.region().min().x_nm() >= request.region().max().x_nm() ||
                                 request.region().min().y_nm() >= request.region().max().y_nm())) {
        return QueryProblem{grpc::StatusCode::INVALID_ARGUMENT,
                            MakeErrorInfo(error_code::k_badRegion,
                                          "the region is empty: its min isn't below its max",
                                          "give min as the smaller x and y, in nm")};
    }
    if (request.width_px() < 0 || request.width_px() > kicad::BoardRenderer::k_maxWidthPx) {
        return QueryProblem{grpc::StatusCode::INVALID_ARGUMENT,
                            MakeErrorInfo(error_code::k_badWidth,
                                          std::format("width_px {} is out of range", request.width_px()),
                                          std::format("use 0 for the default ({} px) or 1-{}",
                                                      kicad::BoardRenderer::k_defaultWidthPx,
                                                      kicad::BoardRenderer::k_maxWidthPx))};
    }
    return std::nullopt;
}

} // namespace

grpc::Status EngineService::Query(grpc::ServerContext* context, const pb::QueryRequest* request,
                                  pb::QueryResponse* response) noexcept
{
    try {
        if (const std::optional<QueryProblem> problem = CheckQuery(*request)) {
            return ErrorStatus(*context, problem->code, problem->error);
        }
        return OnBoard(*context, [&]() -> grpc::Status {
            if (request->q_case() == pb::QueryRequest::kSheet) {
                return QuerySheetOnBoard(*context, *request, *response); // M8b-T8
            }
            if (auto problem = CheckBranch(*context, request->branch())) {
                return *std::move(problem);
            }
            ViewAnswer answer;
            if (request->q_case() == pb::QueryRequest::kNet) {
                if (auto refused = RefuseAmbiguousNet(*context, request->net(), m_session->GetModelConst())) {
                    return *std::move(refused);
                }
                const std::optional<kicad::NetView> net = m_session->ViewNet(BoardNetName(
                    m_session->GetModelConst().GetDesignConst().netNames, request->net())); // B837
                if (!net) {
                    return UnknownNet(*context, request->net(), m_session->GetModelConst());
                }
                answer = ViewNet(*net, m_session->GetModelConst(), request->max_items());
            } else if (request->q_case() == pb::QueryRequest::kUnrouted) {
                answer =
                    ViewUnrouted(m_session->ViewUnrouted(), m_session->GetModelConst(), request->max_items());
            } else if (request->q_case() == pb::QueryRequest::kRegions) {
                answer = ViewRegions(m_session->GetModelConst(), request->max_items());
            } else if (request->q_case() == pb::QueryRequest::kDecoupling) {
                answer = ViewDecoupling(m_session->GetModelConst(), m_session->GetModelAsOpenedConst(),
                                        request->max_items());
            } else {
                if (auto refused =
                        RefuseAmbiguousNets(*context, request->items(), m_session->GetModelConst())) {
                    return *std::move(refused);
                }
                answer = ViewFootprints(m_session->ViewFootprints(), m_session->GetModelConst(), *request);
            }
            response->set_items_json(std::move(answer.itemsJson));
            response->set_summary(std::move(answer.summary));
            if (const std::size_t bytes = response->ByteSizeLong(); bytes > m_options.maxMessageBytes) {
                response->Clear();
                return ErrorStatus(
                    *context, grpc::StatusCode::RESOURCE_EXHAUSTED,
                    MakeErrorInfo(error_code::k_viewTooBig,
                                  "the view is " + std::to_string(bytes) + " bytes, over the message limit",
                                  "set a smaller max_items"));
            }
            return grpc::Status::OK;
        });
    } catch (const std::exception& error) {
        return {grpc::StatusCode::INTERNAL, std::string("internal error: ") + error.what()};
    } catch (...) {
        return {grpc::StatusCode::INTERNAL, "internal error"};
    }
}

grpc::Status EngineService::Render(grpc::ServerContext* context, const pb::RenderRequest* request,
                                   pb::RenderResponse* response) noexcept
{
    try {
        if (const std::optional<QueryProblem> problem = CheckRender(*request)) {
            return ErrorStatus(*context, problem->code, problem->error);
        }
        if (request->view() == pb::RenderRequest::VIEW_SCHEMATIC) { // M8b-T8
            return OnBoard(*context, [&]() { return RenderSheetOnBoard(*context, *request, *response); });
        }
        const kicad::RenderSpec spec = ToRenderSpec(*request);
        kernel::PictureMarks marks = ToPictureMarks(*request);
        return OnBoard(*context, [&]() -> grpc::Status {
            if (auto problem = CheckBranch(*context, request->branch())) {
                return *std::move(problem);
            }
            const std::vector<std::string>& netNames = m_session->GetModelConst().GetDesignConst().netNames;
            for (std::string& net : marks.highlightNets) {
                if (auto refused = RefuseAmbiguousNet(*context, net, m_session->GetModelConst())) {
                    return *std::move(refused);
                }
                net = BoardNetName(netNames, net); // B837: either form of the name
                if (std::ranges::find(netNames, net) == netNames.end()) {
                    return UnknownNet(*context, net, m_session->GetModelConst());
                }
            }
            kernel::Picture picture;
            // A render never edits the board, so a failed one leaves the session usable.
            try {
                picture = m_session->Render(spec, marks);
            } catch (const core::EngineException& error) {
                if (error.GetCode() == core::ErrorCode::k_InvalidArgument) {
                    return ErrorStatus(
                        *context, grpc::StatusCode::INVALID_ARGUMENT,
                        MakeErrorInfo(error_code::k_badRender, error.what(),
                                      "pick layers the board has, or a smaller width or region"));
                }
                return ErrorStatus(
                    *context, grpc::StatusCode::INTERNAL,
                    MakeErrorInfo(error_code::k_renderFailed, error.what(),
                                  "try again; the board is unchanged (a render never edits it)"));
            }
            *response = ToProto(std::move(picture), spec.format, marks);
            response->set_summary(response->summary() + PoursSummary(m_session->GetPourAgeConst())); // M5-T9
            if (const std::size_t bytes = response->ByteSizeLong(); bytes > m_options.maxMessageBytes) {
                response->Clear();
                return ErrorStatus(*context, grpc::StatusCode::RESOURCE_EXHAUSTED,
                                   MakeErrorInfo(error_code::k_imageTooBig,
                                                 "the picture is " + std::to_string(bytes) +
                                                     " bytes, over the message limit",
                                                 "ask for a smaller width_px or region, or fewer layers"));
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
