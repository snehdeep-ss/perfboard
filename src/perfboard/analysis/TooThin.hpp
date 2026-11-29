// TooThin (M5-T17, B240): tracks too thin for the current their net carries, and each switch node's routed
// length. An estimate, not a measurement: docs/design/physics-estimates.md says what it sees, where each
// number comes from, and what it does not see. No KiCad.
//
// The caller names nets, each with a current and the temperature rise it allows, both with their sources
// (nothing else knows a net's current; there is no default current and no default rise). For each such net
// and each copper layer it has tracks on (segments and arcs), the narrowest track is set against the width
// that current needs at that rise: calc::CalculateTrackWidth, Brooks and Adam's fit of IPC-2152's charts (the
// MCP tool calc_track_width's own function: no second formula), with the layer's copper thickness from the
// stackup.
// - **too thin**: a track narrower than needed that does not lie on its own net's copper (below). Every such
//   track of that net and layer is listed with its length, so a short neck reads apart from a long thin run,
//   with the rise the fit for a long track gives the narrowest of them at that current (a figure of the fit,
//   not a temperature the copper reaches). A pour of the net on that layer carries current too, so the
//   finding says so (it may be harmless there: heuristic).
// - **covered by its own copper: not judged** (heuristic, OwnCopper.hpp): every track narrower than needed
// has
//   its centre line inside a pad or a fill of its own net on that layer (a pin's escape inside its pad and
//   the net's own pour): the fit for a long track says nothing about it. Counted apart from the too thin
//   ones, with the widths and lengths shown and no rise. Stale fills are not used for this (said).
// - **wide enough**: the narrowest track is at least as wide as needed.
// - **not checked**, with the reason: the calculator refused (an inner layer whose copper isn't 2 oz, B225; a
//   current or rise whose source lacks a kind, title or locator).
// Named, never skipped in silence: nets with tracks and no current given, given names with no net on the
// board, given nets with no tracks, the tracks with no net, and tracks of no length (counted, never the
// narrowest).
//
// The switch node's routed length (MeasureSwitchNodeTracks): each switch node PowerLoops finds, the sum of
// its net's tracks, beside the straight line PowerLoops gives. Tracks only: a pour of the net, vias and pads
// are left out.
//
// Plain C++ on the model and the copper; it links perfboard_calc for the calculator (docs/STRUCTURE.md).

#pragma once

#include "perfboard/analysis/PowerLoops.hpp"
#include "perfboard/calc/Cited.hpp"
#include "perfboard/core/Units.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/model/Copper.hpp"
#include "perfboard/model/Routing.hpp"

#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace perfboard::analysis {

// Brooks and Adam's calculator takes 1.35 mil a copper ounce; their Table 3-1 (p. 15) fits 0.5 to 3 oz (as
// BACKLOG B233 records it). Copper outside these is outside the weights the fit was made from: said, not
// refused.
inline constexpr core::Nm k_fittedCopperLowestNm{17'145};   // 0.5 oz: 0.675 mil
inline constexpr core::Nm k_fittedCopperHighestNm{102'870}; // 3 oz: 4.05 mil

// A rise by the fit more than this many times the allowed rise is read as "far too thin", not as a
// temperature: far outside what the fit was made from (heuristic).
inline constexpr double k_farOutsideFitFactor = 3.0;

// A length in mm, from whole nanometres (for answers and words only).
[[nodiscard]] constexpr double ToMm(const core::Nm length) noexcept
{
    return static_cast<double>(length.GetValue()) / static_cast<double>(core::k_nmPerMm);
}

// One net's current, as the caller gives it.
struct NetCurrent
{
    std::string net; // the net's name on the board
    calc::CitedNumber currentMa;
    calc::CitedNumber temperatureRiseC; // the most its tracks may rise above the board around them
};

enum class WidthVerdict : std::uint8_t { k_TooThin, k_CoveredNotJudged, k_WideEnough, k_NotChecked };

// "too thin", "covered by its own copper: not judged", "wide enough", "not checked".
[[nodiscard]] std::string_view WidthVerdictName(WidthVerdict verdict) noexcept;

// One track (a segment, or an arc along its circle).
struct TrackPiece
{
    model::Point start;
    model::Point end;
    model::Point mid; // a segment's middle; an arc's middle point
    core::Nm width;
    core::Nm lengthNm; // an arc's rounded to the nearest nm
    bool isArc = false;

    bool operator==(const TrackPiece&) const = default;
};

// One given net on one copper layer it has tracks on.
struct LayerWidthCheck
{
    model::NetIndex net;
    std::size_t given = 0; // into the request's currents
    std::int32_t layer = 0;
    bool isOuter = false;      // the stackup's first or last layer
    core::Nm copperThickness;  // the stackup's, for this layer
    calc::Source copperSource; // the board's own stackup, or KiCad's default (assumed)
    // Outside k_fittedCopperLowestNm to k_fittedCopperHighestNm (B233).
    bool isCopperOutsideFit = false;
    // The first of the narrowest, in the copper's order (segments, then arcs); too thin: of the tracks that
    // count (not on their own copper). Tracks of no length are never it.
    TrackPiece narrowest;
    std::size_t pieces = 0;
    std::size_t zeroLengthPieces = 0; // of `pieces`: no length (start = end); left out of every width test
    core::Nm trackLengthNm;           // every track of the net on this layer
    WidthVerdict verdict = WidthVerdict::k_NotChecked;
    std::optional<core::Nm> neededWidth; // the calculator's, rounded up to the next nm
    // Too thin and wide enough: the calculator's, the narrowest width given (the fit for a long track: a
    // figure, not a temperature). Nothing when covered by its own copper or not checked.
    std::optional<double> riseAtNarrowestC;
    bool isRiseFarOutsideFit = false; // more than k_farOutsideFitFactor × the allowed rise
    // The width step's formula and its source (the calculator's working), for the answer.
    std::string widthFormula;
    calc::Source widthSource;
    // Too thin: every piece narrower than needed and not on its own copper; covered: every piece narrower
    // than needed. In the copper's order.
    std::vector<TrackPiece> thinPieces;
    core::Nm thinLengthNm;
    std::size_t coveredThinPieces = 0; // narrower than needed but on its own net's copper: not counted
    // The net has a pour (a zone's fill, not a teardrop) on this layer: it carries current too (heuristic).
    bool hasPourOnLayer = false;
    std::string why; // the reason in words; a refusal's message when not checked
};

// What the check found. Every list is in a fixed order (the header's), so two runs give the same answer.
struct TooThinResult
{
    // Too thin first, worst first (the narrowest's share of the needed width, lowest first), then covered by
    // their own copper, then wide enough, then not checked; ties by net index, then stack order.
    std::vector<LayerWidthCheck> checks;
    std::size_t tooThinCount = 0;
    std::size_t coveredCount = 0; // covered by their own copper: not judged
    std::size_t wideEnoughCount = 0;
    std::size_t notCheckedCount = 0;
    std::vector<model::NetIndex> netsWithNoCurrent; // nets with tracks and no current given, by net index
    std::vector<std::string> givenNotOnBoard;       // given names no net on the board has, in the given order
    std::vector<model::NetIndex> givenWithNoTracks; // given nets with no segment or arc, in the given order
    std::vector<std::string> givenTwice;            // a name given again: only its first current counts
    std::size_t tracksWithNoNet = 0; // segments and arcs on no net: no current can be given them
    bool isStackupAssumed = false;
    std::string whyStackupAssumed;
    // Whether the own-copper test read the fills (not when stale) and the pads (not when none were given).
    bool areFillsUsedForCover = false;
    bool arePadsUsedForCover = false;
    // The calculator's own sources and warnings: an outer answer's first, then an inner one's (they differ by
    // layer), each once; empty when nothing was checked.
    std::vector<calc::Source> methodSources;
    std::vector<std::string> warnings;
};

// The check. A name given twice: the first counts, the second is named in givenTwice. `pads`: the board's pad
// copper for the own-copper test (OwnCopper.hpp), or nullptr (pads not used, said).
[[nodiscard]] TooThinResult FindTooThinTracks(const model::Board& board, const model::Copper& copper,
                                              std::span<const NetCurrent> currents,
                                              const model::RoutingFacts* pads);

// One switch node's tracks.
struct SwitchNodeTracks
{
    model::PartIndex ic;
    model::NetIndex net;
    core::Nm straightNm;    // PowerLoops' straight line from the switch pin to the inductor's pad
    core::Nm trackLengthNm; // every segment and arc of the net, all layers
    std::size_t pieces = 0;
    std::size_t vias = 0;
    std::optional<core::Nm> narrowestWidth; // nothing: no tracks
    std::vector<std::int32_t> pourLayers;   // layers where the net has a pour (left out of the length)
};

// Each of `loops`' switch nodes (one per hot loop spec, in its order) with its net's routed length.
[[nodiscard]] std::vector<SwitchNodeTracks> MeasureSwitchNodeTracks(const model::Copper& copper,
                                                                    const PowerLoopsResult& loops);

} // namespace perfboard::analysis
