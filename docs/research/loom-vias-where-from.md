# Where Loom 2.0's vias come from on the rows stage 1 missed (2026-11-17, M7c-T4)

In 2026-11 one board's results were taken out of this note (it is no longer used); the rest is as measured.
The plan's gate GA reading (M7c) quotes this note's first totals, over five rows (E = 523, (a) 48.0 %); the
totals here are over the four rows left.

**Questions (M7c's plan: "The count's items" 1 to 7, and gate GA):** why does Loom 2.0 put more vias than Freerouting
on One-Air-Max (four placements), and which of gate GA's causes carries the excess?

**Short answers.** (One-Air-Max's four placements, each via with the step that drew it. Rows below: OAM is One-Air-Max.)
1. **The excess is E = 498 vias** (net by net, Loom's vias over Freerouting's where Loom has more). The plain gap is
   344 (Loom 1,191 against Freerouting 847 on the four).
2. **Power and ground carry the most: (a) 232 of 498 (46.6 %).** 152 sit on the 5 nets with a plane on an inner
   layer (30.5 % of E), 80 on nets with only local pours on F.Cu and B.Cu (16.1 %). 73 of the 232 sit on nets
   Freerouting left open.
3. **On signal nets: the plan (d) 148.7 (29.9 %), push aside (b) 95.9 (19.3 %).** Clean-up (c) 13.9 (2.8 %), the
   price of finishing (e) 5.0 (1.0 %), other 2.6 (0.5 %). Stage not known, unassigned and unread: 0.
4. **The plan plans fewer vias than Loom draws on One-Air-Max** (110 against 228, 208 / 331, 162 / 305, 222 / 327),
   and fewer than Freerouting puts in (130, 247, 227, 243).
5. **Loom's extra vias buy little length.** On the nets where Loom has more vias, its track is 0.3 %, 8.4 %, 0.6 % and
   0.1 % shorter than Freerouting's on One-Air-Max's four placements.

## What changed since the first version of this note (same day)
The first version had Freerouting on two rows only and an old trace. What it got wrong or could not say:
- **"Stage not known" was 29.5 % of E on the two rows. It is now 0 on all four.** The trace now names the line that
  drew each via (B438, `be08fae`), so a re-draw or a take-out hides nothing.
- **"(b) push aside: 0" was wrong.** The old trace could not show (b). On the same two rows it is now 12.6 and 31.3.
  (d) on them went from 52.0 to 82.1. (a), (c) and (e) did not change: they don't need the stage.
- **"No via came from the search passes" was wrong** for the same reason. The passes and "drawn again at once" drew
  67, 187, 131 and 207 vias on the four rows.
- **The plan's own vias** (B433) could not be had. They are now in the trace (`planned_vias`).
- **One-Air-Max's seeds 2 and 3 had no Freerouting half.** They have one now.

## How it was measured
- **Two chains on a cloud machine** (AMD EPYC 7B13, 16 threads), each TERMINATED after:
  - **Chain 1** (09:25 to 10:06 UTC): the kernel setting of B437 applied (the user's Q38 a); Freerouting routed the
    missing rows into `build/loom-vias/m7c-t4/` (`scripts/loom-vias.sh make --add`): One-Air-Max seed 2 (227
    vias, 8 left, session `9bae3778…`) and seed 3 (243, 15 left, `4e8bb2c8…`).
    Each session equals the saved row's (compared by hand: `made.json` holds no saved session hash). The engineer's
    placement and seed 1 keep their saved sessions (`b97fd70e…`, 130 vias, 9 left; `2253819a…`, 247 vias, 2 left);
    the first was routed again in this chain and gave the same session (M7c-T2's line, `build/loom-vias/m7c-t2-fr/`).
  - **Chain 2** (10:17 to 10:46 UTC): the engine with the new trace lines, built and tested; the count made again
    with the kept engine `build/Release/kept/b438/perfboard-engine` (sha256 `bb020b1cdd17…`). It was built from a
    throwaway commit `b802f9f` (main `728e744`, B438's change and M5-T5's work in the tree); its Loom code is that of
    `be08fae`. The run folder: `build/loom-vias/m7c-b438/` (`sheet.md`, `sheet.json`, `made.json`, `runs.jsonl`; not
    in git). Freerouting's results were given with `--freerouting-file`, one per placement, from `m7c-t4/`
    (`--freerouting-from` does not find them: B439 point 5).
- **The hashes:** Loom routed each placement three times, twice with `--loom-trace` and once without. On every
  placement the three track-list hashes are equal and equal the measured run's (M7b-T15): `23f280de`, `009ee4e0`,
  `f928d92f`, `0af11f74`. So **the new trace lines change no route.** Two traced runs of each placement
  give the same trace once the time keys (`ms`, `plan_ms`) are dropped (1,618, 2,635, 2,226 and 2,651 lines).
- **The new trace lines** (`src/perfboard/kernel/README.md`, the `LoomTrace.hpp` row; the header of
  `adapters/mcp/src/d1demo/viacount.py`): `new_vias` on each `try` line (the vias that try wrote); `new_vias` and
  `same_vias` on a kept fallback `draw` line; a `final_via` line for each via that stands (and the connection it was
  made for); a `final` line for each connection (`state`, `chain_vias`: the vias on the engine's own chain between its
  pads, `chain_came_on`, `planned_vias`); `planned_vias` on the `route` line. The last line that names a via's number
  drew it, so each via gets the stage of that line.
- **The tool's rule:** the final copper is the truth. Each connection's vias are those on the engine's own chain
  between its pads; a via goes to the first connection, in drawing order, whose chain uses it.
- **The self-check (gate GA's line 5) holds on all four:** stage not known 0, unassigned 0, unread 0. Every final via
  has the line that drew it (228, 331, 305, 327). `final` lines: 492 on each One-Air-Max row. The tool's own walk
  would give another chain on 0 connections on One-Air-Max. No fallback `draw` line appears on these placements.
- **The cross-check, not a gate:** the trace's own count (a try's `vias`) agrees with the copper on 464 / 428 / 417 /
  412 of 492 connections. A try counts only the path it drew; that is why the copper
  decides.

## 1. The floor
| Placement | Connections whose pads share no routable layer (nets) | Nets that need at least 1 via (pour + signal) | Loom's vias |
|---|---|---|---|
| OAM engineer's | 17 (14) | 14 (8 + 6) | 228 |
| OAM seed 1 | 22 (13) | 14 (8 + 6) | 331 |
| OAM seed 2 | 25 (13) | 14 (8 + 6) | 305 |
| OAM seed 3 | 22 (13) | 14 (8 + 6) | 327 |

One-Air-Max's floor is 14 vias (Freerouting has 130 to 247).

## 2. Net by net, and vias by kind (nets with a pour / signal nets)
| Placement | Loom | Freerouting | Engineer's board | Gap: pour / signal | Nets where Loom has more (vias) / fewer (vias) |
|---|---|---|---|---|---|
| OAM engineer's | 90 / 138 | 44 / 86 | 322 / 88 | +46 / +52 | 37 (+121) / 12 (-23) |
| OAM seed 1 | 133 / 198 | 69 / 178 | 322 / 88 | +64 / +20 | 40 (+130) / 25 (-46) |
| OAM seed 2 | 117 / 188 | 79 / 148 | 322 / 88 | +38 / +40 | 39 (+114) / 18 (-36) |
| OAM seed 3 | 127 / 200 | 77 / 166 | 322 / 88 | +50 / +34 | 37 (+133) / 24 (-49) |

- The largest gaps are on GND on every row (+23, +17, +18, +20), then PGND (+9, +12, +7, +12) and /SCL (+6, +7,
  +7 on three rows); +5V on seed 3 (+12).
- **Track length** (from the sheet's per-net mm, summed; Freerouting's rows are not all finished, see item 3):

| Placement | Loom mm (B.Cu / F.Cu) | Freerouting mm (B.Cu / F.Cu) | Nets where Loom has more vias: Loom / Freerouting mm |
|---|---|---|---|
| OAM engineer's | 4,355.5 (2,450.2 / 1,905.3) | 4,435.7 (3,054.6 / 1,381.1) | 3,183.7 / 3,192.7 (0.3 % shorter) |
| OAM seed 1 | 5,147.0 (2,904.8 / 2,242.2) | 5,527.1 (3,305.7 / 2,221.4) | 3,452.4 / 3,770.2 (8.4 % shorter) |
| OAM seed 2 | 5,082.6 (2,938.1 / 2,144.5) | 5,160.9 (3,157.1 / 2,003.8) | 3,044.6 / 3,063.0 (0.6 % shorter) |
| OAM seed 3 | 5,300.7 (2,887.7 / 2,413.0) | 5,294.9 (3,178.5 / 2,116.4) | 3,426.7 / 3,429.2 (0.1 % shorter) |

  Only seed 1 shows extra vias that come with clearly shorter track.

## 3. Like for like (nets Freerouting left open)
| Placement | Open connections (nets) | Loom / Freerouting vias on those nets | Gap / without those nets | Of (a)'s excess on them |
|---|---|---|---|---|
| OAM engineer's | 9 (GND 9) | 27 / 4 | +98 / +75 | 23 |
| OAM seed 1 | 2 (/Solar_module/BTST2, Net-(USB1-CC1)) | 3 / 1 | +84 / +82 | 0 |
| OAM seed 2 | 8 (GND 5, Net-(D4-K), Net-(U8-OSCI), Net-(USB1-CC1)) | 29 / 9 | +78 / +58 | 18 |
| OAM seed 3 | 15 (GND 13, PGND 1, /Solar_module/PROG 1) | 51 / 18 | +84 / +51 | 32 |

73 of (a)'s 232 sit on nets Freerouting left open: there Freerouting's low count is partly unfinished work.

## 4. By stage (each via by the line that drew it; connections / vias)
| Placement | First pass | Later passes | Drawn again at once | Clean-up | Several stages | Planned (the plan) | Freerouting |
|---|---|---|---|---|---|---|---|
| OAM engineer's | 389 / 161 | 45 / 31 | 38 / 36 | 12 / 0 | 8 / 0 | 110 | 130 |
| OAM seed 1 | 287 / 144 | 111 / 98 | 73 / 89 | 7 / 0 | 14 / 0 | 208 | 247 |
| OAM seed 2 | 338 / 174 | 76 / 62 | 64 / 69 | 5 / 0 | 9 / 0 | 162 | 227 |
| OAM seed 3 | 269 / 120 | 130 / 113 | 74 / 94 | 3 / 0 | 16 / 0 | 222 | 243 |

- Drawn by Loom: 228, 331, 305, 327 (the first three stage columns add up to it). No via comes from the clean-up,
  a thermal repair or the fallback on these rows. "Several stages": a connection whose vias came from more than one
  step; each via is counted in its own step's column.
- **The first pass alone draws more than the plan plans** on One-Air-Max's engineer's placement and seed 2 (161
  against 110, 174 against 162); on seeds 1 and 3 it draws fewer (144 against 208, 120 against 222), and the later
  passes add 98 and 113. Whether the search leaves the plan, or the plan is wrong, needs a read connection by
  connection (the `final` lines carry both numbers); not done here.

## 5. By shape
| Placement | Connections with 0 / 1 / 2 / 3+ vias / no path | Down and up pairs | They hop over 0 / 1 / 2 / 3+ other-net pieces |
|---|---|---|---|
| OAM engineer's | 368 / 15 / 95 / 14 / 0 | 95 | 3 / 27 / 25 / 40 |
| OAM seed 1 | 304 / 35 / 127 / 26 / 0 | 127 | 1 / 35 / 18 / 73 |
| OAM seed 2 | 299 / 35 / 141 / 17 / 0 | 141 | 3 / 31 / 30 / 77 |
| OAM seed 3 | 295 / 33 / 140 / 24 / 0 | 140 | 4 / 28 / 32 / 76 |

Over the four rows: 503 down and up pairs. **11 (2.2 %) hop over nothing**: a clean-up could take them. 121 hop over
1 piece (24.1 %), 105 over 2 (20.9 %), 266 over 3 or more (52.9 %). "Hops over" is a stand-in: the straight line
between the two vias, on the layer left. A detour round the pieces is not seen.

## 6. By place (vias within 3 mm of the pad boxes of U5, U6, U8, U4; near / elsewhere)
| Placement | Loom | Freerouting | Engineer's board (its own placement) |
|---|---|---|---|
| OAM engineer's | 33 / 195 | 22 / 108 | 39 / 371 |
| OAM seed 1 | 60 / 271 | 48 / 199 | 39 / 371 |
| OAM seed 2 | 53 / 252 | 40 / 187 | 39 / 371 |
| OAM seed 3 | 59 / 268 | 48 / 195 | 39 / 371 |

Near the chips Loom has 11 to 13 more than Freerouting; elsewhere 65 to 87 more: most of the gap is elsewhere.

## 7. The engineers' boards
One-Air-Max 410 vias (322 on nets with a pour, 88 on signal nets). Loom's total is under the engineer's on every row; on One-Air-Max's signal nets it is over the engineer's 88 on all four placements (138 to 200).

## Cause (a), split by where the pour is
A hand script, `build/loom-vias/m7c-b438/split_a.py` (not committed), reads each net's zones from Loom's saved copy.
"Plane": the net has a zone on a layer Loom may not route on (One-Air-Max's In1.Cu and In2.Cu): GND, PGND, BAT- and
+3V3 (zones on F.Cu, B.Cu and an inner layer) and +5VUSB (In1.Cu only). "Local": every zone on F.Cu or B.Cu (18 nets on
One-Air-Max).

| Placement | Plane nets: Loom / Freerouting / excess | Local-pour nets: Loom / Freerouting / excess |
|---|---|---|
| OAM engineer's | 55 / 16 / 39 | 35 / 28 / 12 |
| OAM seed 1 | 74 / 37 / 39 | 59 / 32 / 28 |
| OAM seed 2 | 72 / 48 / 30 | 45 / 31 / 20 |
| OAM seed 3 | 79 / 39 / 44 | 48 / 38 / 20 |
| **Four rows** | **excess 152 (30.5 % of E)** | **excess 80 (16.1 % of E)** |

The engineer's board has 270 vias on the plane nets and 52 on the local-pour nets. **A via down to a plane (T6a) can
only help the plane kind.** Even there, a zone on an inner layer does not prove the plane reaches every pad of the net
(In1.Cu holds both +3V3 and +5VUSB); not checked.

## Gate GA's table (One-Air-Max's four rows)
| Cause | OAM engineer's | Seed 1 | Seed 2 | Seed 3 | Four rows | Share of E |
|---|---|---|---|---|---|---|
| (a) power and ground | 51.0 | 67.0 | 50.0 | 64.0 | 232.0 | 46.6 % |
| (d) the plan | 54.6 | 27.5 | 38.7 | 27.9 | 148.7 | 29.9 % |
| (b) push aside | 12.6 | 31.3 | 16.9 | 35.1 | 95.9 | 19.3 % |
| (c) clean-up could do it | 2.9 | 2.0 | 5.9 | 3.2 | 13.9 | 2.8 % |
| (e) the price of finishing | 0.0 | 2.0 | 2.0 | 1.0 | 5.0 | 1.0 % |
| other | 0.0 | 0.2 | 0.5 | 1.8 | 2.6 | 0.5 % |
| stage not known, unassigned, unread | 0.0 | 0.0 | 0.0 | 0.0 | 0.0 | 0.0 % |
| **E** (the gap) | 121.0 (+98) | 130.0 (+84) | 114.0 (+78) | 133.0 (+84) | **498.0** (+344) | |

Each row's numbers are rounded to 0.1, so a "Four rows" sum can differ by 0.1 from adding the four cells. (a) to (d)
together: 98.5 %. (a) is the largest cause on three rows; on the engineer's placement (d) is a little
larger (54.6 against 51.0). The lead's reading is in the plan (M7c, "Gate GA: the lead's reading").

## How far to trust this
- The counts are exact for the copper (the hashes, the self-check). The stage of every via comes from the line that
  drew it, so the causes no longer rest on a guess. "Hops over" is still a straight-line stand-in, so (b) against (c)
  and (d) is a guide where a detour is involved. "Loop choice" (the tool's own walk, up to 8 connections) no longer
  matters: the engine's own chains are read.
- One Freerouting run per row. Three were routed on the build machine today and gave the saved rows' sessions (M7b's),
  so it routes there as on the laptop. Seed 1's saved session was replayed, not routed again.
- The track sums add mm rounded to 0.1.
