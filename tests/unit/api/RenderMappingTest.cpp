// api::RenderMapping (D1-T3, D1-T15): the request into the renderer's spec and the Session's marks, the
// picture back into the response with a summary of what was marked. Links no KiCad.

#include "perfboard/api/RenderMapping.hpp"

#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <vector>

namespace {

namespace pb = perfboard::engine::v2;
namespace kernel = perfboard::kernel;
using perfboard::api::ToPictureMarks;
using perfboard::api::ToProto;
using perfboard::api::ToRenderSpec;

TEST(RenderMappingTest, TheRequestBecomesTheRenderersSpec)
{
    pb::RenderRequest request;
    perfboard::kicad::RenderSpec spec = ToRenderSpec(request);
    EXPECT_EQ(spec.format, perfboard::kicad::ImageFormat::k_Png); // unset: PNG
    EXPECT_TRUE(spec.layers.empty());
    EXPECT_FALSE(spec.region.has_value()); // unset: the default view
    EXPECT_EQ(spec.widthPx, 0);
    EXPECT_FALSE(spec.isKicadPage);

    request.set_format(pb::RenderRequest::FORMAT_SVG);
    request.add_layers(0);
    request.add_layers(25);
    request.set_width_px(800);
    request.mutable_region()->mutable_min()->set_x_nm(-5);
    request.mutable_region()->mutable_min()->set_y_nm(1);
    request.mutable_region()->mutable_max()->set_x_nm(7);
    request.mutable_region()->mutable_max()->set_y_nm(9);
    spec = ToRenderSpec(request);
    EXPECT_EQ(spec.format, perfboard::kicad::ImageFormat::k_Svg);
    EXPECT_EQ(spec.layers, (std::vector<int>{0, 25}));
    EXPECT_EQ(spec.widthPx, 800);
    EXPECT_EQ(spec.region, std::optional(perfboard::kicad::RenderBox{-5, 1, 7, 9}));
}

// D1-T15: each switch on its own; the nets in the order asked.
TEST(RenderMappingTest, TheRequestSaysWhatToMark)
{
    pb::RenderRequest request;
    kernel::PictureMarks marks = ToPictureMarks(request);
    EXPECT_TRUE(marks.highlightNets.empty());
    EXPECT_FALSE(marks.annotateFindings || marks.markDecoupling || marks.markFixedParts);

    request.add_highlight_nets("GND");
    request.add_highlight_nets("/SDA");
    request.set_mark_decoupling(true);
    marks = ToPictureMarks(request);
    EXPECT_EQ(marks.highlightNets, (std::vector<std::string>{"GND", "/SDA"}));
    EXPECT_FALSE(marks.annotateFindings);
    EXPECT_TRUE(marks.markDecoupling);
    EXPECT_FALSE(marks.markFixedParts);
    request.set_annotate_findings(true);
    request.set_mark_fixed_parts(true);
    marks = ToPictureMarks(request);
    EXPECT_TRUE(marks.annotateFindings && marks.markFixedParts);
}

kernel::Picture APicture()
{
    kernel::Picture picture;
    picture.image.bytes = "png bytes";
    picture.image.widthPx = 1600;
    picture.image.heightPx = 1200;
    picture.image.dpi = 400;
    picture.image.layers = {0, 25};
    picture.image.layerNames = {"F.Cu", "Edge.Cuts"};
    picture.image.region = {100'000'000, 50'000'000, 201'600'000, 126'200'000};
    return picture;
}

TEST(RenderMappingTest, ThePictureComesBackWithWhatItShowsAndASummary)
{
    const pb::RenderResponse png = ToProto(APicture(), perfboard::kicad::ImageFormat::k_Png, {});
    EXPECT_EQ(png.image(), "png bytes");
    EXPECT_EQ(png.width_px(), 1600);
    EXPECT_EQ(png.height_px(), 1200);
    EXPECT_EQ(png.dpi(), 400);
    EXPECT_EQ(png.layers_size(), 2);
    EXPECT_EQ(png.layer_names(1), "Edge.Cuts");
    EXPECT_EQ(png.region().max().y_nm(), 126'200'000);
    EXPECT_EQ(png.summary(),
              "PNG 1600 x 1200 px, 400 dpi; layers F.Cu, Edge.Cuts; region (100.000, 50.000) to "
              "(201.600, 126.200) mm");
    kernel::Picture svg = APicture();
    svg.image.widthPx = 0;
    svg.image.heightPx = 0;
    svg.image.dpi = 0;
    EXPECT_TRUE(
        ToProto(svg, perfboard::kicad::ImageFormat::k_Svg, {}).summary().starts_with("SVG; layers F.Cu"));
}

// D1-T15: the summary names each mark asked for, with its counts.
TEST(RenderMappingTest, TheSummarySaysWhatWasMarked)
{
    kernel::Picture picture = APicture();
    picture.counts.drcErrors = 228;
    picture.counts.findingsMarked = 29;
    picture.counts.unmarkedTypes = {"drill_out_of_range"};
    picture.counts.pairsGreen = 9;
    picture.counts.pairsAmber = 4;
    picture.counts.pairsRed = 1;
    picture.counts.fixedParts = 28;
    picture.counts.fixedByGuess = 20;
    const kernel::PictureMarks asked{{"GND", "/SDA"}, true, true, true};
    const pb::RenderResponse response = ToProto(picture, perfboard::kicad::ImageFormat::k_Png, asked);
    EXPECT_TRUE(response.summary().ends_with(
        "; highlighted GND (yellow), /SDA (cyan); 29 of 228 or more DRC errors marked (not marked: "
        "drill_out_of_range, KiCad stopped counting them); 14 decoupling pairs: 9 green (up to 3 mm), 4 "
        "amber (up to 10 mm), 1 red; 28 fixed "
        "parts outlined (20 by a guess, dashed)"))
        << response.summary();
    EXPECT_EQ(response.findings_marked(), 29);
    EXPECT_EQ(response.drc_errors(), 228);
    // The cap of 100 is named when it was reached.
    picture.counts.findingsMarked = 100;
    picture.counts.unmarkedTypes.clear();
    EXPECT_NE(ToProto(picture, perfboard::kicad::ImageFormat::k_Png, asked)
                  .summary()
                  .find("100 of 228 DRC errors marked (at most 100 per picture)"),
              std::string::npos);
    // Only what was asked for.
    EXPECT_EQ(ToProto(picture, perfboard::kicad::ImageFormat::k_Png, {{}, false, true, false})
                  .summary()
                  .find("DRC"),
              std::string::npos);
}

} // namespace

// M5-T9 (B117): a picture's summary says how old the pours it shows are, and nothing on a board with none.
TEST(RenderMappingTest, TheSummarySaysHowOldThePoursAre)
{
    using perfboard::kernel::PourAge;
    EXPECT_EQ(perfboard::api::PoursSummary(PourAge{}), "");
    EXPECT_EQ(perfboard::api::PoursSummary(
                  PourAge{.hasPours = true, .filledAtRevision = 4, .staleSince = std::nullopt}),
              "; copper pours as filled at revision 4 (fresh)");
    EXPECT_EQ(
        perfboard::api::PoursSummary(PourAge{.hasPours = true, .filledAtRevision = 0, .staleSince = 2}),
        "; copper pours STALE since revision 2 (filled at revision 0; parts moved since, a route refills "
        "them)");
}
