// OwnCopper (M5-T17, the review's item 2): whether a thin track lies on its own net's other copper on its
// layer: a pad of its net, or a fill of its net. A track that runs inside such copper (a pin's escape inside
// its pad and the net's own pour) carries little of the current by itself, so the too-thin check does not
// judge it by the fit for a long track. A **heuristic**, our own:
// - the track's centre line is sampled: both ends, then every k_coverStepNm along it (at least its middle; an
//   arc along its start, middle and end). 100 µm is about the smallest gap a fab etches between two copper
//   areas, so a stretch of track off its own copper that is wider than one step can't fall between two
//   samples; a narrower one can (said);
// - a sample is covered if it lies inside the box of a pad of the same net on that layer (the pad copper box
//   of model::RoutingFacts at the part's pose: exact at 90° steps, a little larger at odd angles), or inside
//   a fill polygon of the same net on that layer (model::IsInsideRings, even-odd: right on KiCad's fractured
//   fills);
// - a track is covered when every sample is. Only the centre line is read, not the track's edges.
// Fills made for another placement (Copper::AreFillsStale) are not used: the check then reads pads only and
// says so. With no pad facts, pads are not used (said too). Plain C++ on the model: no KiCad.

#pragma once

#include "perfboard/core/Units.hpp"
#include "perfboard/model/Board.hpp"
#include "perfboard/model/Copper.hpp"
#include "perfboard/model/Geometry.hpp"
#include "perfboard/model/Routing.hpp"

#include <cstdint>
#include <vector>

namespace perfboard::analysis {

// The step between two samples of a track's centre line.
inline constexpr core::Nm k_coverStepNm{100'000};

// The points of a centre line the cover test reads: from `start` through `mid` to `end` (a segment: its
// middle), both ends, then every k_coverStepNm along each half, in order. At least 3.
[[nodiscard]] std::vector<model::Point> CoverSamples(model::Point start, model::Point mid, model::Point end);

class OwnCopper
{
public:
    // `pads`: the board's pad copper, or nullptr (pads not read: not used). `copper`'s fills are used unless
    // stale. Both must outlive this object.
    OwnCopper(const model::Board& board, const model::Copper& copper,
              const model::RoutingFacts* pads) noexcept;

    // Every sample inside a pad or a fill of `net` on `layer`.
    [[nodiscard]] bool IsCovered(model::NetIndex net, std::int32_t layer,
                                 const std::vector<model::Point>& samples) const;

    [[nodiscard]] bool AreFillsUsed() const noexcept { return m_areFillsUsed; }
    [[nodiscard]] bool ArePadsUsed() const noexcept { return m_pads != nullptr; }

private:
    [[nodiscard]] bool IsInPad(model::NetIndex net, std::int32_t layer, model::Point point) const;
    // The net's fill polygons on the layer, each its rings.
    [[nodiscard]] std::vector<std::vector<std::vector<model::Point>>> FillsOf(model::NetIndex net,
                                                                              std::int32_t layer) const;

    const model::Board* m_board;
    const model::Copper* m_copper;
    const model::RoutingFacts* m_pads;
    bool m_areFillsUsed;
};

} // namespace perfboard::analysis
