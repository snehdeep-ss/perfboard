#include "perfboard/api/RenderMapping.hpp"

#include "perfboard/api/ClosestNames.hpp"

#include <cstdint>
#include <format>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::api {

namespace {

namespace pb = engine::v2;

// What was marked, as "; ..." parts of the summary, for each mark asked for.
std::string MarksSummary(const kernel::PictureCounts& counts, const kernel::PictureMarks& asked)
{
    std::string summary;
    if (!asked.highlightNets.empty()) {
        std::vector<std::string> nets;
        for (std::size_t i = 0; i < asked.highlightNets.size() && i < kicad::k_highlightColours.size(); ++i) {
            nets.push_back(
                std::format("{} ({})", asked.highlightNets[i], kicad::k_highlightColours.at(i).name));
        }
        summary += "; highlighted " + JoinNames(nets);
    }
    if (asked.annotateFindings) {
        // With a type KiCad stopped counting, the board's total is a floor.
        summary += std::format("; {} of {}{} DRC errors marked", counts.findingsMarked, counts.drcErrors,
                               counts.unmarkedTypes.empty() ? "" : " or more");
        if (counts.findingsMarked == kicad::BoardRenderer::k_maxFindingMarks) {
            summary += std::format(" (at most {} per picture)", kicad::BoardRenderer::k_maxFindingMarks);
        }
        if (!counts.unmarkedTypes.empty()) {
            summary += " (not marked: " + JoinNames(counts.unmarkedTypes) + ", KiCad stopped counting them)";
        }
        if (!counts.drcFailure.empty()) {
            summary += " (the DRC stopped early: " + counts.drcFailure + ")";
        }
    }
    if (asked.markDecoupling) {
        summary += std::format("; {} decoupling pairs: {} green (up to 3 mm), {} amber (up to 10 mm), {} red",
                               counts.pairsGreen + counts.pairsAmber + counts.pairsRed, counts.pairsGreen,
                               counts.pairsAmber, counts.pairsRed);
    }
    if (asked.markFixedParts) {
        summary += std::format("; {} fixed parts outlined ({} by a guess, dashed)", counts.fixedParts,
                               counts.fixedByGuess);
    }
    return summary;
}

} // namespace

kicad::RenderSpec ToRenderSpec(const pb::RenderRequest& in)
{
    kicad::RenderSpec spec;
    spec.format =
        in.format() == pb::RenderRequest::FORMAT_SVG ? kicad::ImageFormat::k_Svg : kicad::ImageFormat::k_Png;
    spec.layers.assign(in.layers().begin(), in.layers().end());
    if (in.has_region()) {
        spec.region = kicad::RenderBox{in.region().min().x_nm(), in.region().min().y_nm(),
                                       in.region().max().x_nm(), in.region().max().y_nm()};
    }
    spec.widthPx = in.width_px();
    return spec;
}

kernel::PictureMarks ToPictureMarks(const pb::RenderRequest& in)
{
    kernel::PictureMarks marks;
    marks.highlightNets.assign(in.highlight_nets().begin(), in.highlight_nets().end());
    marks.annotateFindings = in.annotate_findings();
    marks.markDecoupling = in.mark_decoupling();
    marks.markFixedParts = in.mark_fixed_parts();
    return marks;
}

pb::RenderResponse ToProto(kernel::Picture in, const kicad::ImageFormat format,
                           const kernel::PictureMarks& asked)
{
    pb::RenderResponse out;
    kicad::RenderedImage& image = in.image;
    const auto mm = [](const std::int64_t nm) { return static_cast<double>(nm) / 1e6; };
    const std::string size =
        format == kicad::ImageFormat::k_Svg
            ? std::string("SVG")
            : std::format("PNG {} x {} px, {} dpi", image.widthPx, image.heightPx, image.dpi);
    out.set_summary(std::format("{}; layers {}; region ({:.3f}, {:.3f}) to ({:.3f}, {:.3f}) mm{}", size,
                                JoinNames(image.layerNames), mm(image.region.minXNm), mm(image.region.minYNm),
                                mm(image.region.maxXNm), mm(image.region.maxYNm),
                                MarksSummary(in.counts, asked)));
    out.set_image(std::move(image.bytes));
    out.set_width_px(image.widthPx);
    out.set_height_px(image.heightPx);
    out.set_dpi(image.dpi);
    for (const int layer : image.layers) {
        out.add_layers(layer);
    }
    for (std::string& name : image.layerNames) {
        out.add_layer_names(std::move(name));
    }
    out.mutable_region()->mutable_min()->set_x_nm(image.region.minXNm);
    out.mutable_region()->mutable_min()->set_y_nm(image.region.minYNm);
    out.mutable_region()->mutable_max()->set_x_nm(image.region.maxXNm);
    out.mutable_region()->mutable_max()->set_y_nm(image.region.maxYNm);
    out.set_findings_marked(in.counts.findingsMarked);
    // The proto field is int32: far more than any board (KiCad stops counting each type at 499).
    out.set_drc_errors(static_cast<std::int32_t>(in.counts.drcErrors));
    return out;
}

std::string PoursSummary(const kernel::PourAge& pours)
{
    if (!pours.hasPours) {
        return {};
    }
    if (!pours.staleSince) {
        return std::format("; copper pours as filled at revision {} (fresh)", pours.filledAtRevision);
    }
    return std::format("; copper pours STALE since revision {} (filled at revision {}; parts moved since, a "
                       "route refills them)",
                       pours.staleSince.value(), pours.filledAtRevision);
}

} // namespace perfboard::api
