#include "perfboard/calc/TrackWidth.hpp"

#include "perfboard/calc/InputChecks.hpp"
#include "perfboard/calc/MethodSources.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <format>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace perfboard::calc {

namespace {

using Layer = TrackWidthRequest::Layer;

constexpr std::string_view k_name = "track_width";
constexpr double k_nmPerMil = 25'400.0;
constexpr double k_maPerA = 1000.0;
constexpr double k_widthPower = 1.15; // W^-1.15 in both fits

// One of Brooks and Adam's fits: ΔT = constant × I² × W^-1.15 × Th^thicknessPower.
struct Fit
{
    double constant;
    double thicknessPower;
    std::string_view riseFormula;
    std::string_view widthFormula; // the same, solved for W
    MethodSource source;
};

// Outer layers, every copper thickness (Eq. 3-2, p. 11).
constexpr Fit k_outerFit{215.3, -1.0, "215.3 × I² × W^-1.15 × Th^-1.0 (I in A, W and Th in mil)",
                         "(215.3 × I² × Th^-1.0 / ΔT)^(1/1.15) (I in A, Th in mil)", k_brooksAdamOuter};
// Inner layers at 2 oz (Table 3-1, p. 15). Appendix 6 (p. 46) prints 300.3, which gives 33.26 °C for p. 33's
// example; Table 3-1's 300 gives the calculator's 33.22 °C.
constexpr Fit k_innerFit{300.0, -1.52, "300 × I² × W^-1.15 × Th^-1.52 (I in A, W and Th in mil)",
                         "(300 × I² × Th^-1.52 / ΔT)^(1/1.15) (I in A, Th in mil)", k_brooksAdamInner};

// 2 oz on an inner layer: the calculator's 2.70 mil ± 10 %, our choice (docs/design/calculators.md) so that a
// fab's own figure for 2 oz passes: 2.43 to 2.97 mil.
constexpr std::int64_t k_inner2OzLowestNm = 61'722;
constexpr std::int64_t k_inner2OzHighestNm = 75'438;

// A width this close to a whole nm is that nm (the contract's rule), so rounding error doesn't push it up.
constexpr double k_wholeNmSlack = 1e-6;
// 2^63 once a double: a width in nm must be below it to fit a CitedLength.
constexpr double k_widthLimitNm = static_cast<double>(std::numeric_limits<std::int64_t>::max());

// The request's inputs in proto field order, the order the checks read them.
constexpr std::size_t k_slotCount = 4;
using Slots = std::array<InputSlot, k_slotCount>;

// The request's lengths as InputChecks reads them: a number of nm, with its source.
struct LengthsInNm
{
    std::optional<CitedNumber> copperThickness;
    std::optional<CitedNumber> width;
};

std::optional<CitedNumber> InNm(const std::optional<CitedLength>& length)
{
    if (!length.has_value()) {
        return std::nullopt;
    }
    return CitedNumber{static_cast<double>(length->valueNm), length->source};
}

// The slots point into `request` and `lengths`, which must outlive them. The rise and the width are optional
// here: CheckOneGiven makes sure exactly one is set.
Slots MakeSlots(const TrackWidthRequest& request, const LengthsInNm& lengths)
{
    return {
        InputSlot{"track_width.current_ma", "mA", &request.currentMa, InputUse::k_Required,
                  Range::k_AboveZero},
        InputSlot{
            "track_width.copper_thickness", "nm", &lengths.copperThickness, InputUse::k_Required,
            Range::k_AboveZero,
            "the fab's finished copper: Brooks and Adam's calculator takes 2 oz as 2.70 mil (68 580 nm)"},
        InputSlot{"track_width.temperature_rise_c", "°C", &request.temperatureRiseC, InputUse::k_Optional,
                  Range::k_AboveZero, "the most the track may rise above the board around it"},
        InputSlot{"track_width.width", "nm", &lengths.width, InputUse::k_Optional, Range::k_AboveZero},
    };
}

// UNSUPPORTED_CASE, checked before the sources: an inner layer whose copper isn't 2 oz. A thickness not above
// 0 is left to CheckRanges: it is a wrong input, not a case.
std::optional<Refusal> CheckInnerCopper(const TrackWidthRequest& request)
{
    if (request.layer != Layer::k_Inner || !request.copperThickness.has_value()) {
        return std::nullopt;
    }
    const std::int64_t thicknessNm = request.copperThickness->valueNm;
    if (thicknessNm <= 0 || (thicknessNm >= k_inner2OzLowestNm && thicknessNm <= k_inner2OzHighestNm)) {
        return std::nullopt;
    }
    return Refusal{
        RefusalCode::k_UnsupportedCase, "track_width.copper_thickness",
        std::format("track_width.copper_thickness is {} nm ({:.2f} mil) on an inner layer: only 2 oz "
                    "({} to {} nm, 2.43 to 2.97 mil) has a sourced method",
                    thicknessNm, static_cast<double>(thicknessNm) / k_nmPerMil, k_inner2OzLowestNm,
                    k_inner2OzHighestNm),
        "inner layers at other weights wait for a worked example from a real source; "
        "an outer layer takes any thickness"};
}

// The proto's oneof: exactly one of the rise and the width.
std::optional<Refusal> CheckOneGiven(const TrackWidthRequest& request)
{
    const bool hasRise = request.temperatureRiseC.has_value();
    if (hasRise != request.width.has_value()) {
        return std::nullopt;
    }
    return RefuseInput("track_width.given",
                       hasRise ? "track_width.given has both temperature_rise_c and width"
                               : "track_width.given is missing: neither temperature_rise_c nor width is set",
                       "set temperature_rise_c to get the width, or width to get the temperature rise");
}

// Up to the next whole nm (never narrower than the fit says), but a width within k_wholeNmSlack of a whole
// nm is that nm. At least 1 nm: for a tiny current the fit gives less.
std::int64_t RoundUpToNm(const double widthNm)
{
    const double nearest = std::round(widthNm);
    const double whole = std::abs(widthNm - nearest) <= k_wholeNmSlack ? nearest : std::ceil(widthNm);
    return std::max<std::int64_t>(1, static_cast<std::int64_t>(whole));
}

// The given width's rise: ΔT = k × I² × W^-1.15 × Th^b, with `scale` = k × I² × Th^b.
void AddRise(const Fit& fit, const double scale, const CitedLength& width,
             Calculation<TrackWidthResult>& calculation)
{
    const double widthMil = static_cast<double>(width.valueNm) / k_nmPerMil;
    calculation.result.widthNm = width.valueNm;
    calculation.result.temperatureRiseC = scale * std::pow(widthMil, -k_widthPower);
    calculation.report.steps.push_back(
        CalcStep{"width_mil", "width / 25 400 nm per mil", widthMil, "mil", Arithmetic(k_trackWidthVersion)});
    calculation.report.steps.push_back(CalcStep{"temperature_rise_c", std::string(fit.riseFormula),
                                                calculation.result.temperatureRiseC, "°C",
                                                ToSource(fit.source)});
}

// The width for the given rise: W = (k × I² × Th^b / ΔT)^(1/1.15), rounded up to the next nm. False when it
// is too large for a length.
bool AddWidth(const Fit& fit, const double scale, const double riseC,
              Calculation<TrackWidthResult>& calculation)
{
    const double widthMil = std::pow(scale / riseC, 1.0 / k_widthPower);
    const double widthNm = widthMil * k_nmPerMil;
    if (!std::isfinite(widthNm) || widthNm >= k_widthLimitNm) {
        return false;
    }
    calculation.result.widthNm = RoundUpToNm(widthNm);
    calculation.result.temperatureRiseC = riseC;
    calculation.report.steps.push_back(
        CalcStep{"width_mil", std::string(fit.widthFormula), widthMil, "mil", ToSource(fit.source)});
    calculation.report.steps.push_back(
        CalcStep{"width_nm", "width_mil × 25 400 nm per mil, rounded up to the next nm",
                 static_cast<double>(calculation.result.widthNm), "nm", Arithmetic(k_trackWidthVersion)});
    return true;
}

// The warnings, in the order an answer gives them: the method; the outer fit's 1 oz note or the inner fit's
// weakness; then the ones every answer gives.
constexpr std::string_view k_methodWarning =
    "This is Brooks and Adam's fit of IPC-2152's charts (2015), not IPC-2152 itself: the standard's own "
    "charts may give another width.";
constexpr std::string_view k_oneOunceWarning =
    "IPC-2152 has \"no separate 1 Oz. external data\" (Brooks and Adam, p. 12): the outer fit was checked "
    "against its 2 oz and 3 oz charts (Figures 3-4 and 3-5, p. 11–12), so at 1 oz, or any other thickness, "
    "this is the equation's own curve (Figure 3-6, p. 13).";
constexpr std::string_view k_innerFitWarning =
    "\"Fitting the Internal IPC data does not go quite so smoothly\": the inner fits' constants differ, "
    "which the authors suspect \"reflect a control issue in the study\" (Brooks and Adam, p. 13). This 2 oz "
    "fit uses Table 3-1's constant, 300 (p. 15); Appendix 6 prints 300.3 (p. 46).";
constexpr std::string_view k_currentWarning =
    "The fit is for a steady current. At high frequency the skin effect crowds the current into the copper's "
    "surface: at 30 MHz the authors' calculator gives \"almost 114\" °C for the 100 mil, 2 oz, 10 A track "
    "that rises 39.97 °C without it (p. 33–34). (practice) A pulsed or switched current, such as a "
    "switcher's input or a radio's transmit bursts, heats by its RMS value, not its average: a power "
    "budget's average is the wrong input here.";
constexpr std::string_view k_materialWarning =
    "IPC-2152's data came from polyimide boards, and \"FR4 has a lower thermal conductivity than does "
    "Polyimide\" (p. 30). The paper's 6\" long, 200 mil, 1 oz outer track at 15 A rose 94.7 °C on polyimide "
    "and 122.9 °C on FR4; on polyimide with a copper resistivity of 2.1 µΩ·cm instead of 1.7, it rose "
    "122.0 °C (Table 5-1, p. 31). On FR4 the track may run hotter than this answer.";
constexpr std::string_view k_coolingWarning =
    "A shorter track, or a plane under it, runs cooler: the paper's 6\" long, 200 mil, 1 oz outer track at "
    "15 A rose 94.7 °C, 81.5 °C when 2\" long, and 47.9 °C over a plane on the board's far side (Table 5-1, "
    "p. 31). \"Except for material selection (and perhaps changes in resistivity), the IPC curves generally "
    "represent a 'worst case' scenario\" (p. 31).";
constexpr std::string_view k_narrowWarning =
    "Narrow tracks heat fast as the current rises, and one etched narrower than drawn runs hotter (Figure "
    "5-2, p. 25–26): \"designers might want to be particularly conservative in specifying trace widths\" "
    "(p. 26).";
constexpr std::string_view k_simulationWarning =
    "\"trace current/temperature relationships are too complex to represent with equations or graphs; "
    "thermal simulation models are required\" (p. 1): simulate a track that carries a large current.";

std::vector<std::string> Warnings(const Layer layer)
{
    return {
        std::string(k_methodWarning),
        std::string(layer == Layer::k_Outer ? k_oneOunceWarning : k_innerFitWarning),
        std::string(k_currentWarning),
        std::string(k_materialWarning),
        std::string(k_coolingWarning),
        std::string(k_narrowWarning),
        std::string(k_simulationWarning),
    };
}

} // namespace

CalcOutcome<TrackWidthResult> CalculateTrackWidth(const TrackWidthRequest& request)
{
    if (std::optional<Refusal> refusal = CheckInnerCopper(request)) {
        return std::move(*refusal);
    }
    const LengthsInNm lengths{InNm(request.copperThickness), InNm(request.width)};
    const Slots slots = MakeSlots(request, lengths);
    if (std::optional<Refusal> refusal = CheckSources(slots)) {
        return std::move(*refusal);
    }
    if (request.layer != Layer::k_Outer && request.layer != Layer::k_Inner) {
        return RefuseInput("track_width.layer", "track_width.layer is not set to LAYER_OUTER or LAYER_INNER",
                           "set it to LAYER_OUTER (a top or bottom layer) or LAYER_INNER (2 oz copper only)");
    }
    if (std::optional<Refusal> refusal = CheckOneGiven(request)) {
        return std::move(*refusal);
    }
    if (std::optional<Refusal> refusal = CheckGiven(slots)) {
        return std::move(*refusal);
    }
    if (std::optional<Refusal> refusal = CheckRanges(slots)) {
        return std::move(*refusal);
    }

    const Fit& fit = request.layer == Layer::k_Outer ? k_outerFit : k_innerFit;
    const double currentA = GivenValue(request.currentMa) / k_maPerA;
    const double thicknessMil = GivenValue(lengths.copperThickness) / k_nmPerMil;
    const double scale = fit.constant * currentA * currentA * std::pow(thicknessMil, fit.thicknessPower);
    Calculation<TrackWidthResult> calculation;
    CalcReport& report = calculation.report;
    report.steps = {
        CalcStep{"current_a", "current_ma / 1000", currentA, "A", Arithmetic(k_trackWidthVersion)},
        CalcStep{"copper_thickness_mil", "copper_thickness / 25 400 nm per mil", thicknessMil, "mil",
                 Arithmetic(k_trackWidthVersion)},
    };
    if (request.width.has_value()) {
        AddRise(fit, scale, *request.width, calculation);
        if (!std::isfinite(calculation.result.temperatureRiseC)) {
            return RefuseTooLarge(k_name);
        }
    } else if (!AddWidth(fit, scale, GivenValue(request.temperatureRiseC), calculation)) {
        return RefuseTooLarge(k_name);
    }
    report.methodVersion = k_trackWidthVersion;
    report.methodSources = {ToSource(fit.source), ToSource(k_brooksAdamSensitivities)};
    report.inputs = EchoInputs(slots);
    report.warnings = Warnings(request.layer);
    return calculation;
}

} // namespace perfboard::calc
