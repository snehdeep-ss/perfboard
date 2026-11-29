// BoardRenderer (D1-T3, D1-T15): pictures of a real board through KiCad's plotters, headless. The pictures
// themselves are checked against kicad-cli's by scripts/render-crosscheck.sh; here: what each kind of request
// gives, the marks on top (highlighted nets, findings, lines, outlines), that the board and its folder are
// untouched, that the scratch folder is cleaned up, and the refusals.
//
// License: GPL-3.0-or-later (links KiCad).

#include "perfboard/kicad/BoardRenderer.hpp"

#include "TestBoards.hpp"
#include "perfboard/core/EngineException.hpp"
#include "perfboard/kicad/BoardFingerprint.hpp"
#include "perfboard/kicad/BoardLoader.hpp"

#include <cstdint>
#include <filesystem>
#include <gtest/gtest.h>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace {

using perfboard::core::EngineException;
using perfboard::core::ErrorCode;
using perfboard::kicad::BoardLoader;
using perfboard::kicad::BoardRenderer;
using perfboard::kicad::FindingMark;
using perfboard::kicad::ImageFormat;
using perfboard::kicad::LineColour;
using perfboard::kicad::RenderBox;
using perfboard::kicad::RenderedImage;
using perfboard::kicad::RenderSpec;

constexpr int k_fCu = 0;
constexpr int k_in1Cu = 4;

class BoardRendererTest : public ::testing::Test
{
protected:
    BoardRendererTest()
        : m_loaded(perfboard::test_boards::FindTestBoard("ecc83-pp").path), m_renderer(m_loaded.GetBoard())
    {
    }

    [[nodiscard]] BoardLoader& Loaded() { return m_loaded; }
    [[nodiscard]] BoardRenderer& Renderer() { return m_renderer; }

private:
    BoardLoader m_loaded;
    BoardRenderer m_renderer;
};

// A spec with the fields given and the others at their defaults.
RenderSpec Spec(const ImageFormat format, std::vector<int> layers = {},
                std::optional<RenderBox> region = std::nullopt, const std::int32_t widthPx = 0,
                const bool isKicadPage = false)
{
    RenderSpec spec;
    spec.format = format;
    spec.layers = std::move(layers);
    spec.region = region;
    spec.widthPx = widthPx;
    spec.isKicadPage = isKicadPage;
    return spec;
}

ErrorCode CodeOf(BoardRenderer& renderer, const RenderSpec& spec)
{
    try {
        static_cast<void>(renderer.Render(spec));
    } catch (const EngineException& error) {
        return error.GetCode();
    }
    return ErrorCode::k_Ok;
}

TEST_F(BoardRendererTest, EachKindOfPictureLeavesTheBoardAndTheScratchFolderAsTheyWere)
{
    const perfboard::kicad::BoardFingerprint before =
        perfboard::kicad::ComputeBoardFingerprint(Loaded().GetBoard());
    const RenderedImage png = Renderer().Render(Spec(ImageFormat::k_Png));
    EXPECT_TRUE(png.bytes.starts_with("\x89PNG"));
    EXPECT_NEAR(png.widthPx, BoardRenderer::k_defaultWidthPx, 5); // a whole number of dpi
    EXPECT_GT(png.heightPx, 0);
    EXPECT_EQ(png.layerNames.size(), 4U); // F.Cu, B.Cu, F.Silkscreen, Edge.Cuts
    EXPECT_LT(png.region.minXNm, png.region.maxXNm);

    const RenderedImage svg = Renderer().Render(Spec(ImageFormat::k_Svg));
    EXPECT_TRUE(svg.bytes.starts_with("<?xml"));
    EXPECT_EQ(svg.bytes.find(" date "), std::string::npos); // KiCad's date taken out of the title
    EXPECT_EQ(svg.widthPx, 0);
    EXPECT_EQ(svg.region, png.region); // the same default view

    const RenderedImage layer = Renderer().Render(Spec(ImageFormat::k_Png, {k_fCu}, std::nullopt, 400));
    ASSERT_EQ(layer.layers.size(), 1U);
    EXPECT_EQ(layer.layers[0], k_fCu);
    EXPECT_NEAR(layer.widthPx, 400, 5);

    const RenderBox square{png.region.minXNm, png.region.minYNm, png.region.minXNm + 10'000'000,
                           png.region.minYNm + 10'000'000};
    const RenderedImage region = Renderer().Render(Spec(ImageFormat::k_Png, {}, square, 500));
    EXPECT_EQ(region.region, square);
    EXPECT_EQ(region.widthPx, region.heightPx); // a square region, a square picture

    const RenderedImage page = Renderer().Render(Spec(ImageFormat::k_Png, {}, std::nullopt, 0, true));
    EXPECT_EQ(page.dpi, 300); // kicad-cli's default

    EXPECT_EQ(Renderer().Render(Spec(ImageFormat::k_Png)).bytes, png.bytes); // the same bytes again
    EXPECT_EQ(perfboard::kicad::ComputeBoardFingerprint(Loaded().GetBoard()), before);
    const std::filesystem::path scratch = BoardRenderer::ScratchRoot();
    EXPECT_TRUE(!std::filesystem::exists(scratch) || std::filesystem::is_empty(scratch));
}

bool IsScratchEmpty()
{
    const std::filesystem::path scratch = BoardRenderer::ScratchRoot();
    return !std::filesystem::exists(scratch) || std::filesystem::is_empty(scratch);
}

// D1-T15: a highlighted net, a line, an outline and findings (3 inside the picture, 1 outside) change the
// picture, come out the same again, and count only the findings drawn, at most k_maxFindingMarks.
TEST_F(BoardRendererTest, MarksAreDrawnOnTopAndCounted)
{
    const perfboard::kicad::BoardFingerprint before =
        perfboard::kicad::ComputeBoardFingerprint(Loaded().GetBoard());
    const RenderedImage plain = Renderer().Render(Spec(ImageFormat::k_Png));
    const RenderBox& box = plain.region;
    const std::int64_t x = (box.minXNm + box.maxXNm) / 2;
    const std::int64_t y = (box.minYNm + box.maxYNm) / 2;

    RenderSpec highlight = Spec(ImageFormat::k_Png);
    highlight.marks.highlightNets = {"GND"};
    const RenderedImage highlighted = Renderer().Render(highlight);
    EXPECT_NE(highlighted.bytes, plain.bytes);
    EXPECT_EQ(highlighted.findingsMarked, 0);

    RenderSpec marked = highlight;
    marked.marks.lines = {{{box.minXNm, box.minYNm}, {x, y}, LineColour::k_Amber, true}};
    marked.marks.outlines = {{{{x, y}, {x + 2'000'000, y}, {x + 2'000'000, y + 2'000'000}}, false}};
    marked.marks.findings = {FindingMark{{x, y}, "clearance"}, FindingMark{{x + 100'000, y}, "clearance"},
                             FindingMark{{x, y + 5'000'000}, "hole_clearance"},
                             FindingMark{{box.maxXNm + 1, y}, "outside"}};
    const RenderedImage picture = Renderer().Render(marked);
    EXPECT_NE(picture.bytes, highlighted.bytes);
    EXPECT_EQ(picture.findingsMarked, 3);
    EXPECT_EQ(Renderer().Render(marked).bytes, picture.bytes);
    marked.format = ImageFormat::k_Svg;
    EXPECT_EQ(Renderer().Render(marked).findingsMarked, 3);

    // The dimmed theme was a copy: KiCad's own theme, and so the plain picture, are as before.
    EXPECT_EQ(Renderer().Render(Spec(ImageFormat::k_Png)).bytes, plain.bytes);

    RenderSpec many = Spec(ImageFormat::k_Png);
    many.marks.findings.assign(150, FindingMark{{x, y}, "clearance"});
    EXPECT_EQ(Renderer().Render(many).findingsMarked, BoardRenderer::k_maxFindingMarks);
    EXPECT_EQ(perfboard::kicad::ComputeBoardFingerprint(Loaded().GetBoard()), before);
    EXPECT_TRUE(IsScratchEmpty());
}

TEST_F(BoardRendererTest, BadMarksAreRefused)
{
    RenderSpec unknown = Spec(ImageFormat::k_Png);
    unknown.marks.highlightNets = {"GND", "VCC"};
    EXPECT_EQ(CodeOf(Renderer(), unknown), ErrorCode::k_InvalidArgument);
    RenderSpec twice = Spec(ImageFormat::k_Png);
    twice.marks.highlightNets = {"GND", "GND"};
    EXPECT_EQ(CodeOf(Renderer(), twice), ErrorCode::k_InvalidArgument);
    RenderSpec tooMany = Spec(ImageFormat::k_Png);
    tooMany.marks.highlightNets.assign(BoardRenderer::k_maxHighlightNets + 1, "GND");
    EXPECT_EQ(CodeOf(Renderer(), tooMany), ErrorCode::k_InvalidArgument);
    RenderSpec page = Spec(ImageFormat::k_Png, {}, std::nullopt, 0, true);
    page.marks.findings = {FindingMark{{0, 0}, "clearance"}};
    EXPECT_EQ(CodeOf(Renderer(), page), ErrorCode::k_InvalidArgument);
    EXPECT_TRUE(IsScratchEmpty());
}

TEST_F(BoardRendererTest, BadRequestsAreRefusedAndLeaveNoScratchFiles)
{
    EXPECT_EQ(CodeOf(Renderer(), Spec(ImageFormat::k_Png, {k_in1Cu})),
              ErrorCode::k_InvalidArgument); // 2 copper layers
    EXPECT_EQ(CodeOf(Renderer(), Spec(ImageFormat::k_Png, {-1})), ErrorCode::k_InvalidArgument);
    EXPECT_EQ(CodeOf(Renderer(), Spec(ImageFormat::k_Png, {}, RenderBox{5, 5, 5, 9})),
              ErrorCode::k_InvalidArgument);
    EXPECT_EQ(CodeOf(Renderer(), Spec(ImageFormat::k_Png, {}, std::nullopt, BoardRenderer::k_maxWidthPx + 1)),
              ErrorCode::k_InvalidArgument);
    // 1 mm wide and 1 m tall: taller than k_maxHeightPx at any width.
    EXPECT_EQ(
        CodeOf(Renderer(), Spec(ImageFormat::k_Png, {}, RenderBox{0, 0, 1'000'000, 1'000'000'000}, 100)),
        ErrorCode::k_InvalidArgument);
    EXPECT_EQ(CodeOf(Renderer(), Spec(ImageFormat::k_Svg, {}, std::nullopt, 0, true)),
              ErrorCode::k_InvalidArgument);
    const std::filesystem::path scratch = BoardRenderer::ScratchRoot();
    EXPECT_TRUE(!std::filesystem::exists(scratch) || std::filesystem::is_empty(scratch));
}

} // namespace
