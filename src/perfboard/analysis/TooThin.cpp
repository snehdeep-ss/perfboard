// Over the ~400 lines of docs/STRUCTURE.md: the check's steps (pieces by net and layer, the calculator's two
// answers, the own-copper split, the words, the order) read as one rule; the own-copper test itself is in
// OwnCopper.cpp.

#include "perfboard/analysis/TooThin.hpp"

#include "perfboard/analysis/OwnCopper.hpp"
#include "perfboard/calc/CalcReport.hpp"
#include "perfboard/calc/TrackWidth.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <functional>
#include <map>
#include <tuple>
#include <utility>
#include <variant>

namespace perfboard::analysis {

namespace {

// One track with its layer, as the check walks them.
struct LayeredPiece
{
    std::int32_t layer = 0;
    TrackPiece piece;
};

// A segment's middle (rounded down to the nm): where its cover samples turn.
model::Point Middle(const model::Point a, const model::Point b) noexcept
{
    return {core::Nm((a.x.GetValue() + b.x.GetValue()) / 2), core::Nm((a.y.GetValue() + b.y.GetValue()) / 2)};
}

// Every segment and arc of each net (by net index), segments first, each in the copper's order; and how many
// are on no net.
struct PiecesByNet
{
    std::vector<std::vector<LayeredPiece>> byNet;
    std::size_t withNoNet = 0;
};

PiecesByNet CollectPieces(const model::Copper& copper, const std::size_t netCount)
{
    PiecesByNet out;
    out.byNet.resize(netCount);
    for (const model::CopperSegment& segment : copper.GetSegments()) {
        if (!segment.net) {
            ++out.withNoNet;
            continue;
        }
        out.byNet[segment.net->value].push_back(
            {segment.layer,
             {segment.start, segment.end, Middle(segment.start, segment.end), segment.width,
              model::SegmentLength(segment), false}});
    }
    for (const model::CopperArc& arc : copper.GetArcs()) {
        if (!arc.net) {
            ++out.withNoNet;
            continue;
        }
        const core::Nm length(std::llround(model::ArcLengthNm(arc)));
        out.byNet[arc.net->value].push_back(
            {arc.layer, {arc.start, arc.end, arc.mid, arc.width, length, true}});
    }
    return out;
}

// The layers a net's pieces are on, in stack order (a layer the stackup hasn't is left out: the copper's
// builder never lets one in).
std::vector<std::size_t> StackIndices(const model::Stackup& stackup, const std::vector<LayeredPiece>& pieces)
{
    std::vector<std::size_t> indices;
    for (const LayeredPiece& piece : pieces) {
        if (const std::optional<std::size_t> index = model::StackIndexOf(stackup, piece.layer)) {
            indices.push_back(*index);
        }
    }
    std::ranges::sort(indices);
    const auto [first, last] = std::ranges::unique(indices);
    indices.erase(first, last);
    return indices;
}

bool HasPour(const model::Copper& copper, const model::NetIndex net, const std::int32_t layer)
{
    const std::span<const model::CopperZone> zones = copper.GetZones();
    return std::ranges::any_of(copper.GetFills(), [&](const model::CopperFill& fill) {
        const model::CopperZone& zone = zones[fill.zone];
        return fill.layer == layer && !zone.isTeardrop && zone.net == net;
    });
}

calc::Source CopperSource(const model::Stackup& stackup, const model::StackLayer& layer)
{
    const std::string title = stackup.isAssumed
                                  ? std::format("KiCad's default stackup, assumed: {}", stackup.whyAssumed)
                                  : std::string("the board's own stackup");
    return {"user", title, std::format("{} copper thickness", layer.name), {}};
}

// The narrowest piece on `layer` of some length (the first of them in order), how many pieces, how many of no
// length, and their length. False if every piece there has no length (then nothing can be judged).
bool ReadLayer(const std::vector<LayeredPiece>& pieces, const std::int32_t layer, LayerWidthCheck& check)
{
    bool isFirst = true;
    for (const LayeredPiece& one : pieces) {
        if (one.layer != layer) {
            continue;
        }
        ++check.pieces;
        check.trackLengthNm += one.piece.lengthNm;
        if (one.piece.lengthNm.GetValue() <= 0) {
            ++check.zeroLengthPieces;
        } else if (isFirst || one.piece.width < check.narrowest.width) {
            check.narrowest = one.piece;
            isFirst = false;
        }
    }
    return !isFirst;
}

calc::TrackWidthRequest Request(const NetCurrent& given, const LayerWidthCheck& check)
{
    calc::TrackWidthRequest request;
    request.layer =
        check.isOuter ? calc::TrackWidthRequest::Layer::k_Outer : calc::TrackWidthRequest::Layer::k_Inner;
    request.currentMa = given.currentMa;
    request.copperThickness = calc::CitedLength{check.copperThickness.GetValue(), check.copperSource};
    return request;
}

// The rise the fit for a long track gives the narrowest track at this current: the calculator with the width
// given (nothing if it refuses, which the width step already would have).
std::optional<double> RiseAtNarrowest(const NetCurrent& given, const LayerWidthCheck& check,
                                      const std::string& place)
{
    calc::TrackWidthRequest request = Request(given, check);
    request.width =
        calc::CitedLength{check.narrowest.width.GetValue(),
                          {"user", "the board's copper", std::format("{}, its narrowest track", place), {}}};
    const calc::CalcOutcome<calc::TrackWidthResult> outcome = calc::CalculateTrackWidth(request);
    if (const auto* done = std::get_if<calc::Calculation<calc::TrackWidthResult>>(&outcome)) {
        return done->result.temperatureRiseC;
    }
    return std::nullopt;
}

// The fit's rise in words: a figure of the fit for a long track, not a temperature the copper reaches.
std::string RiseWords(const LayerWidthCheck& check)
{
    if (!check.riseAtNarrowestC) {
        return {};
    }
    std::string words =
        std::format("; at {:.3f} mm, by the fit for a long track, it would rise about {:.1f} °C",
                    ToMm(check.narrowest.width), *check.riseAtNarrowestC);
    if (check.isRiseFarOutsideFit) {
        words += ", far outside what the fit was made from: read it as far too thin by the fit, not as a "
                 "temperature";
    }
    return words;
}

std::string TooThinWhy(const NetCurrent& given, const LayerWidthCheck& check, const core::Nm needed)
{
    std::string why = std::format(
        "the narrowest track, {:.3f} mm, is narrower than the {:.6f} mm that {} mA needs for a {} °C rise on "
        "{:.1f} µm {} copper; {} of {} tracks ({:.3f} of {:.3f} mm) are narrower and not on their own net's "
        "copper",
        ToMm(check.narrowest.width), ToMm(needed), given.currentMa.value, given.temperatureRiseC.value,
        static_cast<double>(check.copperThickness.GetValue()) / 1e3, check.isOuter ? "outer" : "inner",
        check.thinPieces.size(), check.pieces, ToMm(check.thinLengthNm), ToMm(check.trackLengthNm));
    if (check.coveredThinPieces > 0) {
        why += std::format(
            "; {} more narrower tracks lie on their own net's pad or fill (heuristic): not counted",
            check.coveredThinPieces);
    }
    return why + RiseWords(check);
}

std::string CoveredWhy(const LayerWidthCheck& check, const core::Nm needed)
{
    return std::format("every track narrower than the {:.6f} mm needed ({} of {}, {:.3f} mm, the narrowest "
                       "{:.3f} mm) has its centre "
                       "line inside a pad or a fill of its own net on this layer (sampled every {:.1f} mm; "
                       "heuristic): the fit for "
                       "a long track says nothing about it, so not judged",
                       ToMm(needed), check.thinPieces.size(), check.pieces, ToMm(check.thinLengthNm),
                       ToMm(check.narrowest.width), ToMm(k_coverStepNm));
}

// What every answer adds: a pour beside the track, copper outside the fitted weights, tracks of no length,
// and what the own-copper test could not read.
void AddNotes(const OwnCopper& own, LayerWidthCheck& check)
{
    if (check.hasPourOnLayer && check.verdict != WidthVerdict::k_CoveredNotJudged) {
        check.why +=
            "; the net has a pour on this layer, which carries current too: where it runs beside the "
            "track the track alone is not the limit (heuristic: may be harmless)";
    }
    if (check.isCopperOutsideFit) {
        check.why += "; the copper is outside the 0.5 to 3 oz Brooks and Adam fitted (Table 3-1, p. 15): "
                     "the fit's own curve, not checked against data";
    }
    if (check.zeroLengthPieces > 0) {
        check.why += std::format("; {} tracks of no length left out", check.zeroLengthPieces);
    }
    const bool hasThin =
        check.verdict == WidthVerdict::k_TooThin || check.verdict == WidthVerdict::k_CoveredNotJudged;
    if (hasThin && !own.AreFillsUsed()) {
        check.why +=
            "; the fills are stale (made for another placement): not used to tell whether a track lies on "
            "its own copper";
    }
    if (hasThin && !own.ArePadsUsed()) {
        check.why +=
            "; the pads' copper was not read: not used to tell whether a track lies on its own copper";
    }
}

// The calculator's sources and warnings, kept apart for an outer and an inner answer (they differ by layer).
struct MethodStore
{
    std::optional<calc::CalcReport> outer;
    std::optional<calc::CalcReport> inner;
};

// The pieces narrower than `needed`, split by whether they lie on their own net's copper.
void SplitThin(const OwnCopper& own, const std::vector<LayeredPiece>& pieces, const core::Nm needed,
               LayerWidthCheck& check, std::vector<TrackPiece>& covered, std::vector<TrackPiece>& uncovered)
{
    for (const LayeredPiece& one : pieces) {
        if (one.layer != check.layer || one.piece.lengthNm.GetValue() <= 0 || one.piece.width >= needed) {
            continue;
        }
        const TrackPiece& piece = one.piece;
        const bool isCovered =
            own.IsCovered(check.net, check.layer, CoverSamples(piece.start, piece.mid, piece.end));
        (isCovered ? covered : uncovered).push_back(piece);
    }
}

// Too thin or covered, from the thin pieces (at least one).
void JudgeThin(const NetCurrent& given, std::vector<TrackPiece> covered, std::vector<TrackPiece> uncovered,
               const std::string& place, const core::Nm needed, LayerWidthCheck& check)
{
    const auto sum = [](const std::vector<TrackPiece>& list) {
        core::Nm total(0);
        for (const TrackPiece& piece : list) {
            total += piece.lengthNm;
        }
        return total;
    };
    if (uncovered.empty()) {
        check.verdict = WidthVerdict::k_CoveredNotJudged;
        check.thinLengthNm = sum(covered);
        check.thinPieces = std::move(covered);
        check.why = CoveredWhy(check, needed);
        return;
    }
    check.verdict = WidthVerdict::k_TooThin;
    check.coveredThinPieces = covered.size();
    check.narrowest =
        *std::ranges::min_element(uncovered, {}, &TrackPiece::width); // the first of the narrowest
    check.thinLengthNm = sum(uncovered);
    check.thinPieces = std::move(uncovered);
    check.riseAtNarrowestC = RiseAtNarrowest(given, check, place);
    check.isRiseFarOutsideFit =
        check.riseAtNarrowestC.has_value() &&
        *check.riseAtNarrowestC > k_farOutsideFitFactor * given.temperatureRiseC.value;
    check.why = TooThinWhy(given, check, needed);
}

// The width the calculator gives and the verdict. `place`: "net <name>, <layer>", for the narrowest width's
// source.
void Judge(const NetCurrent& given, const std::vector<LayeredPiece>& pieces, const std::string& place,
           const OwnCopper& own, LayerWidthCheck& check, MethodStore& methods)
{
    calc::TrackWidthRequest request = Request(given, check);
    request.temperatureRiseC = given.temperatureRiseC;
    const calc::CalcOutcome<calc::TrackWidthResult> outcome = calc::CalculateTrackWidth(request);
    if (const auto* refusal = std::get_if<calc::Refusal>(&outcome)) {
        check.verdict = WidthVerdict::k_NotChecked;
        check.why = std::format("not checked: {} ({}); {}", refusal->message, calc::CodeName(refusal->code),
                                refusal->hint);
        return;
    }
    const auto& done = std::get<calc::Calculation<calc::TrackWidthResult>>(outcome);
    const core::Nm needed(done.result.widthNm);
    check.neededWidth = needed;
    for (const calc::CalcStep& step : done.report.steps) {
        if (step.name == "width_mil") {
            check.widthFormula = step.formula;
            check.widthSource = step.source;
        }
    }
    std::optional<calc::CalcReport>& method = check.isOuter ? methods.outer : methods.inner;
    if (!method) {
        method = done.report;
    }
    if (check.narrowest.width >= needed) {
        check.verdict = WidthVerdict::k_WideEnough;
        check.riseAtNarrowestC = RiseAtNarrowest(given, check, place);
        check.why = std::format("the narrowest track, {:.3f} mm, is at least the {:.6f} mm needed",
                                ToMm(check.narrowest.width), ToMm(needed)) +
                    RiseWords(check);
        AddNotes(own, check);
        return;
    }
    std::vector<TrackPiece> covered;
    std::vector<TrackPiece> uncovered;
    SplitThin(own, pieces, needed, check, covered, uncovered);
    JudgeThin(given, std::move(covered), std::move(uncovered), place, needed, check);
    AddNotes(own, check);
}

// One given net, layer by layer in stack order.
void CheckNet(const model::Copper& copper, const NetCurrent& given, const std::size_t givenIndex,
              const std::string& netName, const std::vector<LayeredPiece>& pieces, const OwnCopper& own,
              const LayerWidthCheck& base, TooThinResult& result, MethodStore& methods)
{
    const model::Stackup& stackup = copper.GetStackupConst();
    for (const std::size_t index : StackIndices(stackup, pieces)) {
        const model::StackLayer& layer = stackup.layers[index];
        LayerWidthCheck check = base;
        check.given = givenIndex;
        check.layer = layer.number;
        check.isOuter = index == 0 || index + 1 == stackup.layers.size();
        check.copperThickness = layer.copperThickness;
        check.copperSource = CopperSource(stackup, layer);
        check.isCopperOutsideFit =
            layer.copperThickness < k_fittedCopperLowestNm || layer.copperThickness > k_fittedCopperHighestNm;
        check.hasPourOnLayer = HasPour(copper, check.net, layer.number);
        if (ReadLayer(pieces, layer.number, check)) {
            Judge(given, pieces, std::format("net {}, {}", netName, layer.name), own, check, methods);
        } else {
            check.why = std::format("not checked: its {} tracks here have no length", check.pieces);
        }
        result.checks.push_back(std::move(check));
    }
}

// The outer answer's sources and warnings, then the inner one's, each once.
void MergeMethods(const MethodStore& methods, TooThinResult& result)
{
    for (const std::optional<calc::CalcReport>& method : {methods.outer, methods.inner}) {
        if (!method) {
            continue;
        }
        for (const calc::Source& source : method->methodSources) {
            if (std::ranges::find(result.methodSources, source) == result.methodSources.end()) {
                result.methodSources.push_back(source);
            }
        }
        for (const std::string& warning : method->warnings) {
            if (std::ranges::find(result.warnings, warning) == result.warnings.end()) {
                result.warnings.push_back(warning);
            }
        }
    }
}

// The order of the answer: too thin (worst first: the narrowest's share of the needed width, lowest first),
// covered by their own copper, wide enough, not checked; then net index, then stack order.
void SortChecks(const model::Stackup& stackup, std::vector<LayerWidthCheck>& checks)
{
    const auto stackIndex = [&](const std::int32_t layer) { return model::StackIndexOf(stackup, layer); };
    std::ranges::stable_sort(checks, [&](const LayerWidthCheck& a, const LayerWidthCheck& b) {
        if (a.verdict != b.verdict) {
            return a.verdict < b.verdict;
        }
        if (a.verdict == WidthVerdict::k_TooThin && a.neededWidth && b.neededWidth) {
            // a.narrowest / a.needed < b.narrowest / b.needed, in integers (widths far below 3 m).
            const std::int64_t left = a.narrowest.width.GetValue() * b.neededWidth->GetValue();
            const std::int64_t right = b.narrowest.width.GetValue() * a.neededWidth->GetValue();
            if (left != right) {
                return left < right;
            }
        }
        return std::tuple(a.net.value, stackIndex(a.layer)) < std::tuple(b.net.value, stackIndex(b.layer));
    });
}

} // namespace

std::string_view WidthVerdictName(const WidthVerdict verdict) noexcept
{
    switch (verdict) {
    case WidthVerdict::k_TooThin:
        return "too thin";
    case WidthVerdict::k_CoveredNotJudged:
        return "covered by its own copper: not judged";
    case WidthVerdict::k_WideEnough:
        return "wide enough";
    case WidthVerdict::k_NotChecked:
        return "not checked";
    }
    return "not checked";
}

TooThinResult FindTooThinTracks(const model::Board& board, const model::Copper& copper,
                                const std::span<const NetCurrent> currents, const model::RoutingFacts* pads)
{
    const OwnCopper own(board, copper, pads);
    MethodStore methods;
    const std::vector<std::string>& names = board.GetDesignConst().netNames;
    std::map<std::string, std::uint32_t, std::less<>> byName;
    for (std::uint32_t k = 0; k < names.size(); ++k) {
        byName.emplace(names[k], k); // a name twice on a board: its first net
    }
    const PiecesByNet pieces = CollectPieces(copper, names.size());
    TooThinResult result;
    result.tracksWithNoNet = pieces.withNoNet;
    result.isStackupAssumed = copper.GetStackupConst().isAssumed;
    result.whyStackupAssumed = copper.GetStackupConst().whyAssumed;
    result.areFillsUsedForCover = own.AreFillsUsed();
    result.arePadsUsedForCover = own.ArePadsUsed();
    std::vector<bool> isGiven(names.size(), false);
    for (std::size_t k = 0; k < currents.size(); ++k) {
        const auto found = byName.find(currents[k].net);
        if (found == byName.end()) {
            result.givenNotOnBoard.push_back(currents[k].net);
            continue;
        }
        const model::NetIndex net{found->second};
        if (isGiven[net.value]) {
            result.givenTwice.push_back(currents[k].net);
            continue;
        }
        isGiven[net.value] = true;
        if (pieces.byNet[net.value].empty()) {
            result.givenWithNoTracks.push_back(net);
            continue;
        }
        LayerWidthCheck base;
        base.net = net;
        CheckNet(copper, currents[k], k, names[net.value], pieces.byNet[net.value], own, base, result,
                 methods);
    }
    for (std::uint32_t k = 0; k < names.size(); ++k) {
        if (!isGiven[k] && !pieces.byNet[k].empty()) {
            result.netsWithNoCurrent.push_back({k});
        }
    }
    MergeMethods(methods, result);
    SortChecks(copper.GetStackupConst(), result.checks);
    for (const LayerWidthCheck& check : result.checks) {
        result.tooThinCount += check.verdict == WidthVerdict::k_TooThin ? 1 : 0;
        result.coveredCount += check.verdict == WidthVerdict::k_CoveredNotJudged ? 1 : 0;
        result.wideEnoughCount += check.verdict == WidthVerdict::k_WideEnough ? 1 : 0;
        result.notCheckedCount += check.verdict == WidthVerdict::k_NotChecked ? 1 : 0;
    }
    return result;
}

std::vector<SwitchNodeTracks> MeasureSwitchNodeTracks(const model::Copper& copper,
                                                      const PowerLoopsResult& loops)
{
    const model::Stackup& stackup = copper.GetStackupConst();
    std::vector<SwitchNodeTracks> out;
    out.reserve(loops.hotSpecs.size());
    for (std::size_t k = 0; k < loops.hotSpecs.size(); ++k) {
        const HotLoopSpec& spec = loops.hotSpecs[k];
        SwitchNodeTracks node;
        node.ic = spec.ic;
        node.net = spec.switchNet;
        node.straightNm = loops.switchNodeNm[k];
        const auto take = [&](const core::Nm width, const core::Nm length) {
            ++node.pieces;
            node.trackLengthNm += length;
            node.narrowestWidth = node.narrowestWidth ? std::min(*node.narrowestWidth, width) : width;
        };
        for (const model::CopperSegment& segment : copper.GetSegments()) {
            if (segment.net == spec.switchNet) {
                take(segment.width, model::SegmentLength(segment));
            }
        }
        for (const model::CopperArc& arc : copper.GetArcs()) {
            if (arc.net == spec.switchNet) {
                take(arc.width, core::Nm(std::llround(model::ArcLengthNm(arc))));
            }
        }
        node.vias = static_cast<std::size_t>(std::ranges::count_if(
            copper.GetVias(), [&](const model::CopperVia& via) { return via.net == spec.switchNet; }));
        for (const model::StackLayer& layer : stackup.layers) {
            if (HasPour(copper, spec.switchNet, layer.number)) {
                node.pourLayers.push_back(layer.number);
            }
        }
        out.push_back(std::move(node));
    }
    return out;
}

} // namespace perfboard::analysis
