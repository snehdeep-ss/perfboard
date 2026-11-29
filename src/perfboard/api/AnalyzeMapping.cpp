#include "perfboard/api/AnalyzeMapping.hpp"

#include "perfboard/analysis/EstimateWords.hpp"
#include "perfboard/api/GrpcErrors.hpp"
#include "perfboard/api/ProtoMapping.hpp"
#include "perfboard/core/Units.hpp"

#include <algorithm>
#include <cstdint>
#include <format>
#include <string>
#include <utility>

namespace perfboard::api {

namespace {

namespace pb = engine::v2;

AnalyzeRefusal Refusal(const grpc::StatusCode status, const std::string_view code, std::string message,
                       std::string hint)
{
    return {status, MakeErrorInfo(code, std::move(message), std::move(hint))};
}

std::string KindName(const int kind)
{
    const std::string& name = pb::AnalysisKind_Name(kind);
    return name.empty() ? std::to_string(kind) : name;
}

// The kinds, each once, in the proto's number order (the kernel's enum has that order); or the first refusal.
std::variant<std::vector<kernel::AnalysisKind>, AnalyzeRefusal> ToKinds(const pb::AnalyzeRequest& in)
{
    if (in.kinds().empty()) {
        return Refusal(grpc::StatusCode::INVALID_ARGUMENT, error_code::k_noAnalysis,
                       "no analysis kind asked for", "ask for RETURN_PATH, LOOP_AREA or TOO_THIN");
    }
    std::vector<kernel::AnalysisKind> kinds;
    for (const int kind : in.kinds()) {
        switch (kind) {
        case pb::ANALYSIS_KIND_RETURN_PATH:
            kinds.push_back(kernel::AnalysisKind::k_ReturnPath);
            break;
        case pb::ANALYSIS_KIND_LOOP_AREA:
            kinds.push_back(kernel::AnalysisKind::k_PowerLoops);
            break;
        case pb::ANALYSIS_KIND_TOO_THIN:
            kinds.push_back(kernel::AnalysisKind::k_TooThin);
            break;
        default:
            return Refusal(grpc::StatusCode::UNIMPLEMENTED, error_code::k_unsupportedAnalysis,
                           "the analysis " + KindName(kind) + " is not built",
                           "ask for RETURN_PATH, LOOP_AREA or TOO_THIN: the analyses built so far");
        }
    }
    std::ranges::sort(kinds);
    kinds.erase(std::ranges::unique(kinds).begin(), kinds.end());
    return kinds;
}

calc::CitedNumber FromProto(const pb::CitedNumber& in)
{
    const pb::Source& source = in.source();
    return {in.value(), {source.kind(), source.title(), source.locator(), source.quote()}};
}

void ToProto(const calc::Source& in, pb::Source& out)
{
    out.set_kind(in.kind);
    out.set_title(in.title);
    out.set_locator(in.locator);
    out.set_quote(in.quote);
}

void AddWords(const analysis::EstimateWords& words, pb::AnalysisReport& out)
{
    out.set_estimate(std::string(words.estimate));
    out.set_limits_brief(std::string(words.limitsBrief));
    for (const std::string_view line : words.heuristics) {
        out.add_heuristics(std::string(line));
    }
    for (const std::string_view line : words.cantKnow) {
        out.add_cant_know(std::string(line));
    }
    for (const calc::Source& source : words.sources) {
        ToProto(source, *out.add_sources());
    }
}

std::string Mm(const std::int64_t nm)
{
    return std::format("{:.3f} mm", static_cast<double>(nm) / static_cast<double>(core::k_nmPerMm));
}

std::string Summary(const pb::PowerLoopsReport& loops)
{
    const auto measured =
        std::ranges::count_if(loops.hot_loops(), [](const pb::HotLoop& hot) { return hot.has_loop(); });
    return std::format(
        "power loops: {} switch nodes, {} hot loops with a length (total {}), {} decoupling loops (total {})",
        loops.hot_loops_size(), measured, Mm(loops.hot_loop_total_nm()), loops.decoupling_loops_size(),
        Mm(loops.decoupling_total_nm()));
}

std::string Summary(const pb::ReturnPathReport& path)
{
    std::string line = std::format(
        "return path: {} gaps ({} on likely fast nets), {} layer changes ({} on likely "
        "fast nets)",
        path.gap_count(), path.likely_fast_gaps(), path.layer_change_count(), path.likely_fast_changes());
    if (!path.slow_summary().empty()) {
        line += "; " + path.slow_summary();
    }
    return line;
}

std::string Summary(const pb::TooThinReport& thin)
{
    return std::format(
        "too thin: {} too thin, {} covered by their own copper (not judged), {} wide enough, {} not "
        "checked; {} nets with tracks have no current given (not checked)",
        thin.too_thin_count(), thin.covered_count(), thin.wide_enough_count(), thin.not_checked_count(),
        thin.nets_with_no_current_size());
}

pb::CheckScope ScopeOf(const analysis::AnalysisScope& scope)
{
    switch (scope.kind) {
    case analysis::AnalysisScope::Kind::k_Full:
        return pb::CHECK_SCOPE_FULL;
    case analysis::AnalysisScope::Kind::k_Region:
        return pb::CHECK_SCOPE_REGION;
    case analysis::AnalysisScope::Kind::k_Items:
        return pb::CHECK_SCOPE_ITEMS;
    }
    return pb::CHECK_SCOPE_UNSPECIFIED; // not reached: every kind is above
}

void AddScope(const analysis::AnalysisScope& scope, const model::Board& board, pb::AnalyzeResult& out)
{
    out.set_scope(ScopeOf(scope));
    const model::Design& design = board.GetDesignConst();
    std::vector<std::string> parts;
    parts.reserve(scope.parts.size());
    for (const std::uint32_t part : scope.parts) {
        parts.push_back(design.partNames[part]);
    }
    std::ranges::sort(parts);
    for (std::string& part : parts) {
        out.add_scope_parts(std::move(part));
    }
    std::vector<std::string> nets;
    nets.reserve(scope.nets.size());
    for (const std::uint32_t net : scope.nets) {
        nets.push_back(design.netNames[net]);
    }
    std::ranges::sort(nets);
    nets.erase(std::ranges::unique(nets).begin(), nets.end());
    for (std::string& net : nets) {
        out.add_scope_nets(std::move(net));
    }
}

void AddStackup(const kernel::AnalysisAnswer& answer, pb::AnalysisReport& report)
{
    report.set_stackup_assumed(answer.isStackupAssumed);
    report.set_stackup_why_assumed(answer.whyStackupAssumed);
}

} // namespace

std::variant<kernel::AnalysisAsk, AnalyzeRefusal> ToAnalysisAsk(const pb::AnalyzeRequest& in)
{
    if (in.include_heatmaps()) {
        return Refusal(grpc::StatusCode::INVALID_ARGUMENT, error_code::k_unsupportedField,
                       "heat maps are not made", "leave include_heatmaps unset");
    }
    auto kinds = ToKinds(in);
    if (auto* refusal = std::get_if<AnalyzeRefusal>(&kinds)) {
        return std::move(*refusal);
    }
    kernel::AnalysisAsk ask;
    ask.kinds = std::get<std::vector<kernel::AnalysisKind>>(std::move(kinds));
    switch (in.scope_case()) {
    case pb::AnalyzeRequest::kFull:
    case pb::AnalyzeRequest::SCOPE_NOT_SET:
        break;
    case pb::AnalyzeRequest::kRegion: {
        const pb::Box2& region = in.region();
        if (region.min().x_nm() > region.max().x_nm() || region.min().y_nm() > region.max().y_nm()) {
            return Refusal(grpc::StatusCode::INVALID_ARGUMENT, error_code::k_badRegion,
                           "the region's min is above its max", "give min as the smaller x and y, in nm");
        }
        ask.scope = kernel::AnalysisAsk::Scope::k_Region;
        ask.region = {{core::Nm(region.min().x_nm()), core::Nm(region.min().y_nm())},
                      {core::Nm(region.max().x_nm()), core::Nm(region.max().y_nm())}};
        break;
    }
    case pb::AnalyzeRequest::kItems:
        if (in.items().items().empty()) {
            return Refusal(grpc::StatusCode::INVALID_ARGUMENT, error_code::k_emptyQuery,
                           "the analysis's items scope names nothing",
                           "name parts or nets, or analyse the board");
        }
        ask.scope = kernel::AnalysisAsk::Scope::k_Items;
        for (const pb::ItemRef& ref : in.items().items()) {
            std::optional<kernel::ItemRef> item = ToKernel(ref);
            if (!item) {
                return Refusal(grpc::StatusCode::INVALID_ARGUMENT, error_code::k_emptyRef,
                               "an item of the analysis's scope has no reference", "set refdes, uuid or net");
            }
            ask.items.push_back(std::move(*item));
        }
        break;
    }
    for (const pb::NetCurrent& current : in.currents()) {
        ask.currents.push_back(
            {current.net(), FromProto(current.current_ma()), FromProto(current.temperature_rise_c())});
    }
    ask.shouldListSlow = in.list_slow_findings();
    return ask;
}

pb::AnalyzeResult ToProto(const kernel::AnalysisAnswer& answer, const kernel::AnalysisAsk& ask,
                          const model::Board& board, const model::Copper& copper)
{
    pb::AnalyzeResult out;
    out.set_revision(answer.revision);
    *out.mutable_pours() = ToProto(answer.pours);
    AddScope(answer.scope, board, out);
    std::string summary;
    const auto add = [&](const pb::AnalysisKind kind,
                         const analysis::EstimateWords& words) -> pb::AnalysisReport& {
        pb::AnalysisReport& report = *out.add_reports();
        report.set_kind(kind);
        AddWords(words, report);
        return report;
    };
    if (answer.returnPath) { // the proto's number order: RETURN_PATH, LOOP_AREA, TOO_THIN
        pb::AnalysisReport& report = add(pb::ANALYSIS_KIND_RETURN_PATH, analysis::ReturnPathWords());
        *report.mutable_return_path() = ToProto(*answer.returnPath, board, copper);
        report.set_summary(Summary(report.return_path()));
        report.set_fills_stale(answer.areFillsStale);
        AddStackup(answer, report);
        report.set_left_out_by_scope(static_cast<std::int32_t>(answer.returnPath->leftOut));
    }
    if (answer.powerLoops) { // pad centres only: no fills, no stackup
        pb::AnalysisReport& report = add(pb::ANALYSIS_KIND_LOOP_AREA, analysis::PowerLoopsWords());
        *report.mutable_power_loops() = ToProto(*answer.powerLoops, board);
        report.set_summary(Summary(report.power_loops()));
        report.set_left_out_by_scope(static_cast<std::int32_t>(answer.powerLoops->leftOut));
    }
    if (answer.tooThin) {
        pb::AnalysisReport& report = add(pb::ANALYSIS_KIND_TOO_THIN, analysis::TooThinWords());
        *report.mutable_too_thin() = ToProto(*answer.tooThin, ask.currents, board, copper);
        report.set_summary(Summary(report.too_thin()));
        report.set_fills_stale(answer.areFillsStale);
        AddStackup(answer, report);
        report.set_left_out_by_scope(static_cast<std::int32_t>(answer.tooThin->leftOut));
    }
    for (const pb::AnalysisReport& report : out.reports()) {
        summary += (summary.empty() ? "" : "; ") + report.summary();
    }
    out.set_summary(summary +
                    (summary.empty() ? "" : " (estimates from geometry: see each report's cant_know)"));
    return out;
}

} // namespace perfboard::api
