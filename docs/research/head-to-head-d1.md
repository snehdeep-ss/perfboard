# The head-to-head (D1-T17): the same Claude with and without perfboard's engine

**Question:** does an AI place and route boards better with perfboard's engine (the placement search, the
router, pictures) than with plain tools only (views, moves, DRC), the same model, the same board, the same
brief? D1 exit check 19; the first slice of BACKLOG B81 (the full benchmark is M8c's).

## Method
The user's answers are in the D1 plan (T17 section). In short:
- **Model:** `claude-opus-5-5` (the model of the user's live session), in Claude Code headless (`claude -p`, its
  version in each run's `run.json`, self-update off during a series), on the user's Claude Code login.
- **Each run starts clean:** in a fresh folder outside any repo (no project CLAUDE.md, agents or memory to find),
  with none of the calling session's environment variables, no settings, skills or commands loaded
  (`--setting-sources ""`, `--disable-slash-commands`), so not even the user's own `~/.claude/CLAUDE.md` is read
  (checked: a run so started reports no CLAUDE.md and no memory). What Claude Code loaded and the code's commit
  are kept in each run's `run.json`. Prompt
  caching across runs can lower a later run's cost: costs compare arms, not absolute prices.
- **Arms:** **full**: the adapter's 13 tools; **plain**: `--tools plain`, its 10 (views, `move_parts`, `undo`,
  `check_drc`, `metrics`: no placement search, no router, no pictures; no answer names a tool the arm lacks).
  Claude Code's own tools are off (`--tools ""`), only perfboard's MCP server is loaded (`--strict-mcp-config`)
  and allowed, and every run's log is checked for any other tool.
- **Brief:** the same text for both arms but one paragraph naming the tools
  (`adapters/mcp/src/headtohead/settings.py`): place every part that is off the board inside its outline,
  keep the placed parts unless moving one clearly helps, keep decoupling capacitors close to their chips' pins,
  leave no overlaps or rule errors that can be fixed; the placement is then routed with Freerouting and judged.
- **Boards**, each started from the same file in every run:
  - **multichannel**: 108 parts in a heap left of the board, its 6 jacks where KiCad's demo has them (the user's
    choice after the pilot: "finish KiCad's demo" only tested copying a channel). Limits: 30 minutes, $10.
  - **One-Air-Max**: 181 parts in a heap left of the board, its connectors (and NTC1) where the engineer put
    them (the AI can't give `place_parts` edge rules). Limits: 60 minutes, $25.
- **Runs:** 3 per arm per board, one at a time. Run 1 of each was the pilot; its cost was shown to the user
  before the other 8 started.
- **The judgement, by the runner, never by the model:** the adapter saves the engine's journal after every
  change; afterwards the runner rebuilds the board from it (`perfboard-engine replay --score --save-copy`) and
  measures it with our model (HPWL, courtyard overlaps, parts outside, fixed parts moved, decoupling distance
  with the pairs of the start board), then routes **both arms' final placements from an empty board with the
  same Freerouting settings** and runs a full DRC (KiCad's footprint-library checks left out, B1). The full arm's
  own routing, if it routed, is a side column ("Own route"); the plain arm cannot route.
- **Reproduce:** `scripts/head-to-head.sh pilot`, then `rest`; `scripts/head-to-head.sh table <series>` makes the
  table again from the saved files alone (`build/head-to-head/<series>/`: each run's prompt, transcript,
  journal, boards, `run.json`, `score.json`; `results.json` and `table.md`).

## Pilot 1 (voided) and what it found
The first pilot (2026-10-31) was stopped and will be run again: its runs started inside the repo and with the
calling session's environment, and the plain arm's answers named tools it lacked (the review's must-fix items,
fixed). Its mixer runs still showed something worth keeping: both arms saw that the board has four identical
channels and copied a neighbouring channel's layout into the empty slot, in under a minute ($0.18 plain, $0.31
full), ending at KiCad's own finished placement (HPWL 2,076.3 mm) and judged the same (100 % routed, 62 vias,
0 DRC errors). Neither used the engine's search. On a board with a pattern to copy, the plain tools are enough.

## Results (series `d1-t17`, 2026-11-01)
12 runs, all scored: Claude Code 2.1.314, `claude-opus-5-5`, the user's login (`apiKeySource: none` in every
run), $11.95 for the 12 (what Claude Code reports the API would charge). The pilot (run 1 of each) ran at commit
`f2ac8b4`, the others at `a7557a3`, `04ad77c` and `1381573`; in between, only D1-T17c (how the journal lists
KiCad's own net changes, and how a replay compares them) and B176 (the runner) changed code, nothing an AI sees.

**The Claude plan's 5-hour limit, and what was redone.** Four run-3 runs first met the limit and never started
($0; the runner then counted them as done: B176, fixed). One-Air-Max plain run 2 met it part-way, twice: the first
attempt ($1.51) had every part on the board and was cut while tidying; the second ($1.29) had 84 parts still
outside. Both were set aside and the run was made a third time, complete. Those 6 attempts are kept in
`build/head-to-head/limit-hit/`, outside the series; with the two cut runs, the series cost $14.76 in all.

### In short (the median of 3 runs)
| | multichannel full | multichannel plain | One-Air-Max full | One-Air-Max plain |
|---|---|---|---|---|
| HPWL (mm) | **2,319** | 2,500 | **2,375** | 3,413 |
| placement-area rules broken | **0** | 79 | 0 | 0 |
| courtyard overlaps | 0 | 0 | **2** | 6 |
| parts outside | 0 | 0 | **2** | 5 |
| decoupling distance (mm) | **45** | 63 | **7** | 57 |
| routed by the judge | 100 % | 100 % | **97.4 %** | 93.1 % |
| vias | 106 | **96** | **139** | 243 |
| track (mm) | 2,943 | **2,708** | **4,027** | 4,989 |
| DRC errors | 1 | **0** | **39** | 79 |
| time (min) | **1.4** | 4.1 | 8.4 | **7.5** |
| tokens read / written | **200k / 3.7k** | 836k / 23.7k | **185k / 2.5k** | 2,568k / 43.5k |
| cost | **$0.31** | $1.13 | **$0.23** | $2.33 |

Every number here is in the table's median rows below. One-Air-Max's 2 overlaps and 2 parts outside in the full arm: the
2 parts outside and 1 overlap are fixed parts the engineer placed that way (the search names BAT1, SW1, TP1, TP2:
locked or test points, and leaves them); the other overlap is R77 after the AI's own "edge clearance" move in
every run (the search had left 1: "courtyard overlaps 2 -> 1"; `move_parts` doesn't report overlaps).

**A limit of this comparison: the plain arm is judged on overlaps it can't see.** The overlap count is our model's
(courtyards, estimated where a part has none: 203 of One-Air-Max's 210 parts). KiCad's own DRC found 0
`courtyards_overlap` in all 12 runs, and only `place_parts` (full arm) reports the model's overlaps; `move_parts`
and `check_drc` don't (`answers.py`), and the AI in One-Air-Max plain run 3 said so itself. New: BACKLOG B187.

### What it shows
1. **On the hard board (One-Air-Max, 181 parts to place) the full arm won every placement and routing number that
   differs**:
   30 % less wire, decoupling capacitors 8 times closer, fewer overlaps, more routed with 43 % fewer vias, half
   the DRC errors, for a tenth of the cost (14 times fewer tokens read, 17 times fewer written).
2. **The full arm's placement is steady, the plain arm's isn't.** The search is seeded, so the full arm's
   One-Air-Max placements are the same in all 3 runs but for R77, which the AI then moved 0.2–0.4 mm off the
   edge, a different amount each run (end places 0.1 mm apart; HPWL 2,374.7–2,374.9 mm). The plain arm's varied widely: 6, 63 and 6 overlaps; decoupling 57, 113 and 21 mm.
3. **The judge's route varies a lot for nearly the same placement** (new: BACKLOG B178). Inside the runs Freerouting gave
   the same route for the search's placement every time (95.9 %, 152 vias, 3,912.5 mm), yet the judge's routes of
   the three full placements, which differ only in R77 (end places 0.1 mm apart), gave 95.5, 97.4 and 98.8 % routed and 124, 139 and
   152 vias. So a gap of a few points in "routed" or a few dozen vias between single runs says little; the medians
   and the placement numbers say more.
4. **The best multichannel board came from the AI and the search together.** In full run 1 the AI put the 16 pots
   (RV1–RV16) on the panel grid, in four columns 22 mm apart, fixed them, and searched again around them: HPWL
   1,636 mm, 73 vias, 2,178 mm of track, 0 DRC errors. That is as good as or better than every plain run on every
   number, and better on wire, the placement areas, decoupling, vias, track, time and cost. In run 2 the AI
   nudged two capacitors by about 0.5 mm after routing (C39, C15); in run 3 it kept the search's placement.
5. **The plain arm does the search's work by hand**: 43–100 tool calls a run against 10–22; by the medians, 4 to
   14 times the tokens read and 6 to 17 times the tokens written.

### Where the plain arm won, and why (exit check 19: every run)
- **Multichannel plain run 1's HPWL (2,312 mm) beat full runs 2 and 3 (2,320 and 2,319 mm).** It left 12
  courtyard overlaps and 35 placement-area breaks: overlapping parts sit closer together, which likely made its
  wire shorter. It routed only 94.5 %, with 48 DRC errors.
- **Multichannel vias and track: every plain run used less track than full runs 2 and 3 (2,664, 2,708 and 2,877 mm
  against 2,991 and 2,943), plain runs 1 and 2 used fewer vias (96 and 86 against 106 and 107), and the medians
  follow (96 against 106 vias, 2,708 against 2,943 mm).** Plain run 1 routed only 94.5 %, so fewer of its
  connections needed vias or track at all. Full runs 2
  and 3 used the search's placement as it came (run 2 with its two small nudges). The search scores wire length,
  the board's rules and decoupling, not how easy the board is to route (that term is M6's, ROADMAP); this is the
  likely reason its placement, with less wire (2,319 against 2,500 mm), routed with more vias and track. The plain
  runs also placed parts outside the board's channel areas (79 and 91 breaks), which the search never does;
  whether that room helped the router isn't measured. Full run 1 suggests the gap is in the search's score, not
  in the tools: with one correction by the AI, the search's placement beat every plain run here (73 vias,
  2,178 mm). With B178's spread, a single-run gap of this size is not certain either.
- **Multichannel DRC errors: plain runs 2 and 3 had 0, full runs 2 and 3 had 1 and 3 (medians 0 against 1).** All
  four full errors come from routing, not from a rule the placement breaks. Run 2's one error, the median's: a
  starved thermal relief at C20 (a zone reached through 1 spoke of the 2 asked). Run 3's three: `track_width` at
  (105.5, 71.0–71.9) mm, where Freerouting narrowed a 0.27 mm track to 0.135 mm in the gap between C39 and IC5,
  below the board's 0.2 mm minimum (new: BACKLOG B177). Run 2's own route had the same three before its AI moved
  C39. Plain run 1 had one narrowed track too (0.162 mm, elsewhere).
- **One-Air-Max time: every plain run beat full run 1 (17.8 min); plain run 1 (6.9 min) beat full runs 2 and 3
  (7.4 and 8.4), plain run 2 (7.5) and run 3 (501.4 s) beat full run 3 (504.8 s; both show as 8.4 min); medians
  7.5 against 8.4.** The full arm routes inside its run: Freerouting took 6.7–7.4 min of each (in run 1 a second,
  rip-up route hit its 10-minute limit: 17.8 min in all). The AI's own share is about a minute. The plain arm has
  no router; the judge routes both arms afterwards, outside these times.
- **One-Air-Max plain run 3 routed 100 % (full 95.5–98.8 %).** It did so with 247 vias against 124–152, 5,097 mm of
  track against 3,888–4,261, and 44 % more wire (3,413 against 2,375 mm). A looser placement likely leaves the
  router more room, at the cost of length and vias; the search packs for wire length (no routability term until
  M6). The full arm's 1.2–4.5 points are inside the judge's own spread (point 3), and why each of its last 6–22
  connections stayed unrouted is BACKLOG B167.
- **One-Air-Max plain run 2's track (3,016 mm) is below every full run, and its 139 vias equal the full median and
  beat full run 3's 152.** It routed only 82.7 % and left 63 overlaps: fewer connections were routed at all. It
  stopped after 7.5 of its 60 minutes, saying "I stopped here because of the time limit", with about 1,570 DRC
  errors by its own count: no limit was near.

### What follows
- M6: a routability term in the search's score (planned). B177 (the narrowed tracks): M7 or a D1 follow-up. B178
  (the judge's spread): route each placement several times, with the full benchmark (M8c).
- B175 (the layout playbook): teach the AI what multichannel full run 1 did: fix the parts that must line up
  (pots, LEDs, connectors on a panel), then search again around them.
- The full benchmark (more boards, more runs, other models) stays B81 / M8c.

### The table
Made by `scripts/head-to-head.sh table d1-t17` from the saved files alone (`build/head-to-head/d1-t17/`). HPWL,
overlaps, outside, rules and decoupling are our model's (the placement as the AI left it); routed, vias, track and
DRC are the judge's route from an empty board (KiCad's footprint-library checks off, B1); DRC types that reach
199 are capped by KiCad (B3).

| Board | Arm | Run | HPWL mm | Overlaps | Outside | Region rules broken | Fixed moved | Decoupling mm (pairs) | Routed | Vias | Track mm | DRC by type (routed; errors and warnings) | Time | Tokens in / out | Cost | Ended | Own route |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| multichannel | start | - | 6,304.7 | 0 | 108 | 88 | - | 332.4 (5 pairs) |  |  |  |  |  |  |  |  |  |
| multichannel | full | 1 | 1,636.0 | 0 | 0 | 0 | 0 | 46.5 (5 pairs) | 100.0 % | 73 | 2,178.0 | silk_over_copper 55, silk_overlap 19, silk_edge_clearance 2, nonmirrored_text_on_back_layer 1 | 1.4 min | 200k / 4.4k | $0.31 | success | 0 unrouted, 73 vias |
| multichannel | full | 2 | 2,319.8 | 0 | 0 | 0 | 0 | 44.8 (5 pairs) | 100.0 % | 106 | 2,991.4 | silk_over_copper 52, silk_overlap 31, nonmirrored_text_on_back_layer 1, silk_edge_clearance 1, starved_thermal 1 | 2.7 min | 363k / 3.7k | $0.35 | success | 0 unrouted, 106 vias |
| multichannel | full | 3 | 2,318.7 | 0 | 0 | 0 | 0 | 43.9 (5 pairs) | 100.0 % | 107 | 2,943.0 | silk_over_copper 52, silk_overlap 31, track_width 3, nonmirrored_text_on_back_layer 1, silk_edge_clearance 1 | 0.9 min | 121k / 1.6k | $0.19 | success | 0 unrouted, 107 vias |
| multichannel | plain | 1 | 2,312.2 | 12 | 0 | 35 | 0 | 63.3 (5 pairs) | 94.5 % | 96 | 2,664.1 | silk_over_copper 66, silk_overlap 29, via_dangling 19, clearance 16, solder_mask_bridge 16, unconnected_items 11, pth_inside_courtyard 4, silk_edge_clearance 2, nonmirrored_text_on_back_layer 1, track_width 1 | 5.3 min | 1,511k / 30.7k | $1.50 | success | - |
| multichannel | plain | 2 | 2,499.8 | 0 | 0 | 79 | 0 | 60.2 (5 pairs) | 100.0 % | 86 | 2,707.8 | silk_over_copper 17, silk_overlap 14, silk_edge_clearance 3, nonmirrored_text_on_back_layer 1 | 4.1 min | 836k / 23.7k | $1.13 | success | - |
| multichannel | plain | 3 | 2,581.4 | 0 | 0 | 91 | 0 | 68.5 (5 pairs) | 100.0 % | 111 | 2,877.1 | silk_overlap 43, silk_over_copper 32, silk_edge_clearance 9, nonmirrored_text_on_back_layer 1 | 4.1 min | 806k / 23.7k | $1.07 | success | - |
| multichannel | **full** | median of 3 scored (3 runs) | 2,318.7 | 0 | 0 | 0 | 0 | 44.8 | 100.0 % | 106 | 2,943.0 | 1 errors | 1.4 min | 200k / 3.7k | $0.31 |  |  |
| multichannel | **plain** | median of 3 scored (3 runs) | 2,499.8 | 0 | 0 | 79 | 0 | 63.3 | 100.0 % | 96 | 2,707.8 | 0 errors | 4.1 min | 836k / 23.7k | $1.13 |  |  |
| one-air-max | start | - | 12,387.7 | 2 | 183 | 0 | - | 128.0 (2 pairs) |  |  |  |  |  |  |  |  |  |
| one-air-max | full | 1 | 2,374.7 | 2 | 2 | 0 | 0 | 7.3 (2 pairs) | 95.5 % | 124 | 3,887.5 | silk_overlap 199, silk_over_copper 184, isolated_copper 58, unconnected_items 22, solder_mask_bridge 12, clearance 10, silk_edge_clearance 8, padstack 5, padstack_invalid 4 | 17.8 min | 212k / 3.0k | $0.25 | success | 20 unrouted, 152 vias |
| one-air-max | full | 2 | 2,374.8 | 2 | 2 | 0 | 0 | 7.3 (2 pairs) | 97.4 % | 139 | 4,027.4 | silk_overlap 199, silk_over_copper 184, isolated_copper 59, unconnected_items 13, solder_mask_bridge 12, clearance 10, silk_edge_clearance 7, padstack 5, padstack_invalid 4 | 7.4 min | 142k / 2.1k | $0.18 | success | 20 unrouted, 152 vias |
| one-air-max | full | 3 | 2,374.9 | 2 | 2 | 0 | 0 | 7.3 (2 pairs) | 98.8 % | 152 | 4,261.4 | silk_overlap 199, silk_over_copper 180, isolated_copper 54, solder_mask_bridge 12, clearance 10, silk_edge_clearance 7, unconnected_items 6, padstack 5, padstack_invalid 4, copper_sliver 2 | 8.4 min | 185k / 2.5k | $0.23 | success | 20 unrouted, 152 vias |
| one-air-max | plain | 1 | 3,783.2 | 6 | 5 | 0 | 0 | 57.1 (2 pairs) | 93.1 % | 243 | 4,989.2 | silk_overlap 199, silk_over_copper 86, isolated_copper 55, unconnected_items 34, solder_mask_bridge 29, silk_edge_clearance 15, clearance 12, padstack 5, padstack_invalid 4 | 6.9 min | 2,261k / 40.2k | $2.06 | success | - |
| one-air-max | plain | 2 | 3,344.8 | 63 | 5 | 0 | 0 | 113.0 (2 pairs) | 82.7 % | 139 | 3,016.5 | silk_over_copper 199, silk_overlap 199, unconnected_items 85, solder_mask_bridge 41, clearance 16, isolated_copper 16, shorting_items 14, silk_edge_clearance 11, copper_edge_clearance 9, padstack 5, padstack_invalid 4, copper_outside_board 1 | 7.5 min | 3,101k / 43.5k | $2.33 | success | - |
| one-air-max | plain | 3 | 3,413.1 | 6 | 3 | 0 | 0 | 20.6 (2 pairs) | 100.0 % | 247 | 5,097.3 | silk_overlap 199, silk_over_copper 75, isolated_copper 37, solder_mask_bridge 35, silk_edge_clearance 11, clearance 10, padstack 5, padstack_invalid 4 | 8.4 min | 2,568k / 48.9k | $2.35 | success | - |
| one-air-max | **full** | median of 3 scored (3 runs) | 2,374.8 | 2 | 2 | 0 | 0 | 7.3 | 97.4 % | 139 | 4,027.4 | 39 errors | 8.4 min | 185k / 2.5k | $0.23 |  |  |
| one-air-max | **plain** | median of 3 scored (3 runs) | 3,413.1 | 6 | 5 | 0 | 0 | 57.1 | 93.1 % | 243 | 4,989.2 | 79 errors | 7.5 min | 2,568k / 43.5k | $2.33 |  |  |
