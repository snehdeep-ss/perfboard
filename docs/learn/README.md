# Learn PCB design: from zero to think tank

A course for people who are quick but new to electronics: the founder, and the engineers and researchers who join
perfboard from software, AI or physics without an electronics degree. Each idea starts with something you can picture,
then a worked example, and only then the numbers. If a chapter reads like a textbook, it has failed: please say so.

**How each chapter works**
1. The intuition first: an analogy you can feel.
2. The real thing: what engineers actually do, with numbers.
3. Examples on real boards we already use (below), with pictures our own engine draws. Chapters 9 and 10 also have tiny
   programs you can run and change, in [`examples/`](examples/).
4. **Where this lives in perfboard:** a short box tying the idea to our engine.
5. **Check yourself:** a few questions (answers in [answers.md](answers.md)) and one hands-on step.

New words are explained the first time and collected in the [glossary](glossary.md). Typical numbers are in the
[cheat sheet](cheat-sheet.md) (it grows with the chapters).

## The boards we use as examples
All four are in KiCad's demo folder (`third_party/kicad/demos/`). The board pictures in `images/` were drawn by
perfboard's `Render` call from these boards, so each picture keeps its board's licence:
- **ecc83** and **multichannel**: by the KiCad project (<https://www.kicad.org/>; KiCad's demo folders `demos/ecc83/`
  and `demos/multichannel/`), CC BY-SA 4.0 (KiCad's `LICENSE.README`: "All the demo files provided in demos/*"; the
  licence: <https://creativecommons.org/licenses/by-sa/4.0/>).
- **One-Air-Max**: by AirGradient (KiCad's demo folder `demos/openair-max/`), CC BY-SA 4.0 (its own `LICENSE.txt`
  there; the licence: <https://creativecommons.org/licenses/by-sa/4.0/>).
- **cm5** (CM5 MINIMA REV3): by piecol (<https://github.com/piecol/CM5_MINIMA_REV3>; KiCad's demo folder
  `demos/cm5_minima/`), CERN Open Hardware Licence version 2, strongly reciprocal (CERN-OHL-S-2.0; its full text is
  the `LICENSE.txt` in that folder, and at <https://ohwr.org/cern_ohl_s_v2.txt>).

A picture that shows one of these boards, whole or in part, keeps that board's licence. Each one is a changed copy:
perfboard drew it from the board file, and some also cut out a part, add labels, or show the board after our own
placement or routing. **Notice of changes** (each picture: its board; changed by perfboard on the date its file was
committed; what was done):
- `ecc83.png`: ecc83; 2026-10-24; the whole board drawn.
- `multichannel-routed.png`: multichannel; 2026-10-24; the whole board drawn.
- `placement-before.png`: multichannel; 2026-10-25; bottom copper drawn; 19 parts of channel 2 moved off the board by
  perfboard; a label added.
- `placement-after.png`: multichannel; 2026-10-25; bottom copper drawn; the same 19 parts placed by perfboard's
  placement search; labels added.
- `placement-zoom.png`: multichannel; 2026-10-25; channel 2 cut out, before and after perfboard's placement, side by
  side; labels added.
- `placement-fix.png`: multichannel; 2026-10-25; one column cut out, two versions of perfboard's placement side by
  side; boxes and labels added.
- `ch10-engineer-vs-router.png`: multichannel; 2026-11-05; part of the bottom layer cut out, the board's own routing
  beside a routing made by Freerouting for perfboard; titles added.
- `one-air-max.png`: One-Air-Max; 2026-10-24; the whole board drawn.
- `one-air-max-top-copper.png`, `one-air-max-inner1.png`, `one-air-max-inner2.png`, `one-air-max-bottom-copper.png`:
  One-Air-Max; 2026-10-24; one copper layer each, drawn alone.
- `one-air-max-parts-map.png`: One-Air-Max; 2026-11-05; the board drawn dark, boxes and labels for the main parts
  added.
- `top-closeup-vias.png`, `gnd-closeup-vias.png`, `gnd-closeup-tracks.png`: One-Air-Max; 2026-10-24; a small area cut
  out, one layer each.
- `ch3-two-grounds.png`: One-Air-Max; 2026-10-25; the GND layer drawn alone; labels added.
- `ch9-strips.png`: One-Air-Max; 2026-11-05; one area cut out, the board's own routing beside a routing made by
  Freerouting for one of perfboard's runs; titles and highlights added.
- `cm5.png`: cm5; 2026-10-24; the whole board drawn.
- `cm5-hdmi-labelled.png`: cm5; 2026-10-25; the area at the HDMI connector cut out; labels added.

The other 10 are the chapters' own sketches and charts, and are perfboard's: `ch2-cap-impedance.png`,
`ch2-rc-charge.png`, `ch3-return-spread.png`, `ch3-slot-detour.png`, `ch9-car-park.png`, `ch9-rubber-bands.png`,
`ch9-score-over-time.png`, `ch9-wrapping-paper.png`, `ch10-road-room.png`, `routing-rules.png`.

| Board | What it is | Size | Copper layers | Parts | Nets | Vias |
|---|---|---|---|---|---|---|
| **ecc83** | A small amplifier around one vacuum tube (the ECC83, also called 12AX7), all parts with wire legs | about 52 × 48 mm | 2 | 15 | 14 | 0 |
| **multichannel** | KiCad's 4-channel audio mixer demo: bass, mid, treble and volume knobs per channel | about 110 × 111 mm | 2 | 114 | 81 | 29 |
| **One-Air-Max** | An air-quality station: Wi-Fi module, battery and solar charging, sensor connectors | about 99 × 73 mm | 4 | 210 | 157 | 410 |
| **cm5** | A carrier board for the Raspberry Pi Compute Module 5: USB-C power, Ethernet, HDMI, an SSD slot | about 61 × 64 mm | 6 | 112 | 221 | 444 |

| ecc83 | multichannel |
|---|---|
| ![ecc83](images/ecc83.png) | ![multichannel](images/multichannel-routed.png) |
| **One-Air-Max** | **cm5** |
| ![One-Air-Max](images/one-air-max.png) | ![cm5](images/cm5.png) |

*Top views as perfboard draws them: red is top copper, blue is bottom copper (seen through the board), yellow is the
printed outlines and labels, white dots are holes.*

## Chapters
| # | Chapter | Status |
|---|---|---|
| 0 | [The whole story in one sitting](00-the-whole-story.md) | ✅ |
| 1 | [Electricity from zero](01-electricity-from-zero.md) | ✅ |
| 2 | [Parts that hate sudden change: the tank and the flywheel](02-parts-that-care-about-time.md) | ✅ rewritten, simpler (2026-11-05) |
| 3 | [Current always comes home: every trip is a round trip](03-current-always-comes-home.md) | ✅ rewritten, simpler (2026-11-05) |
| 4 | Current in copper: how much a track carries, voltage drop, surges | planned |
| 5 | Semiconductors and active parts: diodes, transistors, op-amps, regulators, chips | planned |
| 6 | Parts as objects: packages, footprints, reading a datasheet | planned |
| 7 | Schematics: the circuit as a contract | planned |
| 8 | The physical board: layers, vias, how it's made, what drives cost | planned |
| 9 | [Placement, or seating the guests](09-placement.md) | ✅ |
| 10 | [Routing, or painting the roads](10-routing.md) | ✅ |
| 10b | [The research: who tried what, and how hard our own router is](10b-the-research.md) | ✅ |
| 10c | [How Loom routes a board, and why any router can leave wires out](10c-how-loom-works.md) | ✅ (2026-11-08, Loom 0.2) |
| 11 | Power and ground on the board | planned |
| 12 | Fast signals: when a wire becomes a transmission line | planned |
| 13 | EMC: why boards fail certification | planned |
| 14 | Heat and reliability | planned |
| 15 | Manufacturing and assembly | planned |
| 16 | The tools: KiCad's data model, and how perfboard is built on it | planned |
| 17 | Where AI fits, the frontier, and a question bank for the think tank | planned |

## How this course was set up (user, 2026-10-24)
- Markdown chapters here in the repo, so the course stays in step with the code and works as onboarding.
- Chapter 0 first (the map), then two or three chapters at a time.
- Each chapter ends with "check yourself" questions and one hands-on step.
- Each chapter has a "where this lives in perfboard" box; chapter 17 covers the open problems.
- Electronics basics get their own chapters (1–5), with grounding and current flow in depth (user, same day).
- **Extremely simple, with analogies and examples first (user, 2026-11-05):** chapters 2 and 3 read as too theory-heavy, so
  they were rewritten. Every new chapter follows this. Chapters 9 and 10 were written ahead of 4 to 8 because the user asked,
  in order to contribute to this work.
