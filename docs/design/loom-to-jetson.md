# Loom to a Jetson-class board: what it takes (proposed 2026-11-11)

**The goal (the user, 2026-11-11):** a router that fully routes a board of the NVIDIA Jetson or Thor class, at
professional quality, better than the best.

**Status:** answered by the user on 2026-11-11 ("all star": Q1 a, Q2 a, Q3 a, Q4 a; recorded in
`docs/plan/ROADMAP.md`, "The Jetson-class goal"). Each stage below becomes a milestone that the planner plans and the
user approves, as always. The numbers of sessions and the checks' limits here are still first thoughts, not plans.

**Said plainly first.**
- Today Loom (0.9, measured) routes a 2-layer audio board fully, and leaves 6 to 26 of 492 connections on a 4-layer
  sensor board, behind Freerouting on three of its four placements. A Jetson-class board is a
  different kind of job, not a bigger one of the same kind: most of its hard nets are fast pairs with rules, and
  Loom doesn't draw a pair yet.
- We believe no autorouter routes such a board fully today, and that engineers route them by hand with helper tools,
  over weeks. That is our belief, not something we tested: Freerouting has not been run on this board yet. So "better than the best" can't be a feeling. It must be a list of checks, written before measuring, against
  the engineer's own routed board.
- This is a long road: a guess of 75 to 110 sessions over four stages. The guess is weak beyond the first stage.

## The board, in numbers
Our test board is Antmicro's baseboard for the Jetson AGX Thor (`third_party/kicad/demos/jetson-agx-thor-baseboard/`,
tier "stress" in the corpus), routed by its engineers. Read from the board file and its project (2026-11-11):

| What | Jetson Thor baseboard | One-Air-Max (where Loom is today) |
|---|---|---|
| Size | 100 × 180 mm | about 100 × 70 mm |
| Copper layers | 10 (tracks on 6, the rest planes) | 4 (Loom routes on 2) |
| Parts, pads | 1,125 parts, 4,862 pads | 210 parts |
| Connections to route | 3,382 | 492 |
| Tracks as shipped | 19,835 pieces and 2,316 arcs, 3,235 vias | 1,654 pieces, 410 vias |
| Smallest track and gap | 0.1 mm and 0.1 mm | 0.15 mm and 0.1 mm |
| Vias | through, 0.45 mm with a 0.1 mm hole (as the file says; no factory drills that, so check before using it) | through, 0.8 mm |
| Fast pairs (two wires drawn side by side that carry one fast signal) | about 143 pairs (293 nets carry a pair class, a few of them single) in 6 classes: 85 Ω (DisplayPort, PCIe, SFP, USB 3) and 90 Ω (camera, USB 2) | none with rules |
| Rules of its own | width and gap per pair class, different on inner and outer layers; 1 mm from fast pairs to a pour | none |
| Largest parts | a 699-pin module connector, a 564-pin expansion connector, 0.4 mm pitch chips | one fine-pitch chip with 0.2 mm wide pads |
| Pours | 125 | 37 |

**Where Loom stands on it today** (measured 2026-11-11, a busy machine):
- The global plan takes about 95 s (One-Air-Max: about 0.25 s) and doesn't settle: 91 tracks over room after 30 rounds
  (One-Air-Max's doesn't settle either: 12 over, B321).
  It plans 2,858 vias (the engineers used 3,235).
- Loom itself was not run on it. With 3,382 connections, each search at today's speed, and no pairs, the run would
  take hours and its result would not be a usable board.

## What "professional quality" means, as checks
The judge is the engineer's own board and KiCad's DRC with the board's own rules. Proposed checks for the last stage,
to be fixed by the planner before any measuring:

1. **Complete:** every connection joined; nothing left but what the engineers also left to pours.
2. **Clean:** 0 errors in a full DRC with the board's own rules, no rule switched off. The engineers' own board's DRC
   counts are recorded first, as the baseline.
3. **Pairs are pairs:** every pair of the six classes is routed as a pair at its class's width and gap on each layer,
   side by side at that gap over most of its length (a number, set by the planner), with both halves changing layer
   together.
4. **Lengths:** within each group (a camera port's lanes, a PCIe link), the halves of a pair and the lanes match
   within the limits written as rules (KiCad's length checks, and its skew check: the length difference inside a
   group).
   - **Checks 3 and 4 would pass empty today.** The board's rules file gives each class's width and gap only as
     preferred values, which KiCad's DRC raises nothing from, and it has no length rule at all. So we must enter the
     limits ourselves, each with a named source (the interface's standard or the module's design guide), before these
     checks mean anything.
5. **Return paths:** no fast pair crosses a gap in its reference plane (the solid copper layer next to it, where its
   current flows back); a ground via sits by each layer change of a
   fast pair. This needs our own physics checks (M5b).
6. **Power:** every power track at least as wide as its current needs (the calculators, SK); plane nets joined by
   vias to their planes, not by long tracks.
7. **Against the engineers' board:** vias at most theirs (3,235), track length at most 10 % more, fast pairs no
   longer than theirs by more than a set share.
8. **Against Freerouting on the same start:** more connections, fewer vias, less time, if Freerouting finishes at all.
9. **Time:** a number set by the planner once Stage 2 has measured speed (a first thought: under one hour).
10. **The same board every time.**

A board that passes 1 to 6 and 10 is one an engineer could send to a factory. 7 to 9 are the "better" part.

## What must change in Loom
Seven pieces. The first is under way.

1. **Loom draws its own copper; KiCad judges it.** Today our search finds a path and KiCad's interactive router
   redraws it, one connection at a time, in one thread. M7-T12i makes Loom write the path itself. On the way to Jetson
   class, the first pass must do the same: one engine, our own exact clearances, KiCad's DRC as the judge after.
   This is also what lets searches run on several cores.
2. **Scale.** 7 times the connections, 2.5 times the area, 3 times the layers to route on, tracks half as wide.
   - The search goes coarse first, then fine in a corridor (M7-T12i starts it).
   - The global plan must settle on 10 layers: it needs each layer's job (which layers carry which direction and
     which pair class) decided first, and the room under dense parts counted properly (B321).
   - Regions of the board are searched at the same time and joined in a fixed order, so the result stays the same
     every time.
3. **How a net is joined up: join anywhere, and use the planes.** A net may join its own copper anywhere, not only pad to pad
   (B356). A ground or power pad goes down a via to its plane instead of along a track (B293). This is most of today's
   via gap, and on a 10-layer board it is how nearly every power pin is joined.
4. **Ways out of dense parts** (B297). A 699-pin connector and 0.4 mm chips need a planned escape: which pin leaves on
   which layer, in which direction, with vias in a pattern. Done before any other routing, as engineers do it.
5. **Fast signals** (B94). A pair is searched as one wide track (two widths and the gap) and then split, with the
   width and gap of its class on each layer, read from the board's rules. Both halves change layer together. Lengths
   are matched after routing by adding small waves where there is room. Fast pairs keep their distance from pours
   and never cross a plane gap.
6. **Negotiation on real copper.** Pushing a track aside instead of taking it out (B358), and a memory of where the
   board is crowded, so the passes settle instead of churning.
7. **Finish.** Tracks pulled tight, clean 45° corners or arcs, teardrops (a widened joint where a track meets a pad
   or via) where the factory wants them, and the
   physics checks (M5b) run as the last gate.

## The ladder: four stages, each with a board that proves it
Each stage ends on real boards with numbers, and each is useful by itself.

| Stage | What Loom can do after it | Proved on | Builds | A guess at size |
|---|---|---|---|---|
| **0** (M7-T12i, if its measured run confirms the try runs) | Routes multichannel fully (measured today) and One-Air-Max about as completely as Freerouting (try runs only: 0 / 4 / 4 / 4 left against 9 / 2 / 8 / 15; measured today: 6 / 19 / 17 / 26) | multichannel, One-Air-Max | M7-T12i | 3 sessions |
| **1** Better than Freerouting on 2 and 4 layers | Fewer vias than Freerouting, faster, the default router | multichannel, One-Air-Max, RoyalBlue (its fast pair routed as plain tracks) | piece 1 for every pass, piece 3, piece 6 | 10–15 |
| **2** Many layers, dense parts | Routes a 6-layer computer-module carrier but for its fast pairs; the global plan settles; searches on several cores | CM5 Minima (6 layers, 391 connections), the Jetson board's slow nets | pieces 2 and 4 | 20–30 |
| **3** Fast signals | Pairs, lengths and their rules, checked by KiCad's DRC and our physics | CM5 Minima fully, RoyalBlue's USB pair | piece 5, the rule book (M7-T13 to T21), M5b's physics | 25–35 |
| **4** Jetson class | The checks above on the Thor baseboard | Jetson AGX Thor baseboard, VME Wren as a second large board | piece 7, tuning, speed | 20–30 |

**What each stage needs from the rest of the roadmap:**
- Stage 3 needs the rule book (pair, length and skew rules) and M5b's first physics (return paths). Both are planned
  already; M5 resumes after stage 1 (the user's Q2 a).
- The placement decides the routing. Stages 2 to 4 are judged on the engineers' placement first. Our own placement of
  such a board is M6's work and a later question.

## Risks
1. **Two small boards taught us everything so far.** Each stage adds boards on purpose, and tuning is always by a rule
   committed first.
2. **Memory and time at 0.025 mm cells.** One layer of this board is 28.8 million cells. The coarse-then-fine search
   must work, or the cell size must follow the board's smallest gap.
3. **Our clearances must equal KiCad's** once KiCad's router no longer redraws (B357 found 5 differences in 246 paths).
   The DRC is the judge after every route, and any difference is a bug to fix, never a rule to switch off.
4. **Fast-signal quality needs physics we don't have yet** (M5b). Until then "professional" can only mean "the DRC's
   pair and length rules pass".
5. **It delays other work.** M5 (fast checks), M6 (placement), M8 (the harness's demo) all wait longer if the router
   goes first. The user chose stage 1, then M5, then stages 2 to 4 (Q2 a).
6. **"The best" we can't run.** Commercial routers need paid licences (the user's rule: free tools first). The claim
   we can prove is against the engineers' board and Freerouting.
