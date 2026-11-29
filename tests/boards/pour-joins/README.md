# pour-joins: the power and ground joins' known-answer board (L1-V2)

Made by `make-board.py` (run it again after a change; never edit the board by hand). KiCad 9's format, 4 copper
layers, 40 x 30 mm (from (10, 10) to (50, 40) mm). No tracks; the pours are not filled (a route refills them).
The rule it tests: `docs/plan/milestones/M7c-loom-stage2.md`, "T6a's rule and design (L1-V1, 2026-11-19)", and
`src/perfboard/solvers/PourJoins.hpp`.

## What is on it
- **Layers:** F.Cu, In1.Cu (typed "power": Loom draws no track there), In2.Cu, B.Cu.
- **Pours:** GND on In1.Cu over the whole board (the plane); +3V3 on B.Cu over the right half (x 30 to 50);
  VBUS on F.Cu in the lower left corner (x 10 to 18, y 32 to 40). A keepout that forbids vias (only) on all
  layers inside U1's left row: x 28.75 to 30, y 22.5 to 27.5.
- **Net classes** (`pour-joins.kicad_pro`): POWER (track 0.4, clearance 0.15, via 0.8 / 0.4 mm) for GND, +3V3
  and VBUS; Default (0.2 / 0.15, via 0.6 / 0.3 mm) for the rest. The board's own minimum track width is KiCad's
  default.
- **U1** at (30, 25): two rows of 8 SMD pads, each 1.5 x 0.3 mm (long along x), 0.5 mm pitch. The left row at
  x 28 (pins 1 to 8, y 23.25 to 26.75 down): S1, S2, **GND**, S3, S4, **VBUS**, GND, GND. The right row at x 32
  (pins 9 to 16, y 26.75 to 23.25 up): S5, S6, **+3V3**, S7 to S11.
- R1 and R2 (0603) left of U1 on S1 and S2, R3 and R4 right of it on S5 and S6; C1 (0603, GND and +3V3) at
  (36, 33); J1, a through-hole pad on GND at (14, 14) (it joins the plane); J2, an SMD pad on VBUS at (14, 36),
  inside the VBUS pour; J3, a through-hole pad on +3V3 at (46, 14), inside the +3V3 pour (so that pour joins
  something besides U1.11's via: a via whose fill island holds nothing else of its net is not joined).

## The right answer, worked by hand
A 0.4 mm track on a pin's axis keeps exactly 0.15 mm from the pins beside it at 0.5 mm pitch (0.35 mm from the
axis to their copper, less 0.2 mm of half width); the search's corner margin then closes every cell in the pin.
So with POWER's 0.4 mm a pin between two pins of other nets is **walled in**; a 0.2 mm signal track is not.

| Pin | Net | Walled in? | Join |
|---|---|---|---|
| U1.3 | GND | yes (S2 and S3 beside it) | stub 0.3 mm (the pad's short side) west along the pin's axis, one straight leg from the pin's centre (28, 24.25) to (26.70, 24.25): 1.30 mm, 26 steps of 0.05 mm; via there into the GND plane on In1.Cu. East (toward the part's centre) the keepout forbids vias for 1.25 mm, and the first good place east is 2.40 mm away: west is shorter. |
| U1.6 | VBUS | yes (S4 and GND beside it) | none: VBUS has a pour on F.Cu only, the pin's own layer, so there is no via site (`no_site`, `no_pour_on_another_layer`). Nothing is placed (no stub without a via: the stub alone was taken out, BACKLOG B713), and the pin stays open. |
| U1.7 | GND | no: only one pin of another net beside it (pin 8 is GND too) | none |
| U1.8 | GND | no: at the row's end | none |
| U1.11 | +3V3 | yes (S6 and S7 beside it) | stub 0.3 mm west (toward the centre), one straight leg from (32, 25.75) to (30.70, 25.75): 1.30 mm; via there: 0.55 mm from the pin's end (0.4 radius + 0.15 clearance), outside the keepout (it ends at x 30; the via's copper starts at 30.30), and inside the +3V3 pour on B.Cu by more than the via's radius plus the pour's smallest width (30.70 - 0.65 = 30.05 > 30). |
| the S pins | signals | no (0.2 mm tracks fit) | none |

So: **3 pads walled in, 2 vias down to a pour**, and U1.6 with no join (walled in, no pour on another layer:
nothing placed, it stays open). After the route KiCad's count of what is left is **1** (U1.6 to J2, VBUS), and a
full DRC finds no copper finding of check 4's types on Loom's copper. Each via's keep-clear ring (radius 0.4 mm
plus the pour's clearance 0.2 and smallest width 0.25: 0.85 mm from the via's centre) keeps other nets' copper out
on the pour's layer. With the joins off (today's Loom,
`SessionOptions::isJoiningPours` false) U1.3, U1.6 and U1.11 stay open: KiCad's count is at least 3.

Variants the integration test makes from a copy (`tests/integration/kernel/LoomPourTest.cpp`):
- the GND plane set to "pads not connected": GND has no pour for the rule, so U1.3 is a walled-in signal pad with
  no join (2 walled-in pour pads, 1 via);
- a keepout that forbids pours on In1.Cu where U1.3's via lands: the plan does not see it (the rule looks at
  pads, holes and pours only), the trial after the drawing finds the via not joined; the via goes, and the stub
  is cut back to where a path of GND starts on it, or goes whole: no free track end either way;
- a rule file (`.kicad_dru`) that joins every via to the zones by thermal spokes: both vias are still found joined;
- a frame of keepouts round U1.3's via that cuts an island out of the plane, which keeps its islands
  (`island_removal_mode 1`): the island holds only that via, so it is found not joined;
- with the fallback on: the joins are drawn once (the fallback holds them locked);
- a pour's smallest width below 0: the route still runs.
