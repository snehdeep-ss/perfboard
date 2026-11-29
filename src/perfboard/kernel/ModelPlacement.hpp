// ModelPlacement: turns target poses found in our board model (M4, ADR-0014) into a normal Transaction of
// PlaceAt ops (M4-T7). It goes through the planner, one commit and the journal like any edit, so locks,
// range checks, undo and replay all work as usual. This is the "confirm" step M6's search will use: search in
// the model, then commit only the winner.
//
// Only parts whose target differs from the model (anchor, search angle or side) get an op, in part order,
// which is ID order (kicad::BuildModel sorts parts by ID). A part whose KiCad angle is off the 0.1° grid and
// whose target keeps its search angle gets no angle change: KiCad's exact angle stays.
//
// No KiCad: part of perfboard_kernel.

#pragma once

#include "perfboard/kernel/Transaction.hpp"
#include "perfboard/model/Board.hpp"

#include <span>
#include <string>

namespace perfboard::kernel {

// Where the search wants one part.
struct PartTarget
{
    model::PartIndex part;
    model::SearchPose
        pose; // anchor, and angle in tenths of a degree (any value: it is folded into (-180°, 180°])
    bool isBottom = false;

    bool operator==(const PartTarget&) const = default;
};

// A transaction (atomic, intent `intent`) with one PlaceAt op per target that differs from `model`, in part
// order; no ops if none differs. Each op names its part by its unique name (`Design::partNames`: the refdes,
// or "R2@1a2b3c4d" when a refdes repeats, so a journal and the harness's history show names; B212, TO_ENGINE
// item 21), or by its ID in the rare case the name doesn't lead back to it (ResolvePart); its op ID is
// "model:<part ID>". Every target's part must exist and appear once (checked, also in
// Release builds: a bad index is a caller bug). A locked part still gets its op: the planner rejects it
// (LOCKED) and, the transaction being atomic, nothing changes.
[[nodiscard]] Transaction MakePlacementTransaction(const model::Board& model,
                                                   std::span<const PartTarget> targets,
                                                   const std::string& intent = "model placement");

} // namespace perfboard::kernel
