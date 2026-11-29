// WireTree: a net's wires in the form KiCad's clean-up leaves alone (M8b2-T5; the lead's rules: T2.8 rule 15
// in docs/plan/milestones/M8b2-readable-drawing.md, on the KiCad facts K1 to K7 of T2.4). Three helpers, with
// no KiCad: CountExits (KiCad's count of the "exits" at a point), CanonicalWires (the longest straight runs,
// cut and given a junction exactly where 3 or more exits meet) and PruneWires (no wire end that joins
// nothing).
//
// KiCad's count, read at our pin 137344c0 (eeschema/junction_helpers.cpp, AnalyzePoint, :32-288):
// - Every wire with an end at the point gives one exit for the way it leaves (a set of angles, so two wire
//   ends that leave the same way give one).
// - A wire that passes through the point gives two exits, its two ways, but only when something "breaks" the
//   point: a wire ends there, a symbol has a pin there, or a label sits there (:236-266, :268-277). A label
//   itself gives no exit.
// - Every symbol with a connectable pin at the point gives one exit of its own (:226-233). One per symbol,
//   not per pin: SCH_SYMBOL::doIsConnected (sch_symbol.cpp:4659-4680) says "yes" once for any of its pins
//   there, and skips pins of KiCad's type no_connect. So two stacked pins of one symbol give one exit; each
//   unit of a part is a symbol of its own.
// - Before counting, wires that lie in one line through the point are merged (MergeOverlap), so two wires
//   that meet end to end in a line count as one wire passing through; but not when a junction dot is there
//   or when 3 or more wire ends already leave the point in different ways (:101-139).
// - 3 or more exits: KiCad calls the point a junction (:285). Its load repair and editor add a junction dot
//   there if none is (sch_screen.cpp:578-584, :1493-1540: K6), and its clean-up merges two wires in one line
//   that touch end to end unless the point is a junction, and removes a dot where fewer than 3 exits meet
//   (schematic.cpp:2624-2830, sch_line.cpp:548-652: K7).
//
// Every point and every wire is integer nm on the page. CanonicalWires and PruneWires take wires along x or
// y with both ends on the 1.27 mm grid and throw on any other (RequireGridWire); CountExits takes any wire.
#pragma once

#include "perfboard/schematic/SchematicGeometry.hpp"

#include <compare>
#include <cstdint>
#include <string>
#include <vector>

namespace perfboard::schematic {

// One straight wire from aNm to bNm.
struct WireNm
{
    PointNm aNm;
    PointNm bNm;

    auto operator<=>(const WireNm&) const = default;
};

// Points by y, then x (the drawing's order for points: T2.5 rule 3).
[[nodiscard]] bool YxLess(PointNm first, PointNm second) noexcept;

// The wire with its two ends in YxLess order.
[[nodiscard]] WireNm Normalized(WireNm wire) noexcept;

// Wires by their normalized ends: aNm by YxLess, then bNm by YxLess.
[[nodiscard]] bool WireYxLess(const WireNm& first, const WireNm& second) noexcept;

// A wire along x or along y, of length more than 0.
[[nodiscard]] bool IsStraight(const WireNm& wire) noexcept;

// Throws core::EngineException (k_Internal: such a wire comes from our own layout, a bug), naming the wire,
// unless it runs along x or y, has length
// more than 0 and has both ends on the 1.27 mm grid. A check that holds in Release too: the grid helpers
// below walk a wire step by step, and a wire of another form would never reach its end.
void RequireGridWire(const WireNm& wire);

// `point` lies on the wire, its ends included (any wire, diagonal too; exact whole-number test).
[[nodiscard]] bool IsOnWire(const WireNm& wire, PointNm point) noexcept;

// One connectable pin at a point, for KiCad's count: `symbol` names the symbol item it belongs to (a part's
// unit, a power symbol, a PWR_FLAG); KiCad counts one exit per symbol at a point. The caller leaves out pins
// of KiCad's type no_connect (KiCad skips them).
struct ExitPin
{
    std::string symbol;
    PointNm atNm;

    auto operator<=>(const ExitPin&) const = default;
};

// Everything on one page that KiCad's count looks at: every net's wires, the connectable pins, the label
// points (local, global, hierarchical) and the junction dots.
struct ExitItems
{
    std::vector<WireNm> wires;
    std::vector<ExitPin> pins;
    std::vector<PointNm> labels;
    std::vector<PointNm> junctions;
};

// KiCad's count of exits at `point` (above; K4). 3 or more: KiCad wants a junction dot there.
[[nodiscard]] std::int32_t CountExits(const ExitItems& items, PointNm point);

// One net's wires and junction dots, in the drawing's order: wires normalized and sorted by WireYxLess,
// points by YxLess.
struct NetWires
{
    std::vector<WireNm> wires;
    std::vector<PointNm> junctions;

    auto operator<=>(const NetWires&) const = default;
};

// The net's wires in the form KiCad's clean-up leaves alone (T2.8 rule 15, K7, K8): the same grid steps as
// `wires` (overlaps counted once), as the longest straight runs, each run cut only at a point where 3 or more
// exits meet (the ways its wire steps leave the point, plus one for each symbol of `pins` there), and a
// junction at exactly those points. No wire of length 0, no two wires that overlap or touch end to end in one
// line. The count is K4's for the net alone: `pins` are the net's own (another net's pin on its wire is a
// fault that CheckWiring finds, not a form). Wires along x or y, ends on the grid (PB_PRECONDITION).
[[nodiscard]] NetWires CanonicalWires(const std::vector<WireNm>& wires, const std::vector<ExitPin>& pins);

// The net's wires with every wire end that joins nothing taken away, back to the last kept point or the last
// point where 3 or more wire steps meet: a grid step is taken off while one of its two points is touched by
// no other step of the net and is not in `keep` (the net's pin ends and label points). What is left is the
// same whatever order the steps are looked at in. As the longest straight runs, not cut (CanonicalWires cuts
// them). Wires along x or y, ends on the grid (PB_PRECONDITION).
[[nodiscard]] std::vector<WireNm> PruneWires(const std::vector<WireNm>& wires,
                                             const std::vector<PointNm>& keep);

} // namespace perfboard::schematic
