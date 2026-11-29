// EstimatedOverlaps (M5-T8b): parts with no courtyard of their own that overlap another part.
//
// KiCad's DRC skips a part with no courtyard, so two such parts put on each other give no finding at all. The
// model gives every such part an estimated courtyard (BoardBuilder.hpp: the box round its body lines on the
// fab layer and its pads' copper, plus a margin; D1-T5). Two parts on one side whose courtyard boxes overlap,
// at least one of them estimated, are an estimated overlap: a warning, never an error, and not a KiCad rule.
// Pairs where both courtyards are KiCad's are left to KiCad's own check (courtyards_overlap). Boxes that only
// touch share no area and are no overlap (an estimate is not exact enough to judge a touch).
//
// M5-T13 (B600), the rule, written before it was built (narrowed by the lead after the review, to M5-T11's
// finding): a part with no courtyard of its own takes no part in an estimated overlap if it has no pad at all
// (art, a logo) or exactly one pad, and that pad is a plated through hole (a via made a footprint:
// tinytapeout's stitching vias, set under other parts on purpose). A one-pad SMD part (a test point, a
// fiducial) and a bare mounting hole (NPTH) keep their estimate. Known, and hidden by the rule: a
// one-through-pad part set under a connector on purpose and one set there by mistake look the same. A pad
// that lands on another part's copper is still a KiCad finding (clearance, shorting_items). The model keeps
// its estimate for the placement search (BoardBuilder.hpp): this changes the warning only.
//
// A stopgap until real courtyards come for such parts (B53, M6). It reads the parts where they stand now (the
// model at the head), unlike Decoupling's fixed pairs. Plain C++ on the model: no KiCad.

#pragma once

#include "perfboard/model/Board.hpp"

#include <cstdint>
#include <span>
#include <vector>

namespace perfboard::analysis {

struct EstimatedOverlap
{
    model::PartIndex first;  // the lower index of the two
    model::PartIndex second; // the higher
    model::Box shared;       // where their courtyard boxes overlap, board axes
    std::int64_t areaNm2 = 0;

    bool operator==(const EstimatedOverlap&) const = default;
};

// Every estimated overlap on `board`; with `scope` not empty, only the pairs with a part of it. Sorted by
// (first, second), each pair once. Courtyards are boxes, at odd angles the box of the turned box
// (model::CourtyardBox).
// The rule above, for one part: true when the part takes no part in an estimated overlap.
[[nodiscard]] bool IsLeftOutOfEstimatedOverlaps(const model::Board& board, model::PartIndex part) noexcept;

[[nodiscard]] std::vector<EstimatedOverlap>
FindEstimatedOverlaps(const model::Board& board, std::span<const model::PartIndex> scope = {});

} // namespace perfboard::analysis
