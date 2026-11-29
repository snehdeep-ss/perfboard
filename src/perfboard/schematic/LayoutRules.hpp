// LayoutRules: the numbers of the readable drawing (M8b-2), each a named constant with its unit and the rule
// it serves (the lead's T2.5 rule 8 in docs/plan/milestones/M8b2-readable-drawing.md). They are starting
// values: they change only in T6a-2's tuning step (T2.9b, W8) or by the lead (k_labelRoomSteps also by
// T6a-1, inside its range). The wire router (M8b2-T5, T2.8) put its own here first; the placement (T6a-1)
// added the rest of T2.5's table and T3's measured boxes. T6a-2's tuning step (its round 3, kept; the plan's
// "M8b2-T6a-2 notes") set four of the router's: k_crossingPrice 16 to 8, k_visitLimit 40,000 to 160,000,
// k_maxWireSteps 120 to 200, k_maxCrossingsPerJoin 3 to 5. The router's own tests keep the start values.
#pragma once

#include "perfboard/schematic/SchematicGeometry.hpp"
#include "perfboard/schematic/SchematicPage.hpp"

#include <cstdint>

namespace perfboard::schematic {

// H2's area (T2.5 rule 6) is the sheet's own page's: SchematicPage.hpp's table (Q103 a: A3, A2 or A1). The
// layout, its checks and the wire router (RoutingGrid, since M8b2-T6a-2: B868) all take it from there.

// The router's prices, whole numbers (T2.8 rule 10): one grid step; a quarter turn on top of its step;
// straight through another net's wire on top of its step (16 at the start; 8 since T6a-2's tuning: a crossing
// then costs less than a detour of 8 steps round a block). Serve R3 (length, bends) and R2 (crossings).
inline constexpr std::int32_t k_stepPrice = 1;
inline constexpr std::int32_t k_bendPrice = 3;
inline constexpr std::int32_t k_crossingPrice = 8;

// The grid states one search may take off its queue (T2.8 rule 13): a count, never a clock, so the same
// design gives the same wires on any machine, and a search's time has a ceiling (exit check 6). 40,000 at
// the start; 160,000 since T6a-2's tuning (a search that ends at the limit takes about 4 times as long).
inline constexpr std::int32_t k_visitLimit = 160'000;

// The longest wire of one join, in steps: 254 mm (T2.8 rule 13; R3, readability). 120 (152.4 mm) at the
// start; 200 since T6a-2's tuning.
inline constexpr std::int32_t k_maxWireSteps = 200;

// A join's wire is at most k_detourTimes x the straight distance + k_detourPlusSteps, in steps, the straight
// distance being x plus y from the start terminal to the goal point reached (T2.8 rule 13; R3).
inline constexpr std::int32_t k_detourTimes = 2;
inline constexpr std::int32_t k_detourPlusSteps = 12;

// More crossings than this on one join's wire, and the join becomes a label (T2.8 rule 13; R2). 3 at the
// start; 5 since T6a-2's tuning.
inline constexpr std::int32_t k_maxCrossingsPerJoin = 5;

// ---- The placement (M8b2-T6a-1, T2.9): T2.5's table ----

// Every pin's first wire, straight out of its end, in steps (H3).
inline constexpr std::int32_t k_stubSteps = 2;
// The least length of a pin's room, in steps (10.16 mm at 8; H1, R1). T6a-1 may take it from 4 to 8 (T2.9,
// after its "Done when").
inline constexpr std::int32_t k_labelRoomSteps = 8;
// Between a part's body box and its two shown fields, in steps (H1).
inline constexpr std::int32_t k_fieldGapSteps = 1;
// How far from its wanted place a part may be put, in steps, x plus y (R4).
inline constexpr std::int32_t k_placeScanSteps = 60;
// Between a chip's footprint and a rail row, in steps (R4).
inline constexpr std::int32_t k_railRowGapSteps = 2;
// The free room between two blocks side by side, and between two rows of blocks, in steps (R2, R3).
inline constexpr std::int32_t k_blockGapSteps = 8;
inline constexpr std::int32_t k_rowGapSteps = 10;
// R4's 25.4 mm: the score's, not a tuning value.
inline constexpr std::int64_t k_groupRangeNm = 25'400'000;

// ---- The step's room for a changed net's label (M8b2-T8b; T2.11 rule 5b, the lead's rule of 2026-11-28)
// ----

// Step 2, a longer stub with a stagger: how many grid rows aside of its pin's lane the label may stand, in
// steps (7.62 mm at 6: past a neighbour pin's label box and the next one's).
inline constexpr std::int32_t k_labelStaggerRows = 6;
// Step 3, a free place near the pin: how far from the pin's end, along x and along y each, the label's place
// may be, in steps (50.8 mm at 40). The wire to it stays within the router's own limits.
inline constexpr std::int32_t k_labelFreePlaceSteps = 40;
// How many places one step (step 2, then step 3) may find for a label whose drawing then fails the page's
// checks before that step gives up on it. A place that failed is not tried again, by that step or the next.
inline constexpr std::int32_t k_labelPlaceTries = 4;

// ---- Text and symbol boxes, as T3 measured them in KiCad (the plan's "M8b2-T3 notes: the four
// measurements"; 1.27 mm text, KiCad 137344c0). "Along" is the way the text runs, "across" at right angles.
// ----

// One character of 1.27 mm text, the widest ("m"), and what a run of n characters adds on top: a shown
// field is n x 1.6933 + 0.2224 mm long and 2.0433 mm high.
inline constexpr std::int64_t k_charNm = 1'693'300;
inline constexpr std::int64_t k_fieldExtraNm = 222'400;
inline constexpr std::int64_t k_fieldHeightNm = 2'043'300;
// A field's row on the page (T2.9 A6): one text row of 2.54 mm.
inline constexpr std::int64_t k_fieldRowNm = 2'540'000;
// A local label: from 0.1588 mm behind its point, n x 1.6933 + 0.540 mm in all; across, from 2.0957 mm on
// its upper side (text along x: above the wire; along y: left of it) to 0.2652 mm on the other.
inline constexpr std::int64_t k_localBehindNm = 158'800;
inline constexpr std::int64_t k_localExtraNm = 540'000;
inline constexpr std::int64_t k_localUpperNm = 2'095'700;
inline constexpr std::int64_t k_localLowerNm = 265'200;
// A global label: from 0.0794 mm behind its point, n x 1.6933 + 3.716 mm in all, 1.3498 mm to each side.
inline constexpr std::int64_t k_globalBehindNm = 79'400;
inline constexpr std::int64_t k_globalExtraNm = 3'716'000;
inline constexpr std::int64_t k_globalHalfNm = 1'349'800;
// KiCad's mark round a shown pin's connection end, on every side: a body box holds each pin end grown by it.
inline constexpr std::int64_t k_pinMarkNm = 381'100;

} // namespace perfboard::schematic
