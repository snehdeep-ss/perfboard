# What Loom 0.9 leaves on One-Air-Max, and where its vias come from (2026-11-11)

**Questions (the user, after M7-T12h):**
1. Which connections are left on One-Air-Max, and why (B355)?
2. Where do the vias come from, and how do we cut them toward Freerouting's (B346, B352)?
3. Where is check 2's 0.73 s (B350)?

**Short answers.**
1. **Our search never fails.** In about 2,900 tries on the four placements it found a path every time. Connections are
   left for two other reasons:
   - **KiCad's router refuses the path we found** (21 of the 71 left), in two ways. It stops short of the end pad:
     our search stops anywhere inside the pad's box, often at a corner, and KiCad's router must reach the pad's centre
     point (on seed 2 it stopped 0.6 to 0.8 mm short). Or it draws the path, and the route is then dropped for a
     loose end.
   - **Churn** (50 of the 71). A try draws its connection through another one, which is taken out and drawn again
     through a third. In every pass the tries kept and the connections taken out are almost equal. The cause is the
     search's **3 mm window**: it always holds a way through other copper, so the search never looks further out for a
     free way round. All of the tries used the 3 mm window; the 10 mm one was never reached.
2. **Vias come from the search passes, not from the first pass.** Only 15 to 25 connections need a via at all (their
   pads share no layer). A connection drawn by a search pass carries about 2 vias. The price to go through other copper
   rises every pass and the via price doesn't, so hopping to the other layer wins more and more often. The plan adds a
   second, smaller share: it charges 3 times as much for a step against a layer's preferred direction, the same as a
   via.
3. **Check 2:** of 10.73 s, the shove retry is 4.4 s (it draws 6 of 11), the search passes and the via clean-up 3.8 s
   (3.4 s of it searching), the first pass 1.9 s, the import 0.5 s.

A wide window, writing the found path ourselves, and dearer vias took One-Air-Max from 6 / 19 / 17 / 26 left to
0 / 4 / 4 / 4 in one try run (Freerouting: 9 / 2 / 8 / 15). Vias fell to 1.7 to 2.1 times Freerouting's on One-Air-Max and
**below** Freerouting's on multichannel. The price is search time. These are try runs, not measured results: see "How far
to trust this".

## How it was measured
- Loom 0.9 at `34eb4eb`, with temporary code (never committed; the patch and every run are kept in
  `build/m7-investigation-2026-11-11/`). A trace wrote one line per drawing try, per search try and per stage. Switches
  read from the environment changed one thing at a time.
- **The trace changes nothing:** the four traced One-Air-Max runs gave T12h's track lists (`80d951a7`, `20a9db0c`,
  `335d0cbd`, `e80192eb`).
- Freerouting was run again on the engineer's placement and seed 1, to read its vias per net from its session text.
- The runs ran two to eight at a time while builds also ran. **So counts can be trusted, times can't.** Each variant ran
  once.

## 1. What is left, and why (B355)
"Left" in this table is Loom's own count: 7 / 19 / 18 / 27. KiCad's count after the refill is 6 / 19 / 17 / 26 (a pour
joins a pair on three placements); the try-run tables below use KiCad's, except where they say "Loom's count".

| Placement | Left | No path found | Path found, KiCad's router didn't draw it | Drawn, then taken out by a later try |
|---|---|---|---|---|
| engineer's | 7 | 0 | 6 | 1 |
| seed 1 | 19 | 0 | 9 | 10 |
| seed 2 | 18 | 0 | 2 | 16 |
| seed 3 | 27 | 0 | 4 | 23 |

- **Which nets:** signals, not pour islands. On the engineer's placement: BAT2, VBAT+, SCL, SW1 (the solar charger),
  one GND, U2's MODE pin, U5's BATP. On the seeds: SDA, SCL, USB+, the enable lines, and many pins of U5. So exit
  check 1's "only pour islands" doesn't hold for any placement.
- **Why KiCad's router refuses a found path:**
  - Over all refused tries, by the trace's two marks: stopped near the end pad 22 / 35 / 10 / 2 (the engineer's
    placement, seeds 1–3), drawn and then dropped 11 / 37 / 5 / 33, other 5 / 11 / 0 / 2. So on seed 3 nearly every
    refusal is "drawn, then dropped".
  - Seed 2's trace also had where and why: all 10 that stopped had the head 0.64 to 0.81 mm from the pad's centre
    point, and the path itself ended inside the pad's box, 0.36 to 0.61 mm from the centre: at a corner. The 5 dropped
    ones were dropped for a loose end.
  - Moving the search's end to the centre point would help only the first kind. Writing the path ourselves (section 3)
    covers both.
- **Churn, in numbers** (seed 1): pass 1 kept 188 tries and took out 189 connections; pass 8 kept 55 and took out 46.
  Over 10 passes: 904 tries for 30 connections gained.
- **Where the churn is:** at the fine-pitch chips. On seed 1, U5 (the solar charger, 34 connections) is at an end of 219
  of the 508 tries kept in passes 3 to 10; then U6, U8 and U4. On seed 3: U5, U8, U4.

## 2. Where the vias come from (B346, B352)
One-Air-Max has nearly every part on the bottom: 456 of 492 connections start on a bottom-only pad. Both routers use
the top and bottom layers only (the two inner layers are planes).

| Placement | Connections that need a via | Vias after the first pass and the retry | After the passes | After the clean-up | Freerouting |
|---|---|---|---|---|---|
| engineer's | 15 | 251 | 357 | 312 | 130 |
| seed 1 | 21 | 376 | 563 | 516 | 247 |
| seed 2 | 25 | 320 | 444 | 402 | 227 |
| seed 3 | 21 | 373 | 568 | 517 | 243 |

- **By who drew the final copper** (the engineer's placement): 341 connections from the first pass carry 109 vias; 103
  connections from the search passes carry 187. On seed 3: 257 carry 134, and 174 carry 399.
- **The clean-up can't help much** (B352): of 164 to 234 connections with vias, it finds a path with no via for 22 to
  28. For 118 to 181 it finds none within 3 mm without passing other copper.
- **Against Freerouting, net by net** (the engineer's placement): Loom has more vias on 44 nets (193 more) and fewer on
  6. GND alone: 55 against 4. But Freerouting leaves 9 GND connections undone there, and Loom draws them.
  Freerouting's tracks are longer on the bottom and shorter on the top (3,054 / 1,381 mm against Loom's 2,853 / 1,723):
  it goes the long way round on one layer where Loom hops.

## 3. What the try runs showed
One-Air-Max, left (vias). One run each, busy machine.

| Variant | Engineer's | Seed 1 | Seed 2 | Seed 3 |
|---|---|---|---|---|
| Loom 0.9 (measured) | 6 (312) | 19 (516) | 17 (402) | 26 (517) |
| Freerouting (T12p) | 9 (130) | 2 (247) | 8 (227) | 15 (243) |
| "Tabu": a pass may not go through what it just drew | 0 (339) | 20 (558) | 17 (479) | 18 (582) |
| **A:** 10 mm window first, and we write the path ourselves | 2 (295) | 10 (534) | 1 (432) | 9 (562) |
| **B:** A, plan via 300 → 900, search via 2 → 6 mm | **0 (262)** | **4 (414)** | **4 (381)** | **4 (498)** |
| C: B without the shove retry | 1 (257) | 9 (400) | 2 (384) | 9 (441) |
| D: B with the search's via price times the pass number | 3 (232) | 11 (365) | 8 (340) | 13 (383) |

Single steps, on one placement each:
- **The window alone** (seed 2): 17 → 4 left, 623 → 207 tries.
- **Writing the path ourselves alone** (the engineer's placement, Loom's count): 7 → 1 left. Of 246 paths, 205 went in with no
  collision by KiCad's own check; 41 collided (21 on the leg out of the first pad, 15 on the leg into the last pad, 4 on
  a middle track, 1 on a via) and went to KiCad's router as now, which drew all but one. A written path cost about 1 ms; a path drawn
  by KiCad's router about 60 ms.
- **The plan's via price alone** (the engineer's placement, with tabu): vias after the first pass and the retry 251 → 154.
  The total barely moved (339 → 338), because the search passes then added more.
- **The search's via price alone** (2, 6, 12 mm, with tabu and the dearer plan via): the search passes' connections kept 244, 252
  and 274 vias. A flat price doesn't cut them.
- **Tried and dropped:** tabu (good on the engineer's placement only), a price on each chip pad's way out (seed 2:
  7 left at 3 mm, 17 at 10 mm), no preferred direction in the plan (a much slower first pass, 2 left, 362 vias).

Multichannel, one run at a time (traced, so a little slow):

| Placement | Loom 0.9: left, vias, time | B: left, vias, time | Freerouting: vias, time |
|---|---|---|---|
| engineer's | 0, 83, 11 s | 0, **49**, 7 s | 69, 25.9 s |
| seed 1 | 0, 83, 4 s | 0, **40**, 17 s | 72, 14.5 s |
| seed 2 | 0, 87, 4 s | 0, **41**, 14 s | 66, 15.3 s |
| seed 3 | 0, 69, 4 s | 0, **32**, 23 s | 63, 15.1 s |

- **The cost of the wide window:** a search's window grows from about 0.2 to about 1 million cells a layer. A try's
  search goes from a median of 59 ms to 282 ms on seed 2 (the slowest 6 s), and from 63 s to about 300 s summed. With B
  the dearer plan via also sends more connections to the search (18 to 33 on our multichannel placements, none before).

## How far to trust this
- One run per variant, on a busy machine, with temporary code. The counts point the way; they aren't results.
- **No full DRC was run on the paths we wrote ourselves.** Each written piece passed KiCad's router's own collision
  check, and "left" is KiCad's count after the import. The route bar's copper check must confirm it.
- The written paths' first and last legs ran at any angle from the pad's centre point to the path. A real version ends
  the search at the centre point.
- B's prices (900, 6 mm, 10 mm) were tried once each, not tuned. D shows the trade: fewer vias, more left.
- Not tried: joining a net anywhere on its own copper, as Freerouting does (today a connection is always pad to pad),
  (B356), and pushing copper aside instead of taking it out (B358). Both are the likely rest of the via gap on One-Air-Max.
