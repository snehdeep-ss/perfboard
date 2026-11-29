// calc TrackWidth (SK-T6): Brooks and Adam's calculator's examples reproduced (p. 33: a 100 mil, 2 oz track
// at 10 A rises 39.97 °C on an outer layer and 33.22 °C on an inner one), the width solved back from a rise
// and rounded up, the warnings, and the refusals in the contract's order.

#include "perfboard/calc/TrackWidth.hpp"

#include "CalcTestSupport.hpp"
#include "perfboard/calc/MethodSources.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <gtest/gtest.h>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using perfboard::calc::CalculateTrackWidth;
using perfboard::calc::CitedLength;
using perfboard::calc::CitedNumber;
using perfboard::calc::k_brooksAdamTitle;
using perfboard::calc::RefusalCode;
using perfboard::calc::Source;
using perfboard::calc::TrackWidthRequest;
using perfboard::calc::TrackWidthResult;
using perfboard::calc::test_support::AnswerOf;
using perfboard::calc::test_support::ExpectEveryOutputHasItsWorking;
using perfboard::calc::test_support::Ours;
using perfboard::calc::test_support::RefusalOf;
using perfboard::calc::test_support::RefusedInput;
using perfboard::calc::test_support::RefusedMessage;
using perfboard::calc::test_support::WhyRefused;
using Layer = TrackWidthRequest::Layer;

constexpr std::int64_t k_100Mil = 2'540'000;
// 2 oz as 2.70 mil: the paper doesn't print it, the calculator's 39.97 °C gives it
// (docs/research/calc-sources).
constexpr std::int64_t k_2Oz = 68'580;
constexpr std::int64_t k_1Oz = 34'290;

Source Paper(std::string locator, std::string quote = {})
{
    return Source{"paper", std::string(k_brooksAdamTitle), std::move(locator), std::move(quote)};
}

// A length that is a test's what-if, cited as Ours() cites a number.
CitedLength OurLength(const std::int64_t nm)
{
    return CitedLength{nm, Ours(0.0).source};
}

// p. 33: "a 100 mil wide, 2 Oz. trace carrying 10 Amps" on `layer`, the width given.
TrackWidthRequest Page33(const Layer layer)
{
    TrackWidthRequest request;
    request.layer = layer;
    request.currentMa = CitedNumber{10'000.0, Paper("§6, Figure 6-1, p. 33")};
    request.copperThickness = CitedLength{k_2Oz, Paper("§6, Figure 6-1, p. 33", "2 Oz., taken as 2.70 mil")};
    request.width = CitedLength{k_100Mil, Paper("§6, Figure 6-1, p. 33")};
    return request;
}

// The same track, the rise given instead of the width.
TrackWidthRequest Page33Rise(const Layer layer, const double riseC)
{
    TrackWidthRequest request = Page33(layer);
    request.width.reset();
    request.temperatureRiseC = CitedNumber{riseC, Paper("§6, Figures 6-1 and 6-2, p. 33")};
    return request;
}

TrackWidthResult ResultOf(const TrackWidthRequest& request)
{
    const auto outcome = CalculateTrackWidth(request);
    const auto* answer = AnswerOf(outcome);
    EXPECT_NE(answer, nullptr) << WhyRefused(outcome);
    return answer == nullptr ? TrackWidthResult{} : answer->result;
}

bool HasWarning(const std::vector<std::string>& warnings, const std::string_view text)
{
    return std::ranges::any_of(
        warnings, [text](const std::string& warning) { return warning.find(text) != std::string::npos; });
}

// Figure 6-1, p. 33, "IPC 2152 Air External": 39.97 °C (the fit gives 39.965).
TEST(TrackWidthTest, BrooksAdamPage33External)
{
    const auto outcome = CalculateTrackWidth(Page33(Layer::k_Outer));
    const auto* answer = AnswerOf(outcome);
    ASSERT_NE(answer, nullptr) << WhyRefused(outcome);
    EXPECT_EQ(std::round(answer->result.temperatureRiseC * 100.0) / 100.0, 39.97);
    EXPECT_EQ(answer->result.widthNm, k_100Mil);

    const auto& report = answer->report;
    EXPECT_EQ(report.methodVersion, "track_width/1");
    ASSERT_EQ(report.methodSources.size(), 2U);
    EXPECT_EQ(report.methodSources.at(0).title, k_brooksAdamTitle);
    EXPECT_EQ(report.methodSources.at(0).locator, "§3, Eq. 3-2, p. 11");
    ExpectEveryOutputHasItsWorking(report,
                                   {"temperature_rise_c", "current_a", "copper_thickness_mil", "width_mil"});
    ASSERT_EQ(report.inputs.size(), 3U);
    EXPECT_EQ(report.inputs.at(1).name, "track_width.copper_thickness");
    EXPECT_EQ(report.inputs.at(1).value, 68'580.0);
    EXPECT_EQ(report.inputs.at(1).unit, "nm");
    EXPECT_EQ(report.inputs.at(2).name, "track_width.width");

    ASSERT_EQ(report.warnings.size(), 7U);
    EXPECT_TRUE(HasWarning(report.warnings, "not IPC-2152 itself")) << report.warnings.at(0);
    EXPECT_TRUE(HasWarning(report.warnings, "no separate 1 Oz. external data"));
    EXPECT_FALSE(HasWarning(report.warnings, "control issue"));
    EXPECT_TRUE(HasWarning(report.warnings, "almost 114"));
    EXPECT_TRUE(HasWarning(report.warnings, "RMS"));
    EXPECT_TRUE(HasWarning(report.warnings, "122.9 °C"));
    EXPECT_TRUE(HasWarning(report.warnings, "47.9 °C"));
    EXPECT_TRUE(HasWarning(report.warnings, "conservative in specifying trace widths"));
    EXPECT_TRUE(HasWarning(report.warnings, "thermal simulation models are required"));
}

// Figure 6-2, p. 33, "IPC 2152 Air Internal": 33.22 °C. In place of the outer fit's 1 oz warning, the inner
// fit's own.
TEST(TrackWidthTest, BrooksAdamPage33Internal)
{
    const auto outcome = CalculateTrackWidth(Page33(Layer::k_Inner));
    const auto* answer = AnswerOf(outcome);
    ASSERT_NE(answer, nullptr) << WhyRefused(outcome);
    EXPECT_EQ(std::round(answer->result.temperatureRiseC * 100.0) / 100.0, 33.22);
    EXPECT_EQ(answer->report.methodSources.at(0).locator, "§3, Table 3-1, p. 15");
    ExpectEveryOutputHasItsWorking(answer->report, {"temperature_rise_c"});
    EXPECT_EQ(answer->report.warnings.size(), 7U);
    EXPECT_FALSE(HasWarning(answer->report.warnings, "1 Oz."));
    EXPECT_TRUE(HasWarning(answer->report.warnings, "reflect a control issue in the study"));
    EXPECT_TRUE(HasWarning(answer->report.warnings, "300.3"));
    EXPECT_TRUE(HasWarning(answer->report.warnings, "not IPC-2152 itself"));
}

// Back the other way: p. 33's rises, rounded to two places, give a width just off 100 mil (the exact rises
// are 39.965 and 33.224 °C), rounded up to the next nm.
TEST(TrackWidthTest, BrooksAdamPage33WidthFromTheRise)
{
    const auto outcome = CalculateTrackWidth(Page33Rise(Layer::k_Outer, 39.97));
    const auto* answer = AnswerOf(outcome);
    ASSERT_NE(answer, nullptr) << WhyRefused(outcome);
    EXPECT_EQ(answer->result.widthNm, 2'539'726); // 2 539 725.98 nm
    EXPECT_EQ(answer->result.temperatureRiseC, 39.97);
    ExpectEveryOutputHasItsWorking(answer->report, {"width_nm", "width_mil"});
    ASSERT_EQ(answer->report.inputs.size(), 3U);
    EXPECT_EQ(answer->report.inputs.at(2).name, "track_width.temperature_rise_c");

    EXPECT_EQ(ResultOf(Page33Rise(Layer::k_Inner, 33.22)).widthNm, 2'540'248); // 2 540 247.71 nm
}

// The width is never narrower than the fit says: at it the rise is at most the one asked for, and 1 nm less
// rises more. A width the fit gives exactly stays that width (the contract's 1e-6 nm), and a tiny current
// still gets a track.
TEST(TrackWidthTest, TheWidthIsRoundedUpNeverNarrower)
{
    for (const double riseC : {1.0, 10.0, 20.0, 45.5, 100.0}) {
        const std::int64_t widthNm = ResultOf(Page33Rise(Layer::k_Outer, riseC)).widthNm;
        TrackWidthRequest atWidth = Page33(Layer::k_Outer);
        atWidth.width = OurLength(widthNm);
        EXPECT_LE(ResultOf(atWidth).temperatureRiseC, riseC);
        atWidth.width = OurLength(widthNm - 1);
        EXPECT_GT(ResultOf(atWidth).temperatureRiseC, riseC);
    }

    const double exactRiseC = ResultOf(Page33(Layer::k_Outer)).temperatureRiseC;
    EXPECT_EQ(ResultOf(Page33Rise(Layer::k_Outer, exactRiseC)).widthNm, k_100Mil);

    TrackWidthRequest tiny = Page33Rise(Layer::k_Outer, 100.0);
    tiny.currentMa = Ours(1e-3);
    EXPECT_EQ(ResultOf(tiny).widthNm, 1);
}

TEST(TrackWidthTest, EqualInputsGiveEqualReports)
{
    EXPECT_EQ(CalculateTrackWidth(Page33Rise(Layer::k_Inner, 33.22)),
              CalculateTrackWidth(Page33Rise(Layer::k_Inner, 33.22)));
}

// UNSUPPORTED_CASE (B225): an inner layer takes 2 oz only, 2.43 to 2.97 mil; refused before the sources are
// checked. An outer layer takes any thickness, and a thickness of 0 is a wrong input, not a case.
TEST(TrackWidthTest, InnerLayersOutside2OzAreUnsupported)
{
    TrackWidthRequest oneOunce = Page33(Layer::k_Inner);
    oneOunce.copperThickness = OurLength(k_1Oz);
    oneOunce.currentMa = CitedNumber{10'000.0, Paper("")};
    const auto outcome = CalculateTrackWidth(oneOunce);
    const auto* refusal = RefusalOf(outcome);
    ASSERT_NE(refusal, nullptr);
    EXPECT_EQ(refusal->code, RefusalCode::k_UnsupportedCase);
    EXPECT_EQ(refusal->input, "track_width.copper_thickness");
    EXPECT_EQ(refusal->message,
              "track_width.copper_thickness is 34290 nm (1.35 mil) on an inner layer: only 2 oz "
              "(61722 to 75438 nm, 2.43 to 2.97 mil) has a sourced method");
    EXPECT_NE(refusal->hint.find("wait for a worked example"), std::string::npos) << refusal->hint;

    for (const std::int64_t answeredNm : {61'722, 75'438}) {
        TrackWidthRequest edge = Page33(Layer::k_Inner);
        edge.copperThickness = OurLength(answeredNm);
        EXPECT_NE(AnswerOf(CalculateTrackWidth(edge)), nullptr) << answeredNm;
    }
    for (const std::int64_t refusedNm : {61'721, 75'439}) {
        TrackWidthRequest edge = Page33(Layer::k_Inner);
        edge.copperThickness = OurLength(refusedNm);
        const auto edgeOutcome = CalculateTrackWidth(edge);
        const auto* edgeRefusal = RefusalOf(edgeOutcome);
        ASSERT_NE(edgeRefusal, nullptr) << refusedNm;
        EXPECT_EQ(edgeRefusal->code, RefusalCode::k_UnsupportedCase) << refusedNm;
    }

    TrackWidthRequest outer = Page33(Layer::k_Outer);
    outer.copperThickness = OurLength(k_1Oz);
    EXPECT_NE(AnswerOf(CalculateTrackWidth(outer)), nullptr);
    TrackWidthRequest none = Page33(Layer::k_Inner);
    none.copperThickness = OurLength(0);
    const auto noneOutcome = CalculateTrackWidth(none);
    const auto* noneRefusal = RefusalOf(noneOutcome);
    ASSERT_NE(noneRefusal, nullptr);
    EXPECT_EQ(noneRefusal->code, RefusalCode::k_InvalidInput);
    EXPECT_EQ(noneRefusal->input, "track_width.copper_thickness");
}

TEST(TrackWidthTest, BadInputsAreRefused)
{
    TrackWidthRequest noLayer = Page33(Layer::k_Outer);
    noLayer.layer = Layer::k_Unspecified;
    EXPECT_EQ(RefusedInput(CalculateTrackWidth(noLayer)), "track_width.layer");

    TrackWidthRequest neither = Page33(Layer::k_Outer);
    neither.width.reset();
    EXPECT_EQ(RefusedMessage(CalculateTrackWidth(neither)),
              "track_width.given is missing: neither temperature_rise_c nor width is set");
    TrackWidthRequest both = Page33(Layer::k_Outer);
    both.temperatureRiseC = Ours(20.0);
    EXPECT_EQ(RefusedMessage(CalculateTrackWidth(both)),
              "track_width.given has both temperature_rise_c and width");

    TrackWidthRequest noCurrent = Page33(Layer::k_Outer);
    noCurrent.currentMa = Ours(0.0);
    EXPECT_EQ(RefusedInput(CalculateTrackWidth(noCurrent)), "track_width.current_ma");
    TrackWidthRequest noThickness = Page33(Layer::k_Outer);
    noThickness.copperThickness.reset();
    EXPECT_EQ(RefusedMessage(CalculateTrackWidth(noThickness)), "track_width.copper_thickness is missing");
    TrackWidthRequest negativeWidth = Page33(Layer::k_Outer);
    negativeWidth.width = OurLength(-1);
    EXPECT_EQ(RefusedMessage(CalculateTrackWidth(negativeWidth)),
              "track_width.width is -1 nm: it must be above 0");
    EXPECT_EQ(RefusedInput(CalculateTrackWidth(Page33Rise(Layer::k_Outer, 0.0))),
              "track_width.temperature_rise_c");

    TrackWidthRequest huge = Page33Rise(Layer::k_Outer, 1e-300);
    huge.currentMa = Ours(1e300);
    EXPECT_EQ(RefusedInput(CalculateTrackWidth(huge)), "track_width");
    TrackWidthRequest hot = Page33(Layer::k_Outer);
    hot.currentMa = Ours(1e300);
    EXPECT_EQ(RefusedInput(CalculateTrackWidth(hot)), "track_width");
}

// SOURCE_MISSING for a length, before the layer and the values are checked.
TEST(TrackWidthTest, AMissingSourceIsRefusedFirst)
{
    TrackWidthRequest request = Page33(Layer::k_Unspecified);
    request.currentMa = Ours(-1.0);
    request.width = CitedLength{k_100Mil, Source{"datasheet?", "a datasheet", "p. 1", {}}};
    const auto outcome = CalculateTrackWidth(request);
    const auto* refusal = RefusalOf(outcome);
    ASSERT_NE(refusal, nullptr);
    EXPECT_EQ(refusal->code, RefusalCode::k_SourceMissing);
    EXPECT_EQ(refusal->input, "track_width.width");
}

} // namespace
