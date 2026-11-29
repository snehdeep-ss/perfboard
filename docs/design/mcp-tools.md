# MCP tools (D1-T16; D1-T16b; SK-T8; SK-T9; L1-T2; L1-T7; M5-T10; L1-F3; M5-T19)

What the MCP adapter (`adapters/mcp/`, set-up in its README) offers an AI agent. 24 tools: 17 for boards (the physics
estimates, `check_physics`, among them since M5-T19), 6 calculators (SK-T8) and the layout playbook (SK-T9); `--tools
plain` keeps the 10 marked *plain* (no placement search, refill, router, pictures, physics estimates, saving, bug
report, calculators or playbook: the head-to-head's plain arm, D1-T17);
`--tools full-no-playbook` keeps all but the playbook, its prompt and its line in the instructions (the arm SK-T10
measures it against); `--no-save` leaves `save_board` and `bug_report` out, the two tools that write into `perfboard-out/` (the
head-to-head's runs); `--no-freerouting` (the
container image, which has no Freerouting: L1-T5, BACKLOG B494) offers perfboard's in-house router only.

## Rules for every tool
- **Names:** parts by refdes (`R12`), or the unique name the views give when a refdes repeats
  (`STITCH1@1a2b3c4d`); nets by KiCad's name (`GND`, `/SDA`). Format of the views: [ai-views.md](ai-views.md).
  Every answer shows a name as KiCad's own screens do (B837): KiCad keeps some characters escaped inside
  (`Net-(U4-RXD2{slash}RMIISEL)`), and the answers read `Net-(U4-RXD2/RMIISEL)`. The one place is the server: every
  answer, error and progress line passes `kicadnames.readable` (KiCad's `UnescapeString`; inside a view's JSON
  strings a quote, a backslash, a tab or a line end stays JSON-escaped, so the view stays JSON). A net given back
  by name is taken in either form (the engine's `BoardNetName`: `show_net`, `list_parts` with `net:`,
  `check_physics`'s `nets` and `currents`, `picture`'s `highlight_nets`). B848: two nets can read the same
  (`/A{slash}B` and `/A/B`). The engine names such nets at open (`OpenFacts.read_alike_nets`), and the answers keep
  them in KiCad's form, the readable one in brackets in words ("/A{slash}B (KiCad shows /A/B)"; inside a view's
  JSON only KiCad's form; an answer the brackets would take past 4 KB goes out in KiCad's form only, never cut),
  so no answer shows two nets alike. The readable form of a name two nets share, sent
  back, is refused (`AMBIGUOUS_NET`, both named); KiCad's form of either always works. Any fault while naming
  leaves the answer as the engine gave it (never a broken tool call).
  Where a tool takes a list of parts (`list_parts`, `place_parts`), a name may be a pattern with `*` and `?`
  (`RV*`, `J?`); a pattern that matches no part is refused with the closest names (D1-T16b).
- **Units:** millimetres and degrees; KiCad's axes (x right, **y down**); angles counter-clockwise.
- **Answers:** text of at most 4 KB. A part list that doesn't fit in full comes in a short form (one row per
  part: name, x, y, angle, side); the rows that still don't fit are left out, and the answer says how to get them.
  A few parts named together (at most 5, each with its pins' nets) stay in full, fewer of them if needed; the other
  views also ask the engine for fewer items until they fit, and say so ("note: cut to N items ..."). Anything else
  is cut with a note. A refusal (a change the engine refused, or a bad argument) is a tool error with the engine's
  code and hint, and nothing changed: `NO_BOARD: no board is open (hint: open_board first ...)`; a refused move
  lists the first refused parts with their reasons.
- **One board at a time.** Every change is one revision; `undo` steps back through this session's changes.
- **Calculators** (`calc_*`, SK-T8) need no board and leave the open one as it is. Every number comes with its
  source: `{"value": 15, "source": {"kind": "datasheet", "title": "...", "locator": "p. 2", "quote": ""}}` (kinds:
  `datasheet`, `app_note`, `standard`, `paper`, `measurement`, `fab_rule`, `calc`, `user` for a what-if,
  `block_library`); one with no kind, title or locator is a tool error with the engine's code and hint
  (`SOURCE_MISSING: ... (hint: cite where the number comes from ...)`), as is any refusal
  ([calculators.md](calculators.md) lists them). A result is cited by its run: kind `calc`, title its method
  (`power_budget/1`), locator its `calc_id`. Units are in the argument names, as the engine's, except lengths:
  `copper_thickness_mm` and `width_mm` in mm (the engine's answer gives nm, and mm beside them); a track width
  with both a rise and a width is refused (`INVALID_INPUT: track_width.given ...`). The answer: the method and
  `calc_id`; the result's single numbers, one line each (`name = value unit: formula [source]`); a list's rows
  as a small table (a header naming its columns, `rail_modes: current_ma, power_mw, regulator_loss_mw`, then one
  line a row, `[3V3][on]: 6.15 mA F1, 20.3 mW F2, 2.26 mW F3`), its formulas written once and numbered (`F1 ...
  [source]`); the inputs as read, each with its source's number; the sources, numbered (a quote cut to 150
  characters); the warnings; the other steps. Lines are kept in order of need, the single numbers, the warnings,
  the rows, the inputs, the working; what doesn't fit in 4 KB is counted, and the answer says how to get it:
  `calc_power_budget` and `calc_average_current` take `show` (`rows`, `inputs` or `working`) for that part
  alone. A budget of 4 rails, 4 modes and 6 loads keeps its whole result and every warning.
- **Boards** come only from the folder given with `run.sh --board-root` (default: the repo's demo boards).
- **Saving** (`save_board`, L1-T2) writes only into `perfboard-out/` in that folder, each save in a new folder of
  its own, never over a file; the user's own files are only read. **The bug report** (`bug_report`, L1-T7) writes
  one zip there, `report-<n>.zip`, the same way, and sends nothing.

## The layout playbook (SK-T9)
How to lay out a board, in rules of four parts: the rule; why; the tool that checks it, or "none yet"; its source
(document, section, page), or "(practice)". Words in quotation marks are the source's; a Why without them is ours. It
is one Markdown file, `adapters/mcp/src/perfboard_mcp/playbook/layout.md`, written for any model. The AI reaches it
two ways: the tool `layout_playbook` by section (each at most 4 KB, works in every MCP client), and the MCP prompt
`layout_playbook`, the whole text. The instructions tell the AI to read it before placing. A test checks every
rule's parts, that each source names a page or section and is on `docs/research/calc-sources/README.md`'s list, and
that each tool, argument and value it names exists. Measured by SK-T10: one pass, one miss (its notes). Measured again after the launch (M5-T20, B252), now that
`check_physics` gives its hot-loop and return-path rules a check (M5-T19).

## The tools
| Tool | Plain | Arguments (defaults) | What it does |
|---|---|---|---|
| `open_board` | yes | `board` (`""`) | Opens a board (closing the one open); with no name, lists the boards. Since M5-T11 (B609) the open runs one full DRC, so the first `move_parts` already says what it made new or fixed, and the answer gives its counts ("full DRC at open: N errors, M warnings (check_drc lists them)"). If that DRC fails, the board still opens, with no base, and the answer says "the full DRC at open failed (CODE), so the first move can't say what it made new or fixed: run check_drc with no parts once". Since L1-T4 the answer is the board (`opened <board>: N copper layers, P parts; ...; revision 0`), then the warnings for a board outside the launch's claim, then the DRC line; a board file newer than our KiCad is refused (`BOARD_TOO_NEW`, both versions named), and since L1-F3 a board where two parts share an ID (`SHARED_ITEM_IDS`): [Warnings at open](#warnings-at-open-l1-t4). |
| `list_parts` | yes | `parts` (`[]`: all; refdes, a pattern, or `net:GND`, `group:x`, `region:y`), `region_mm` (`[x1, y1, x2, y2]`), `max_items` (25) | The footprint view: value, footprint, place, rotation, side, lock, box; up to 5 named parts also each pin's net (`pins`); a long list in the short form. |
| `show_net` | yes | `net`, `max_items` (40) | A net's pads, copper and unrouted connections. |
| `show_unrouted` | yes | `max_items` (30) | Every connection still missing copper, by net. |
| `show_regions` | yes | `max_items` (30) | Rule areas, groups and sheets with their parts. |
| `show_decoupling` | yes | `max_items` (30) | Power and ground nets; which capacitor decouples which IC pin, with reasons. |
| `move_parts` | yes | `moves`: `[{part, x_mm, y_mm, angle_deg, turn_deg, side}]`, one per part (what is left out stays, as the view gives it: to 1 µm), `intent` | Moves, turns or flips parts: all in one revision, or none. Since M5-T9 every move comes with the engine's quick DRC of it (`checks.scoped_drc`): "quick DRC of this change: N new, M fixed, K changed (against the full DRC of revision R)", then at once the one line of what the quick check did NOT look at (types by reason, the pours; "run check_drc with no parts before you finish"), short but never left out, then the new (`+ new`), fixed (`- fixed`) and changed (`~ changed`) findings, at most 8 each, the per-net unconnected changes, the board's own excluded ones as a count, and the kept findings that may be out of date. With no full DRC yet (or after an unchecked change) it says new or fixed isn't known and gives the errors that touch the moved parts. Last, while the pours are stale, "copper pours are stale since revision N". |
| `undo` | yes | `steps` (1) | Undoes this session's last changes, with the same quick DRC as `move_parts` (M5-T9); an undo back over a route says it wasn't checked and why. An undo back to the placement the pours were filled for says nothing of pours (fresh again, B247). |
| `check_drc` | yes | `max_findings` (15), `parts` (none) | Full DRC: counts by type (errors first), then the first findings of each type, errors first, then warnings (B720, L1-D2: before it, warnings came as counts only), each with its place, its layer in plain words ("B.Cu (bottom copper)") and the items it names, each by its kind, its part and its net (B723, from the engine's `Finding.drc_items`: "pad of U5 [VBUS]", "zone [GND]", "track [GND]", "reference text of IC5", "board edge", "U5" for the part itself; "locked" before a locked item, a part too ("locked U5", B848); "(old fill)" after a pour whose fill waits for a refill; a solder mask bridge names both copper items; from an engine older than B723: "U5 on VBUS, net GND"); `max_findings` is how many of each type, and the answer fills its 4 KB one finding of each type at a time, so one type with many findings never pushes the others out; each type with one shown then says how many more ("at least" for a type KiCad stopped counting), and the last line how to see them; lines are never cut (a larger `max_findings`, or `parts` when the answer is full; there is no way yet to list one type past 4 KB, B724); a note when the copper fills are from before the latest moves, with the revision since when (BACKLOG B41; since M5-T9 from the engine's `CheckReport.pours`); the findings the board's own project excludes, counted apart (B2). With `parts` (names or patterns, M5-T8b): a scoped DRC of those parts only (`RunDrc` with `items`). Its first line says "DRC of U5 only (a quick check of these parts, NOT the whole board)", and the lines right after it, before any finding, list what it did NOT check: the types by reason (the "full DRC only" list shortened to 12 names and a count, every other reason in full), the types the board itself turns off, the copper pours, and "0 errors here is not a clean board: run check_drc with no parts before you finish"; when it checked nothing (a `fromTo()` rule, an unreadable rules file) its first line says "nothing was checked on this board: run check_drc with no parts". A full answer names the schematic parity types no DRC of ours checks yet, and says a folder `save_board` makes holds no schematic, so KiCad can't run them there either (L1-D2: Claude read earlier words first as a promise that KiCad would check them, then as advice to copy the board beside the schematic, which KiCad would not pair: it pairs a board with the schematic of its own project name). Every answer names the user's folder "the folder you gave perfboard" (B721, B725: never the image's "boards", never "your project folder", which reads as the KiCad project's folder); `save_board` says its new folder is at the top of it, next to the board's own folder (not inside it). At most 64 parts a scope. Both kinds end with the estimated courtyard overlaps of parts with no courtyard of their own ("estimated, not KiCad rules", never counted as errors). |
| `metrics` | yes | none | Revision, unrouted connections, ratsnest and track length, vias. |
| `place_parts` | no | `movable` (`[]`: all it may), `fixed` (names or patterns), `seeds` (0: 8), `time_limit_s` (0: 60; at most 1800), `intent`, `gap_mm` (0; at most 10) | The placement search (`OptimizePlacement`): one revision; legal or not, wire before and after, courtyard overlaps and, with a gap, the pairs closer than it, before and after, the search's time against its limit, what it kept in place and why (the first 20 by name), fixed parts that already break a rule and those only closer than the gap, apart, and, on a routed board, that the next `auto` route starts from empty. `gap_mm` (D1c-T5): room every part keeps from the next for tracks and vias (the job's `gap_nm`); none by default, as in D1 (D1c decision 9: on the whole multichannel board 1 mm routed 1 connection fewer and left a seed not legal). With 1 mm One-Air-Max routed 1 connection more than the engineer's placement (median of 3 seeds, D1c-T3), and the demo uses it; a job the gap leaves not legal is refused with the hint to try a smaller one. Locked parts stay; connectors, mounting holes, test points and keepout owners too unless named in `movable`. Its description tells the AI to ask the user before placing a routed board. **Experimental (L1-P3):** its description starts with "EXPERIMENTAL" and says, in plain words: before it commits, KiCad's clearance, short and hole-clearance checks judge the parts it moved (L1-P1, on a private copy: the shorts of `docs/research/shorts-on-our-placement.md`, B603, B608, are no longer committed); a try with a new finding is not committed: it takes the next best clean try by cost (at most 8 checked), or refuses "not legal: copper" with each finding's parts and type and the next steps (a 1 mm gap, the named parts fixed, or route the board as placed); a finding with an old track that isn't locked doesn't stop it and is named (those tracks go only at a route that clears the old tracks; with `keep` they stay); pours, the old tracks and the other DRC types are not judged then, and the answer says so; always check the result (`check_drc` with no parts); on a board packed tighter than our rule allows (roughly: no two parts' courtyards may meet) it may refuse, or leave parts further apart than a designer would; a refusal by the search's own rules (L1-P2, B618) names each part still breaking one with its rule and the other part or area (`PlacementReport.rule_breaks`), and says how many of the parts it moves already broke a rule before the job (`as_given`: the session's board when the job started, which after an earlier `place_parts` or `move_parts` is perfboard's own placement), in all and by rule: then "this board is packed tighter than our rule allows: N of the M parts it moves already broke a rule before this job (...)", no more seeds, and the next steps (keep the board as placed, route it and tell the user it was not placed; try moving fewer parts with `movable`, which may still be refused; or tell the user); it never says which parts have room (it does not know); more seeds (twice the job's, at most 256) only when the parts kept the rules before the job; a long refusal gives fewer part lines and names so its next steps always fit; on a board that is already placed, route and check it as placed first (`route_board`, `check_drc`), and place parts only when the user asks (a task that asks for placement counts as asking). The playbook's order of work says the same, and the open answer lists `route_board` before `place_parts`. `move_parts` (one move by hand) is not experimental: it does what it is told and nothing is searched. Progress while it runs. Since M5-T9 the winner's edit gets the same quick DRC as `move_parts` (`PlacementJob.checks`). |
| `refill_zones` | no | none | M5-T10: refills every copper pour for the parts as they are now (`Apply` with `checks.refill_zones` and no ops): one revision, `undo` takes it back. Its description says when: once the placing and routing are done, before the last `check_drc`, not after every move (a refill takes about a second and its saved fills stay in memory). The answer: "revision N: refilled K copper pour(s) in T s: L pour layer(s) changed; they were stale since revision S (or already fresh), now fresh", the metrics before and after, and "run check_drc with no parts to see the pours' findings" (a quick check never looks at pours, and after a refill the list of new and fixed findings starts again with a full check_drc). The stale-pours notes of `move_parts`, `undo` and `check_drc` name it in the full set ("refill_zones refills them"). |
| `route_board` | no | `existing_tracks` (`auto`, `keep`, `clear`, `rip_up`), `time_limit_s` (0: 600; at most 1800), `intent`, `router` (`in-house`, the default since M7b-T16, or `freerouting` by name; the in-house router keeps or clears like Freerouting since M7b-T11, but `rip_up` is Freerouting's only and is refused with it; the old value `loom` is still accepted and means `in-house`, but the schema and the description do not name it: B687) | perfboard's in-house router, or Freerouting (`Route`): one revision. Since L1-R1 the answer is what the route joined, then what is left by KiCad's own count with each open connection named (power and ground first; the first 20, then where all are), a line that sends the AI to `check_drc` for what is wrong, then the router's own numbers and the change: [The route answer](#the-route-answer-l1-r1). `auto`: an empty board if any part moved since the tracks were made (at open, or by the last route), else they are kept. Progress while it runs. |
| `check_physics` | no | `checks` (`[]`: `power_loops` and `return_path`, and `too_thin` when `currents` are given; any of the three, in the order to answer them), `parts` (names or patterns, as `check_drc`'s), `nets` (names), `region_mm` (`[x1, y1, x2, y2]`, instead of `parts` and `nets`), `currents` (`[{net, current_ma, temperature_rise_c}]`, each number cited as the calculators' are), `list_slow` (false), `details` (false: each check's limits in one line; true: the full list, rules of thumb and sources) | M5-T19: the engine's physics estimates (`Analyze`, M5-T18) on the board as it is now; reads only. Power loops (hot loops, switch nodes, decoupling loops, pad centre to pad centre), the return path (signal tracks over a gap in their plane, layer changes with no return via near; the slow nets counted unless `list_slow` or named), tracks too thin for the given currents (a net with none: "not checked"). Its description says these are estimates, to call it after routing and before calling the board done, and never to give a guessed current. The answer: [The physics answer](#the-physics-answer-m5-t19). |
| `calc_crystal_caps` | no | `load_capacitance_pf`, `stray_capacitance_pf` | A crystal's two equal load capacitors (ST AN2867). |
| `calc_regulator_heat` | no | `kind` (`linear`, `switching`), `input_voltage_v`, `output_voltage_v`, `output_current_ma`, `theta_ja_c_per_w`, `ambient_c`, `max_junction_c`; linear: `ground_current_ma`; switching: `efficiency_percent`, `outside_loss_mw` | A regulator's loss and junction temperature, and the limits that keep it cool (TI SBVA027; TI LM26420, SNVA951). |
| `calc_average_current` | no | `states`: `[{name, current_ma, duration_ms}]` (1 to 256), `show` (`all`) | The average and peak current over a cycle (TI SWRA478D). |
| `calc_power_budget` | no | `battery_voltage_v`, `modes`: `[{name, duration_ms}]`, `rails`: `[{name, fed_by, voltage_v, regulator, ground_current_ma, efficiency_percent}]` (the last two `[{mode, value}]`), `loads`: `[{name, rail, current_ma}]`, `show` (`all`) | Each rail's current, power and regulator loss in each mode; the battery's average and peak. |
| `calc_battery_life` | no | `capacity_mah`, `average_current_ma` | Capacity over average current (TI SWRA478D), with SWRA349's warnings; self-discharge left out (B229). |
| `calc_track_width` | no | `layer` (`outer`, `inner`), `current_ma`, `copper_thickness_mm`, and `temperature_rise_c` or `width_mm` | Brooks and Adam's fit of IPC-2152's charts: the width for a rise, or the rise at a width; inner layers at 2 oz only. |
| `layout_playbook` | no | `section` (`""`: what it is, its sections and the order of work) | One section of the layout playbook: `order`, `floor-plan`, `lining-up`, `decoupling`, `crystals`, `switching-regulators`, `tracks`, `radio`, `routing`, `heat`. |
| `save_board` | no | `accept_loss` (false; only after the user said yes to the losses a previous answer named) | Saves the board as it is now, with the session's journal, as a new KiCad project in `<board root>/perfboard-out/<board>-<n>/`; never over a file. Saved for the KiCad release of the file the user gave (9.0 or 10.0, KiCad's own downgrade), or in the newest format when KiCad would cut something or the file is a nightly's. The answer lists the files, says whose rules the project holds, what the user's KiCad got and which KiCad opens the board. Details: [Saving the board](#saving-the-board-l1-t2-l1-t3). |
| `bug_report` | no | `include_board` (true; false: leave the user's board out of the zip, which then can't be replayed) | Packs the session into one zip on the user's disk, `<board root>/perfboard-out/report-<n>.zip`: the journal, the versions and, unless `include_board` is false, the board as it was opened with its project and rules file. **Sends nothing.** Its description says so, says the board is the user's design that a public issue would make public, and tells the AI to ask the user about the board first. The answer lists every file with its size and tells the AI what to say to the user. Details: [The bug report](#the-bug-report-l1-t7). |
| `picture` | no | `layers` (KiCad names: `F.Cu`, `B.Cu`, `In1.Cu`, `F.SilkS`, `Edge.Cuts`, ...), `highlight_nets` (up to 8), `marks` (`drc`, `decoupling`, `fixed`), `region_mm`, `width_px` (0: 1,200; at most 1,568) | A PNG (an MCP image) and its one-line summary (`Render`). |

**Which router `route_board` uses (M7b-T16, the user's Q26 a, 2026-11-16).** *The name (B687, the user,
2026-11-19): in every text a user or their AI reads, the router is "perfboard's in-house router", and after the
first mention "the in-house router" or "the router"; "Loom" is the internal name and stays in this design's
prose, the engine, the plans and the count sheets. A test (`tests/test_public_name.py`) fails if a text a user
reads holds it.* Loom, our own router, is the default. Freerouting is still there: say `router: "freerouting"`. Loom won the measured run (M7b-T15) where it
counts most: it joined every connection on multichannel and One-Air-Max (Freerouting left up to 15), took 3 to
31 % of Freerouting's time, gave the same route every time, and drew no copper error. **Its known shortcomings,
said plainly:**
- **More vias than Freerouting on the denser boards:** 1.34 to 1.75 times on One-Air-Max (fewer on
  multichannel). Each via costs money and a little signal quality. BACKLOG B402; stage 2's
  first goal.
- **A big board is not finished:** on kit-dev-coldfire (538 connections) Loom leaves 37 to 52 connections (7 to
  10 %). Freerouting gave no route at all there within 2 hours. BACKLOG B430. The answer names what is left
  (L1-R1); `show_unrouted` lists all of it.
- On that board Loom's own count is higher than KiCad's (50 against 37: a counting gap, not hidden copper, B419).
  The answer's "left" is KiCad's count; Loom's line says what its plan did not draw, and that KiCad's count is
  what is left.
- With `keep`, a connection that must run beside a kept track at the exact clearance can stay unrouted (seen
  on one board: B412).
- Loom never rips up the board's tracks: `rip_up` is Freerouting's only.
- **With `--no-freerouting`** (the container image): `route_board` has no `rip_up` and no router to choose; its
  description names perfboard's in-house router only. A `router` other than `in-house` or `loom` (or the engine's `ROUTER_UNAVAILABLE`)
  gets a plain error: "ROUTER_UNAVAILABLE: Freerouting is not in this build of perfboard (the container image).
  route_board uses perfboard's in-house router, the only one here: leave router out. To route with Freerouting, build
  perfboard from source (docs/build.md in perfboard's source)." Nothing changes on the board.
- Rarely, Loom can't keep a board's own copper (copper with no net, or blind or buried vias: B386) and refuses
  the route with a hint: clear the tracks, or use Freerouting. Locked copper of this kind is refused even with
  clear. Freerouting keeps such copper.

## Warnings at open (L1-T4)
The launch says: "Claude routes and checks the KiCad board you placed, as far as it can, and tells you exactly what
is left and what is wrong"; placing parts is experimental, and pairs are routed as plain tracks (the L1 plan). A
board that asks for more still opens: `open_board` warns, in plain words, before any change. Only a board file newer
than our KiCad is refused. The answer, in this order: what the board is (`opened <board>: N copper layers, P parts;
<metrics>; revision 0`), the warnings (`warnings (tell the user about them before any change):`, then one line each,
`- ...`), the full DRC at open (B609), what to do next. A board that asks for nothing more gets no warning line. The
texts below are the code's (`answers.py`); a test pins each.

**Refused: a file newer than our KiCad.** Before the engine sees the file, the adapter reads its `(version N)` (it
already does for `save_board`). Above the newest version our pinned KiCad reads (`answers.NEWEST_FILE_VERSION`, our
pin's `SEXPR_BOARD_FILE_VERSION`; a test reads the pin's header so a KiCad move can't leave it stale), the open is
refused with both numbers, because KiCad itself loads such a file without a word if it happens to parse (B653):
"BOARD_TOO_NEW: not opened: <board> is board file version <file>, saved by a KiCad newer than perfboard's; perfboard
reads board files up to version <ours>. Nothing was changed". Hint: "tell the user perfboard can't read this file
yet; if their KiCad has `kicad-cli pcb downgrade`, a copy saved with `--target 10.0` opens here". The open board
stays open.

**The warnings, each with its rule and its text.** Every fact comes from the engine (`SessionInfo`, and
`SessionInfo.open_facts`, read once at open), never from the adapter reading the files.
1. **The facts could not be read** (`open_facts.read_error`, code `OPEN_FACTS_FAILED`): a failure while reading them
   never fails the open. "the checks at open failed (OPEN_FACTS_FAILED): perfboard could not tell whether this board
   is inside what it is made for; treat it as outside".
2. **6 or more copper layers** (`copper_layer_count`, the copper layers the board has turned on): "N copper layers:
   perfboard is made and measured for 2- and 4-layer boards; on more layers its router may leave connections or
   run long". (Loom does not settle on cm5, 6 layers: B321.)
3. **Pair or length rules, KiCad's own** (`open_facts.pair_length_rules`), from two places KiCad keeps them:
   - the board's custom rules file: a rule with a constraint of a pair or length kind (KiCad's keywords, said in
     plain words: `length` "length", `skew` "length match (skew)", `diff_pair_gap` "pair gap",
     `diff_pair_uncoupled` "how far a pair may run apart", `net_chain_length` "net chain length", `stub_length`
     "stub length"; parsed by KiCad's own parser, as the DRC read it);
   - a net class that holds a pair of nets by KiCad's own pair rule (`DRC_ENGINE::IsNetADiffPair`: names ending
     `+`/`-` or `P`/`N`, both nets on the board) and sets that pair's diff pair width or gap **away from KiCad's
     defaults** (read from KiCad itself: a net class KiCad fills with its defaults, 0.2 mm and 0.25 mm), or a net
     class that names a tuning profile. KiCad gives every net class a diff pair width and gap (the default class
     too), so only a value the designer changed says the designer set a pair rule (a designer who chose exactly
     the defaults is not seen: B651). Each pair counts under the class its value comes from (KiCad's effective
     class).

   What perfboard keeps: Loom draws each net of a pair at the pair width KiCad's rules give it (measured: a copy of
   a demo board with its pair width set to 0.3 mm got 0.3 mm tracks on all its pairs and every other net its own
   width), but each net on its own. What KiCad's DRC checks: a rules file's pair and length rules, yes; a net class's pair width
   and gap, no (at our pin they become rules with only a preferred value, `drc_engine.cpp`, and the DRC checks only
   a minimum and a maximum, `drc_test_provider_track_width.cpp`, `drc_test_provider_diff_pair_coupling.cpp`). Text,
   with a rule of each kind: "pair or length rules (net class Default: pair width 0.15 mm, gap 0.15 mm, 2 pairs such
   as /D+ and /D-; rule 'usb' of the rules file: length, how far a pair may run apart): perfboard routes each of
   these nets alone, at the pair width KiCad's rules give it, but not side by side at the pair's gap, and it does not
   match lengths. KiCad's DRC checks the rules file's rules (check_drc); KiCad's DRC does not check a net class's
   pair width and gap: look at these pairs yourself in KiCad. To keep them, route these pairs in KiCad first, then
   open the board again: route_board keeps tracks that are already there as long as no part moved (existing_tracks
   auto, the default)". Only the sentence for the kinds present is said. **Not counted:** pairs by name alone (USB
   D+/D- on 8 of the 10 launch boards, One-Air-Max among them, with KiCad's default pair values), and length tuning
   patterns saved in the board (One-Air-Max has two): neither is a rule (BACKLOG B651).
4. **BGA-class parts** (`open_facts.grid_parts`). The rule, from each pad's place in its part's own frame, its kind
   and its net (KiCad's, read at open): a surface pad (no drilled hole) is **under the body** when the same part has
   other surface pads in line with it on all four sides: one further left and one further right in the same row
   (within 1 µm in y), one further up and one further down in the same column (within 1 µm in x). Such a pad can be
   reached only between other pads or through a via (a fan-out). A part is BGA-class when its pads under the body
   carry **at least 4 different nets** (pads of one net count once: a thermal pad split in pieces is one way out;
   pads with no net don't count, and neither does a net no other pad of the board is on: KiCad gives each
   unconnected pin a net of its own). Through-hole pads never count (a 3-row through-hole header escapes on any
   layer). Why 4: an odd-sided QFN's thermal pad (1 net) and a power package with up to 3 exposed pads stay out (the
   Infineon VQFN-56 on vme-wren has 2); a ball grid of 4 by 4 or more is in. Text: "BGA-class parts (a grid of pads
   under the body): J4 (36 pads under it, on 26 nets): perfboard's in-house router makes no fan-out (the short tracks and
   vias that lead inner pads out between the others), so connections to their inner pads may be left unrouted". At
   most 5 parts named, then how many more. **Known gaps** (B652): a ball grid of 3 by 3, very fine pitch parts with
   every pad on their edge, staggered dual-row QFNs and LGAs, and grids turned in their library frame are missed; an
   aligned dual-row QFN is counted on purpose.
5. **No board outline** (`SessionInfo.outline_box` unset: no closed outline on Edge.Cuts): "no closed board outline
   (Edge.Cuts): perfboard can't tell where the board's edge is, so place_parts keeps parts within the box they cover
   now and the router stays within the pads' box, not inside the board you mean; draw a closed outline in KiCad and
   open the board again" (`solvers::SearchArea`, `solvers::RouteGrid`).
6. **A rules file KiCad's DRC could not read** (`open_facts.rules_file` set, `is_rules_file_read` false): "the rules
   file <name> did not read: KiCad's DRC here runs without the board's custom rules; fix it in KiCad (Board Setup,
   Custom Rules)".
7. **Pours whose order perfboard chose** (B613; `open_facts.pour_ties`): two copper pours of different nets on one
   layer, with the same priority, that overlap or come within their clearance of each other (the second's outline
   meets the first's grown by the gap KiCad's fill keeps: the larger of the clearance and the physical clearance
   KiCad's DRC gives between them, plus KiCad's extra clearance; none when no rule sets either), where at least one
   of them had no ID of its own in the file (KiCad 5's `(tstamp 0)`), or shared another's, and got one at load
   (B601). KiCad's fill then lets the pour with the larger ID go first, so our seeded IDs, not the designer, decide
   which pour keeps clear of the other: "pours that tie: +5V and +12V on F.Cu meet within their clearance, with the
   same priority, and at least one of them had no ID of its own in the file (or shared another's): perfboard fills
   +12V's first, so +5V's keeps clear of it; that order is perfboard's, not the designer's: set a priority in KiCad
   (zone properties)".

8. **Parts, tracks or vias whose ID is not their own** (L1-F3, B612; `open_facts.shared_id_items`): a footprint,
   track, arc or via whose ID another item of the board has too (any item KiCad's ID index can hold: parts and
   everything in them, tracks, pours, drawings, groups), or that has the all-zero ID, which KiCad reads as "no
   item". **Why it matters:** the engine finds items by their ID to change, undo, check and record an edit (its
   part list, the model, the undo snapshots, the routing record, the saved pour states, the findings' items), so
   on such a board an edit could land on, or be undone onto, another item than the one meant. Seen with the
   engine's refusal taken out (`tests/boards/shared-ids`): turning R1, whose ID is the all-zero one, is committed
   to KiCad's board, then the model can't find R1 by its ID ("model refresh: no footprint with ID
   00000000-0000-0000-0000-000000000000") and the session is broken (only CloseSession works). Text, on that
   board (687 characters; the why is said in the refusal, not here): "parts, tracks or vias whose ID is not their
   own (part R1 (all-zero ID), track on N1 (all-zero ID), via on +5V (shared ID), via on GND (shared ID)): every
   change is refused on this board (moving, placing, routing, refilling); the views, check_drc and picture still
   work, but a DRC finding on one of these items may name the other. To fix it, <the fix>". At most 5 items
   named, then "and N more". **The fix**, the same words in the engine (`kicad::k_sharedIdsFix`, every
   shared-ID hint) and the adapter (`answers.SHARED_ID_FIX`; a test compares the two): "open the board in KiCad's PCB editor and save it there (KiCad gives repeated IDs new ones when it opens a board, as its Tools > Repair Board does), then open it here again; an item KiCad leaves with the all-zero ID needs a new one: cut a part and paste it back in the same place (a paste gives new IDs), or delete a track or via and draw it again". A pasted
   part lands at the cursor, so the words say "back in the same place".

   **Refused on such a board:** `move_parts`, `refill_zones`, `place_parts` and `route_board`, each with one line
   before the engine is asked: "SHARED_ITEM_IDS: nothing changed: this board has parts, tracks or vias whose ID is
   not their own (part R1 (all-zero ID), ...), and perfboard finds items by their ID to change, undo, check and
   record an edit, so an edit here could land on another item than the one meant (hint: tell the user: <the
   fix>. The views, check_drc and picture still work)". The engine's own refusal says the same, word for word up
   to the hint (its hint is the fix alone). **Where:** the engine refuses every change on such a board by itself (the Session's
   `SHARED_ITEM_IDS`, first, nothing changed: `Apply` with a change or a refill, a dry run too,
   `OptimizePlacement`, `Route` and the two route imports a replay makes), so the harness and `perfboard-engine
   run` are safe too, as with `ZONES_TIED`; the adapter refuses first only to give its one plain line without a
   round trip (the engine's own text is the same reason). **Not refused**, because they only read or need a change
   first: `open_board`, the views (`list_parts`, `show_*`), `metrics`, `check_drc` (its counts are KiCad's; only a
   finding on one of these items may name the other), `picture`, `layout_playbook`, the calculators, `bug_report`
   (a report of such a board is what the authors need), `undo` and `save_board` (both need a change, and none can
   be made).

   **Two parts that share one ID: not opened.** Our model keeps parts by their ID (`model::Board::FindPart`), so
   two parts with one ID can't be modelled without changing an ID, which this task does not do. Before L1-F3 the
   engine stopped on a failed check inside the model ("BoardBuilder: a part ID repeats": `serve` itself ended).
   Now the open is refused (`OpenSession`: `FAILED_PRECONDITION`, `SHARED_ITEM_IDS`, nothing changed): "not
   opened: two or more parts share one ID (part R1 (shared ID), part R2 (shared ID)), and perfboard keeps parts by
   their ID, so it can't open this board as it is; nothing changed" (hint: the fix). The model's refusal has its
   own type (`kicad::SharedPartIdsError`), so no other refusal at load reads as shared IDs (`api::ToLoadRefusal`,
   pinned by a unit test). `serve` goes on: the next board opens. The board that was open before is closed, as by
   any open (the adapter closes it first; B690). A part with the all-zero ID alone, or a part whose ID a track or
   another kind of item has, still opens with the warning above. B684 asks whether such a board should open to be
   read.

   **Who can meet it:** KiCad's PCB editor runs Tools > Repair Board quietly at every open (`pcbnew/files.cpp:878`
   at our pin) and marks the board changed, so a board saved from the editor after it was opened has no shared
   ID. Its repair (`BOARD::RepairDuplicateItemUuids`, footprints first) keeps the first of the items with one ID,
   so one item with the all-zero ID can stay; a paste gives new IDs (`pcbnew/tools/pcb_control.cpp`). So the users
   who can meet this have a board file no KiCad editor has saved since it got its repeats: written by a script or
   another tool, merged by hand or by git, or a KiCad 4 or 5 file with `(tstamp 0)` on parts or tracks, opened
   here as it is (`kicad-cli` and headless loads, ours too, don't repair). None of the 19 corpus boards and none
   of the 7 open launch boards has one (the L1 plan's F3 note; B612's count). **Not counted** (B682): pads and
   footprint fields that share an ID (cm5 and RoyalBlue54L's pads, One-Air-Max's and moteus-r5's fields), zones
   inside parts, drawings and groups; the board's own zones get their own ID at load (B601).

After the warnings that can leave connections open (layers, BGA-class parts), one more line: "after a route,
show_unrouted lists every connection left open".

Not warned (BACKLOG B650): blind, buried and micro vias (the plan's quality bar names them; no fact in the API, and the
only corpus board with them, RoyalBlue54L, has 8 layers).

**`save_board`'s rules line (B484):** whose rules the saved project holds is now the engine's word
(`open_facts.project_file`, `rules_file`, `is_rules_file_read`), not the adapter's reading of the folder.

## The route answer (L1-R1)
The launch's claim says the user is told exactly what is left and what is wrong (the L1 plan, "Re-plan of
2026-11-19"). So a route that was taken answers in this order (`answers.route_summary`), the important lines
first, as a phone shows them:

| Line | When | Text |
|---|---|---|
| What it joined | always | `routed with perfboard's in-house router in 183.7 s: 501 of 538 connections joined (93.1 %); tracks 9786.832 mm, vias 275` (the router's time; joined is the connections less KiCad's count, never below 0) |
| What this route joined | the board's own tracks were kept (`keep`, or `auto` that kept them) | `of these, this route joined K; the others were joined by the board's own tracks` (K: KiCad's count before less after, never below 0) |
| The revision | always, high up so no cut can take it (`undo` needs it) | `revision N: routed; unrouted 37, ratsnest ..., tracks ..., vias ...` (the same KiCad count) |
| What is left | always | `left: N connections (KiCad's count after the route, its pours refilled), power and ground first, then the longest:` (`; the first K named` before the colon when fewer than 20 fit); with nothing left: `left: 0 connections (KiCad's count after the route, its pours refilled): every connection is joined` |
| A kind of net | when it has any left | `power and ground (N): if this net has its own pour on another layer, add a via from the pin to that pour in KiCad (never to another net's pour); if not, draw the track by hand; a fine-pitch pin may need a thinner track than its net class asks for`, then `other nets with a copper pour (N): ` and the same words, then `signal (N): draw these by hand in KiCad` |
| An open connection | up to 20, fewer if the answer would pass 4 KB; by kind in that order, each kind longest first | `- +3.3V: U102.68 to U102.81 (6.649 mm)` (a pad by its part and number; an end that is copper by its kind and place: `- GND: U102.56 to track@136.713,111.763 (5.493 mm)`) |
| The rest | more left than named | `17 more not named here: +3.3V 9, GND 8` (by net, the most first, the first 8 nets), then `show_unrouted lists them, the longest first, as many as fit in one answer; show_net NET lists one net's open connections` (show_unrouted's answer stops at 4 KB, about 55 connections, and has no offset, so it can't promise all) |
| A list that disagrees | KiCad's list holds another count than the route report (never seen) | `note: KiCad's list below holds N; show_unrouted is the one to trust` |
| A list that can't be read | a view read fails after the route was taken | `the list of open connections could not be read: show_unrouted lists them` (the route stands, so this is an answer, not an error) |
| What is wrong | always | `what is wrong: run check_drc with no parts (KiCad's full DRC of the whole board); before you order, run DRC in KiCad too` |
| Then | as before | `existing tracks: ...`, `tracks and vias: ...`, the router's own line (`the router's own count: first pass N, passes N; its plan did not draw N (KiCad's count above is what is left); its own check threw away N paths`), the rules the router can't read, nets not tried, a clock or budget that cut it short |

**Rules.**
- "Left" is KiCad's count after the route (`RouteReport.unrouted_after`, KiCad's ratsnest with the pours
  refilled). No other number in the answer reads as "left": the count before the route is not said, and
  the router's own line says `its plan did not draw N (KiCad's count above is what is left)` (B419: on kit-dev-coldfire
  Loom's plan leaves 50, but the refilled pours join 13 of them, so KiCad counts 37).
- The connections named are KiCad's list after the route: the unrouted view, the one `show_unrouted` gives, asked
  for every item. Each net's kind comes from the engine's net roles (the decoupling view's `rails`,
  `analysis::NetRoles`): power and ground by name, typed pins or net class; "other nets with a copper pour" are the
  nets whose only sign is a copper zone on them (role `unknown`); every other net is signal.
- The answer is built to fit 4 KB: names are left out, one by one, until it fits; the counts and the revision
  never are.
- **What the answer can't say yet** (the engine doesn't give it): on which layers a net has its pour, and on
  which layers a pad is. So the via is said with its "if", and only to the net's own pour (a pin of GND_SENSE
  must not go to GND's plane): true for a net with no pour too (BACKLOG B660). Which power pins leave their pad
  with a track thinner than their class asks for (the L1 plan's V1 note): until the engine counts them (B661) the
  hint says "a fine-pitch pin may need a thinner track", and the builder has a marked place for the count.
- A route not taken starts with `nothing changed: CODE: ...`, then `the route that was not taken would have left
  N (KiCad's count)`, then what the router did; its own line then says `(KiCad's count above is what it would have
  left)`. Nothing is named (the board is as it was), and the engine's own summary (`37 unrouted (was 548)`) is
  not shown.
- In the image (`--no-freerouting`) a route that names Freerouting still gets `answers.NO_FREEROUTING`, and
  nothing runs.

**Two real answers** (the built engine on the build machine, `test_route_answer_engine.py`, 2026-11-19; the
logs in `build/r1-final/`; the first line and the own-count line are worded as since B687, the numbers are from the run). kit-dev-coldfire as its engineer placed it, tracks cleared, the in-house router:
```
route_board {"existing_tracks": "clear"}
→ routed with perfboard's in-house router in 183.7 s: 501 of 538 connections joined (93.1 %); tracks 9786.832 mm, vias 275
  revision 1: routed; unrouted 37, ratsnest 126.504 mm, tracks 9786.832 mm, vias 275
  left: 37 connections (KiCad's count after the route, its pours refilled), power and ground first, then the longest:
  power and ground (37): if this net has its own pour on another layer, add a via from the pin to that pour in KiCad (never to another net's pour); if not, draw the track by hand; a fine-pitch pin may need a thinner track than its net class asks for
  - GND: P303.40 to U301.105 (21.468 mm)
  - +3.3V: U102.68 to U102.81 (6.649 mm)
  - +3.3V: U102.81 to U102.93 (6 mm)
  - +3.3V: U102.57 to U102.68 (5.5 mm)
  - GND: U102.56 to track@136.713,111.763 (5.493 mm)
  - GND: U102.82 to track@141.388,109.138 (4.954 mm)
  - +3.3V: U301.24 to track@203.454,101.788 (4.329 mm)
  - GND: U301.33 to track@190.513,100.013 (4.306 mm)
  - +3.3V: U102.14 to track@130.882,93.798 (4 mm)
  - +3.3V: U102.34 to U102.41 (3.5 mm)
  - GND: U102.35 to U102.42 (3.5 mm)
  - GND: C115.2 to U102.56 (3.241 mm)
  - +3.3V: C115.1 to U102.57 (3.163 mm)
  - GND: U301.85 to track@201.413,124.388 (2.974 mm)
  - GND: U102.3 to track@140.663,91.063 (2.75 mm)
  - +3.3V: C116.1 to U102.68 (2.714 mm)
  - GND: U102.67 to track@136.718,111.76 (2.695 mm)
  - GND: C310.2 to U301.85 (2.6 mm)
  - GND: U102.15 to track@133.543,91.44 (2.503 mm)
  - GND: U102.35 to track@125.349,100.772 (2.49 mm)
  17 more not named here: +3.3V 9, GND 8
  show_unrouted lists them, the longest first, as many as fit in one answer; show_net NET lists one net's open connections
  what is wrong: run check_drc with no parts (KiCad's full DRC of the whole board); before you order, run DRC in KiCad too
  existing tracks: clear (asked)
  tracks and vias: 3554 added, 3188 of the board's own replaced
  the router's own count: first pass 464, passes 24; its plan did not draw 50 (KiCad's count above is what is left); its own check threw away 3 paths
```
Its full DRC then: `unconnected_items` 37, and the same 37 connections (by net and the two ends' parts) as
`show_unrouted`'s list. multichannel as its engineer placed it, tracks cleared, the in-house router (nothing left):
```
route_board {"existing_tracks": "clear"}
→ routed with perfboard's in-house router in 3.7 s: 200 of 200 connections joined (100.0 %); tracks 2412.558 mm, vias 42
  revision 1: routed; unrouted 0, ratsnest 0 mm, tracks 2412.558 mm, vias 42
  left: 0 connections (KiCad's count after the route, its pours refilled): every connection is joined
  what is wrong: run check_drc with no parts (KiCad's full DRC of the whole board); before you order, run DRC in KiCad too
  existing tracks: clear (asked)
  tracks and vias: 1001 added, 605 of the board's own replaced
  the router's own count: first pass 200, passes 0; its plan did not draw 0 (KiCad's count above is what is left); its own check threw away 0 paths
```

## The physics answer (M5-T19)
`check_physics` sends one `Analyze` (M5-T18) and gives its reports as one text of at most 4 KB
(`answers.physics_answer`). The engine's words are used as they come: each report's `summary`, `limits_brief`,
`estimate`, `cant_know`, `heuristics`, `sources` and each finding's `why`; the adapter adds only places in mm, names
and the lines below. None of these words holds an internal BACKLOG row number (the engine's words were cleaned of
them in M5-T19; a test on each side). The rules, each pinned by `tests/test_check_physics.py`:
- **Stale fills first.** When a report read pour fills made for another placement (`fills_stale`), the first line
  says so, since when, which checks read them, and "refill_zones refills them, then call check_physics again".
- **The head.** "check_physics at revision R, <the whole board | the region ... mm | only parts ...; nets ...>:
  estimates from the board's geometry by simple rules, not measurements; a finding is a place to look, not a verdict,
  and none found does not mean the board is right".
- **The default form, each check in the order asked, every check always there:** its summary (the return path's
  with the engine's line about the slow nets as it is); the lines that must stay (what the scope left out; an assumed
  stackup, "a stand-in, not this board's"; what the return path did not check; for too thin the nets with no current,
  "not checked, no current given: ...", the names given but not on the board, with no tracks, or twice; in a region,
  that a net's verdict is about its narrowest track anywhere on the board); its findings, in the order below;
  then how many more (below); then ONE line: "an estimate, not a measurement:
  <the engine's limits_brief> (the full list of what it can't know, its rules of thumb and sources: check_physics
  with details true)". The room left after the head, the summaries and the brief lines is shared: findings are added
  one of each check at a time, so no list pushes another check out; a check asked alone gets the whole room. The rest
  are counted: "... N more: ask for this check alone (with the same currents, for too thin), or a scope (parts, nets
  or region_mm)", or, when the check was asked alone, "... N more: ask for a scope (parts, nets or region_mm)". A
  check whose first finding can't fit says "... N findings, none shown here (no room): ..." with the same advice.
  Name lists in a check's top lines show 8 names, then "and N more", so nothing can push out a brief line.
- **`details: true`:** instead of the brief line, "what it is: <estimate>" and "what it can't know:" with every line,
  never cut; then its sources and heuristics if they fit, else one line that they were left out for room. A check
  whose full limits don't fit beside the checks before it (each with its first finding) is not answered: one line
  names it, with no number of it, and says to call `check_physics` with that check alone and details true. The
  description tells the AI to call it with details once when it first tells the user about a check's result.
- **Findings, and their order per check:** power loops: the hot loops longest first (ties in the engine's order,
  the chips by natural refdes; a converter with no loop measured last), each with its chip, switch net, kind, the
  loop through its capacitor, each half and the switch pin to the inductor straight ("hot loops (found by pin names,
  a heuristic), then decoupling loops, each the longest first"), then the decoupling loops, the longest first;
  return path: gaps, then layer changes, in the engine's order (likely fast first, each group worst first), each
  with its `why`, its place in mm, "likely fast (heuristic: ...)" or "no name calls it fast" (a far plane is in the engine's own `why`: named, not judged);
  too-thin checks in the engine's order with their verdict word for word ("covered by its own copper: not judged"
  too), their `why`, the narrowest track's place, the current's source, and "(its source calls this current a
  stand-in)" when its source's quote says so, in the engine's order (too thin worst first, then covered, wide
  enough, not checked); then the switch nodes' routed tracks.
- **Never in an answer:** a sentence that calls the board right or a finding a must-fix; the kinds the engine does
  not build (IR drop, EMC, heat: the tool's `checks` take only the three); the router's internal name; a row number.

## Saving the board (L1-T2, L1-T3)
`save_board` takes one argument, `accept_loss` (default false; below). It calls the engine's `Export` (format
`kicad`) and writes a new folder
`<board root>/perfboard-out/<board>-<n>/`, where `n` is one past the highest save of that board there (a name
already taken is skipped):
- the board, its project and its rules file, renamed `<board>-<n>.*`, so KiCad opens them together. **For the
  user's own KiCad (L1-T3):** at `open_board` the adapter reads the `(version N)` of the board file the user gave
  (before the engine opens it, so it is the file as given, and one read; a file the user's KiCad saves later in
  the session doesn't change it). A file of 20241229 or older is saved for KiCad 9.0, one up to 20260206 for
  KiCad 10.0 (`Export`'s `kicad_target`: KiCad's own downgrade, in the engine), so a KiCad 10 board is not cut
  down to 9. Then the folder holds that one board file, its project and its rules file (KiCad's view settings
  stay behind, as in KiCad's own project export), and nobody can open a second board file by mistake. A file
  newer than 20260206 (a nightly's), or one whose version can't be read, is saved in the newest format, with
  its view settings, as before. If KiCad would approximate or leave out something for the user's release, the
  newest-format files are saved instead, and the answer names each loss in KiCad's words (with KiCad's note) and
  says the user can still have the copy for their KiCad. Only after the user says yes to exactly those losses
  does the AI call `save_board` with `accept_loss: true` (the tool's description says so: never on its own);
  then the copy for the user's release is written and the answer lists the losses accepted (B489). Via
  protection that KiCad 9.0 lacks and the board had switched off is not a loss (B487: the engine's note says how
  many vias). A board whose two formats don't fit in one answer from the engine is saved in the newest format
  alone, said plainly; one too big even for that is refused (`SAVE_FAILED`, B488). The journal rebuilds the
  newest-format board (`replay`, then `--save-copy`), except after a route that cleared the board's own tracks,
  where the journal's line says it may not yet (B491);
- the session's journal, `<board>-<n>.journal.jsonl`, which `perfboard-engine replay <board> <journal>` reads.
  Its header's `board_path` is written as the board's path in the board folder, not the full path the engine
  opened (a journal travels: `report`, L1-T7); `replay` opens the board named on its command line and checks its
  load fingerprint, never that path. Only that field changes; a journal not in the expected form is kept as it
  is, and the answer says so;
- the project's `fp-lib-table`, if it has one, with each `(uri ...)` value in the project's folder pointed back to
  the board's own folder by a relative path (`${KIPRJMOD}/../../multichannel/x.pretty`), written in quotes as
  KiCad's reader takes it; names, options and descriptions stay as they are (B446). A table the reader can't
  follow is saved as it is, and the answer says KiCad won't find the project's own libraries from that copy.

The answer (about 8 lines): the folder; each file and what it is; whose rules the project holds (the project
named like the board, which the engine loads, with its rules file, or KiCad's defaults, plus a rules file named
like the board if there is one: B481; since L1-T4 in the engine's words, which project and rules file it read,
`SessionInfo.open_facts`, B484); one line on the
user's own KiCad ("Saved for KiCad 9.0, the release of the board the user gave (...), by KiCad's own downgrade
(file 20241229); nothing was approximated or left out", or "KiCad 9.0 can't hold this board as it is (...):
Barcodes (2, approximated). So it is saved in the newest format only, which needs a KiCad nightly ...; nothing was
forced", or "Kept in the newest format only: the user's board file is version N, newer than every KiCad
release"); which KiCad opens the board, from the saved file's own version, in one function
(`answers.kicad_that_opens`: "KiCad 9.0 or newer", or a KiCad nightly whose file format is dated 20261031 or
later); that 3D models and drawing sheets named by a path in the project's folder are not pointed back (B483);
what to check before ordering.

Every folder and file is made new, never over anything; a save that fails part way removes what it wrote (an empty
`perfboard-out/` may stay). Refused, with nothing written: no change since the board was opened; a board root
inside the repo's `third_party/` (the default: KiCad's demo boards; B482); `perfboard-out/` that can't be made or
written (`SAVE_FAILED`: a read-only folder gets the hint to tell the user, anything else its reason) or that leads
outside the board root (a link); an exported file name that is not the board's (a path, or another name); the
engine's export failing (its own code and hint). `open_board` with no name lists the saved copies apart, in one
line (how many, the newest); they open by name like any board. The head-to-head's runs start the adapter with
`--no-save`.

## The bug report (L1-T7)
`bug_report` has one argument, `include_board` (default true). Only when the user wants to report a problem; the
description tells the AI to ask the user about the board first if they have not said. The zip is
`<board root>/perfboard-out/report-<n>.zip` (`n` one past the highest; create only; never over a file), in the full
tool sets with `save_board` (so not with `--no-save`, not in `--tools plain`), and made by `reporting.py`; the facts
of this machine and user that must stay out are `privacy.py`'s (`scrub` for perfboard's own text, `find` to count in
the user's own files). The engine's journal is asked of the live session (`GetJournal`), so the tool works while the
session is open: a session with no change yet is reported (the journal is its start), and a refused step is not in
the journal (it changed nothing), which the answer says.

**In the zip** (one folder `report-<n>/`, entries in this order, one fixed file time of 1980, plain-file permissions,
no links; at most 25 MB, checked while packing, so a huge board is not packed to the end):
`README.txt` (what it is, the list of files, the notes, how to replay), `versions.txt` (engine and KiCad commits,
adapter, `mcp` and Python versions, the system, the user's board file version and which KiCad opens it, the file
versions perfboard reads and writes, the tool set and flags it ran with, the number of journal entries, what the engine read
of the project and rules file, whether the board is in the zip), `journal.jsonl` (the session's journal, its
header's `board_path` set to `board/board.kicad_pcb`: the full path the engine opened is never in it), and, with the
board, `board/board.kicad_pcb`, `board/board.kicad_pro` and `board/board.kicad_dru` (the ones beside the board, if
they exist; copied exactly as they are). **Why these:** a replay opens the board named on its command line and checks
its load fingerprint; the router and the checks read the project's net classes and the rules file, so a replay needs
them; the journal is what is replayed. **Not in it:** the footprint library table and the libraries (the board file
holds its own footprints), 3D models, KiCad's view settings, anything outside the board folder, other boards, the
chat, environment variables. **The project's name is still in it:** the files are renamed `board.*`, but KiCad writes
the project's file name inside the project file and the board names its schematic, so the zip names the project; the
user's bytes are not changed, and the answer and the README say so and count it per file. **"As opened" has a limit:**
a file of the three that is a link out of the board folder is not packed (and the answer says so); one changed on disk
after the open is packed as it is now, noted, and listed "as it is now"; one that was not there at the open is left out
(the engine never read it) and noted; one that was there and is gone is noted. The journal's own entries are counted
(a move, a route, a refill and an undo are one each), not the adapter's revisions (an undo takes one from them).
`reporting.make` runs off the event loop (`asyncio.to_thread`).

**Private names.** perfboard's own two files are written through `privacy.scrub`: this user's home folder is `~`,
any `/home/<name>`, `/Users/<name>`, `/mnt/c/Users/<name>`, `C:\Users\<name>` or `/root` is `<home>`, this computer's
name `<host>`, this user's login name `<user>`; the whole answer goes through it too. The user's own files are copied as they are (a replay needs them exactly), so `privacy.find` counts what they
name (a home folder, this computer, this login name, a Windows home folder too) and the answer, and the zip's README,
say which file names one, how many times, never the name. In the image perfboard may not know the user's real login
name, so there only home-folder paths are found (the README says so). The way out is the report with no board.

**The answer** (the real one of the scripted session on multichannel: open, turn R1, undo, route, `bug_report`; the
machine check of 2026-11-19, commit `5fa0c39`; the project has no rules file). **It orders Claude never to send the
file** (its second line; the tool's description says the same, and the server's instructions in short), because Claude
reads it and a tool such as `gh` or `curl` could upload the user's design:
```
bug report made: perfboard-out/report-1.zip, a new file in perfboard-out/ at the top of the folder you gave perfboard (369.1 KB). Nothing was sent anywhere: it is one file on the user's disk, and only the user decides whether to share it.
Never upload, attach or send this file yourself, by any tool; only the user shares it.
In it (sizes before packing):
- report-1/README.txt (2.1 KB): what this zip is and how to read it
- report-1/versions.txt (678 bytes): the versions that ran, and how the server was started
- report-1/journal.jsonl (213.6 KB): every entry of this session (3 entries: moves, routes, refills and undos) and the reason given for each
- report-1/board/board.kicad_pcb (2.0 MB): your board as it was when this session opened it, before any change: your design
- report-1/board/board.kicad_pro (15.3 KB): its project (net classes and rule settings): the router and the checks read it
Tell the user plainly: this zip holds their board file, which is their design. Sending it to a public issue makes the design public. They can open the zip with any zip tool and read every file first. If they do not want the design shared, make the report again with include_board false: then it holds the journal and the versions only, and the authors can't replay it (a replay needs the board), so it helps less.
note: board/board.kicad_pcb holds your project's name (124 times): KiCad writes it inside the files, so it is in the zip although the files are renamed board.*
note: board/board.kicad_pro holds your project's name (once): KiCad writes it inside the files, so it is in the zip although the files are renamed board.*
note: a route in this session cleared the board's own tracks: its journal may not replay yet (a known problem)
The journal holds the changes that were made; a step that was refused or failed changed nothing, so it is not there: the user should say in the issue what they asked and what happened.
The user can attach it to an issue on perfboard's GitHub page (<the issue page's address, as the README gives it>), filling in the form: what they did, what they expected, and the output of `doctor`. Next: tell the user where the file is and what it holds.
```
With `include_board` false the "Tell the user plainly" paragraph reads: "this zip holds no board file. The authors can
see which changes were made and which versions ran, but they can't replay it, so a problem that needs their board
may need the user to share it another way. The journal names the parts that were changed and where they went." Notes
(at most 5 in the answer, then "N more notes are in README.txt in the zip"): a file that names a home folder, this
computer or this login ("board/board.kicad_pcb names a home folder (2 times); the file is copied as it is, so it is
in the zip"), a file that holds the project's name (counted, never named), a file that is a link out of the folder, a
file changed since the open, one that appeared or is gone since, a journal whose first line still
names the board by its full path, a route that cleared the board's tracks (its journal may not replay yet: B491).

**Refusals** (each a tool error `REPORT_FAILED` or `NO_BOARD`, with nothing left behind, and a hint): no board open
(the hint points to `doctor`); the board folder inside `third_party/` (B482); `perfboard-out/` a link out of the
folder, a file, or a folder that can't be made; a folder that can't be written (a read-only one gets the words "the
project folder is read-only?"); a zip over 25 MB (the way out is the report with no board); a file of the three over
300 MB; the board file gone since the open; the engine not giving the journal (its words scrubbed). A write that
fails half way removes the zip; an interrupt too.

## Schematics (M8b-T9; behind `--schematic`)
Not in the launch: the tools come only when the adapter is started with `--schematic`, so the tool sets above stay
as they are. With it, a full set gains 8 tools (`save_schematic` not with `--no-save`) and `full` also the schematic
playbook (`schematic_playbook`, a tool by section and an MCP prompt: `playbook/schematic.md`, the same four-part
rules; a test checks that every code it names is the engine's and every tool it names exists). One design at a
time: the engine holds one session, so `open_schematic` closes the open board and `open_board` the schematic; a
design with changes not saved is closed only with `discard` true (else `UNSAVED_DESIGN`), and the answer names what
it closed. One board for another is not refused, as before.

| Tool | Arguments (defaults) | What it does |
|---|---|---|
| `open_schematic` | `name` (`""`), `project` (`""`) | `name`: a new, empty schematic, its saved files named so. `project`: a KiCad project inside the board folder, read only (ERC, sheets, pictures, saving; changes answer `READ_ONLY_PROJECT`). Neither: the projects listed. |
| `apply_schematic` | `ops`, `intent` (`""`) | Ops by meaning, all or nothing: `add_sheet`, `add_symbol` (`prefix`, `symbol_text` or `library_name`, `sheet`, `fields`), `set_fields`, `connect` (`net`, `pins` as `{part, pin}`), `disconnect`, `name_net`, `mark_no_connect`, `remove_symbol`; each with `id`, `rationale`, `sources`; `@<id>` names a part added in the same call. A `connect` with an empty `net` makes a net with no name (M8b2-T4, Q99): 2 or more pins on one sheet, no power pin; the op's note gives the engine's name for it (`N$3`), `NAME_NEEDED` says when a name is needed, and `name_net` with that name as `old_name` names it later. Each change draws only its own new parts and never moves an old one. The answer: the revision and "the proof passed", the references given, each op's notes, the nets left with one pin, the `PWR_FLAG`s added and why. A refusal: each refused op's code and hint, and the proof's findings when the drawing was refused (`PROOF_FAILED`). |
| `layout_schematic` | `sheets` (`[]`: every page) | Lays the named sheets out again at once by the tidy rules (M8b2-T8): `"/"` is the root page. **It moves every part of the sheets it is given**; the design does not change, other sheets stay as they are, and the proof runs as for every change. One revision of its own, even if nothing moved; `undo_schematic` to the revision before brings the old drawing back. Call it once, when the design is in and before a person looks (a picture, a saved copy), not after every change. The answer: the revision, the engine's note (the sheets and their parts), "the proof passed", each page that grew or shrank, and a next step. A refusal changes nothing: `UNKNOWN_SHEET` (its hint lists the sheets), `SHEET_FULL` (a sheet does not fit even A1), `READ_ONLY_PROJECT`. A step-by-step `SHEET_FULL` hint names this tool last; it rarely cures that refusal (2 of 92 in the engine's seeded runs), so try the hint's first cures. |
| `run_erc` | `max_findings` (15) | KiCad's ERC: errors and warnings, each type's count, the checks it could NOT run with why, the checks the project turns off, its exclusions apart, then the first findings (errors first) with pins, labels and sheets. |
| `schematic_sheet` | `sheet` (`""`: the root), `max_items` (40) | One sheet: parts, nets, labels and power symbols, no-connect pins, the sheet list; cut to fit with a note. |
| `render_sheet` | `sheet` (`""`), `format` (`png`), `width_px` (0: 1,200) | One whole sheet with its frame, by KiCad's plotter: PNG, or SVG (not every client shows it). |
| `undo_schematic` | `to_revision` | Back to an earlier revision's design and drawing, as a new revision. |
| `save_schematic` | `folder` | The sheets and project file (our KiCad's newest format) into a new `perfboard-out/<folder>/` the user names; a taken name is refused, nothing is written over. Says `.kicad_prl` is not copied (B528), and for an opened project that the copy is what KiCad's loading made (B516). |

Measured once on the build machine (2026-11-20): the beacon-like design's 11 transactions through the tools, the
proof passed after each; ERC 7 errors, 110 warnings (B529, B531); the power sheet's PNG 87 KB; 4 files saved.

## Examples (multichannel, 2026-10-31)
```
(an older answer: since L1-T4 and M5-T11 the open answer also holds the warnings and the full DRC's counts)
open_board {"board": "multichannel/multichannel_mixer-unrouted.kicad_pcb"}
→ opened multichannel/multichannel_mixer-unrouted.kicad_pcb: 114 parts; unrouted 148, ratsnest 2656.238 mm,
  tracks 453.76 mm, vias 19; revision 0. Next: list_parts, show_unrouted, show_decoupling, check_drc, move_parts, picture, route_board, place_parts (experimental: only when the user asks).

list_parts {"parts": ["R34"]}
→ 1 footprint
  {"footprints":[{"ref":"R34","val":"R1206_10K_1%_0.25W_100PPM","fp":"Resistors SMD:RESC3216X65N",
  "at":[163,135.9],"bot":true,"box":[160.675,134.725,165.325,137.075],"pads":2,
  "pins":[["1","Net-(IC4B-OUT)"],["2","Net-(R34-Pad2)"]]}]}

list_parts {"max_items": 1000}
→ 114 footprints in the region; short form to fit 4 KB (list_parts with a few names gives the full detail and
  pin nets)
  {"columns":"part, x_mm, y_mm, rot_deg, side (T top, B bottom)","parts":[["C1",181.73,110.06,180,"T"],
  ["C2",186.46,101.73,180,"T"],["C3",182.46,103.66,0,"B"], ...

move_parts {"moves": [{"part": "R1", "turn_deg": 90}]}
→ revision 1: moved R1; unrouted 148, ratsnest 2654.435 mm, tracks 453.76 mm, vias 19
  (since M5-T9, with no check_drc before it: "quick DRC of the moved parts: ... (new or fixed isn't known: ...)",
  the NOT-checked line, and "note: copper pours are stale since revision 1 ...")

check_drc {"max_findings": 1}
→ DRC: 154 errors, 65 warnings
  note: the copper fills are from before your moves (stale since revision 1, not refilled yet), so findings about zones near moved parts
  may be missing or wrong; refill_zones refills them
  - unconnected_items: 148 (error)
  ...

undo {}
→ revision 2: undid 1 change(s): the board of revision 0; unrouted 148, ratsnest 2656.238 mm, ...

place_parts {}
→ placed 108 parts: wire 3349.6 -> 2142.0 mm, 1 of 8 seeds legal
  revision 3: parts placed; unrouted 202, ratsnest 2119.746 mm, tracks 453.76 mm, vias 19
  legal: True; wire (HPWL) 3349.64 -> 2142.01 mm; courtyard overlaps 0 -> 0; parts outside 19 -> 0; ...
  search 6.1 s of the 60 s limit
  108 of 114 parts could move; kept in place: a connector (6): J5, J9, J6, J7, J8, J1
  the board's 453.76 mm of tracks were made for the old places: route_board (auto) now starts from an empty board

route_board {}      (Freerouting then; since M7b-T16 this is {"router": "freerouting"}; the answer's form of
                   then: since L1-R1 it is as in "The route answer")
→ routed: 100.0 % of 200 connections, 0 unrouted (was 202), 2938.2 mm of track, 99 vias
  existing tracks: clear (parts moved since the tracks were made)
  ...
  tracks and vias: 1175 added, 159 of the board's own replaced

check_drc {}
→ DRC: 1 errors, 97 warnings
  - starved_thermal: 1 (error)
  - silk_over_copper: 66 (warning)
  ...

save_board {}      (L1-T2, L1-T3; the board root a folder "boards" holding multichannel/; one part nudged, the
                   engineer's tracks and vias kept; smoke's step 9b, 2026-11-17)
→ saved revision 1 of multichannel/multichannel_mixer.kicad_pcb into perfboard-out/multichannel_mixer-1/, a new
  folder at the top of the folder you gave perfboard, next to multichannel/ (not inside it); nothing written over:
  - multichannel_mixer-1.kicad_pcb: the board as it is now
  - multichannel_mixer-1.kicad_pro: its project (net classes, rule settings): the rules this session checked
    against, from the project beside the board, multichannel/multichannel_mixer.kicad_pro
  - multichannel_mixer-1.journal.jsonl: every change of this session; `perfboard-engine replay <the board> <this
    file>` rebuilds it
  - fp-lib-table: the project's footprint libraries, still read from multichannel/
  Saved for KiCad 9.0 by KiCad's own downgrade (file 20241229), the release of the board the user gave (the
    user's board file is version 20241229). Nothing was approximated or left out. Not a loss: KiCad 9.0 has no
    via protection (IPC-4761 covering, plugging, capping, filling); 29 vias had it switched off, which is what
    it means by none.
  Opens in: multichannel_mixer-1.kicad_pcb: KiCad 9.0 or newer.
  3D models and a drawing sheet named by a path in the project's folder are not pointed back. The user's own
    files were not changed. Before ordering boards: open it in KiCad, refill the zones (B), run DRC. The folder
    holds no schematic, so KiCad's DRC there cannot compare the board with one. Next: tell the user the folder
    and which KiCad opens it.
  (After a route that cleared the board's tracks, the journal's line reads instead: "every change of this
  session (a route here cleared the board's own tracks: such a record may not rebuild the board yet)", B491.)
```
A route's answer by the in-house router (`router: "in-house"`, or the old `"loom"`) has one more line, its own numbers (M7b-T9): what its first pass
and its passes drew, and the fallback (KiCad's router) when it tried any; what its plan did not draw (with the
connections not tried, if any), never called "left" (L1-R1); the paths its own check refused; and the
cross-check when the engine was started with `--loom-cross-check`, e.g.
`the router's own count: first pass 200, passes 0; its plan did not draw 0 (KiCad's count above is what is left);
refused by its check 0`. The whole route answer of today: [The route answer](#the-route-answer-l1-r1).

A calculator (ST AN2867's worked example, p. 13):
```
→ calc_crystal_caps(load_capacitance_pf={value: 15, source: {kind: app_note, title: "STMicroelectronics AN2867 Rev 25", locator: "§3.3, p. 13"}}, stray_capacitance_pf={value: 5, source: {...}})
crystal_load/1, calc_id sha256:d651d104...
result:
each_capacitor_pf = 20 pF: CL1 = CL2 = 2 × (CL − Cs), from CL = CL1·CL2/(CL1 + CL2) + Cs [1]
inputs:
crystal_load.load_capacitance_pf = 15 pF [2]
crystal_load.stray_capacitance_pf = 5 pF [2]
sources:
[1] app_note: STMicroelectronics AN2867 Rev 25, §3.3, p. 12–13
[2] app_note: STMicroelectronics AN2867 Rev 25, §3.3, p. 13
warnings:
- Cs is the microcontroller's pin capacitance plus the board's (ST AN2867 Rev 25, p. 11), ...
```
The longest worked example's answer, track width's (an inner layer, the rise from a width), is 3,171 bytes.

A real session, with the AI's own list of what got in its way: [the live session](../plan/milestones/d1-t16-live-session.md)
(2026-10-31, fixed in D1-T16b).

## Time
The whole open → place → route → DRC → picture session on multichannel takes about 31 s (exit check 18 allows
90). Routing One-Air-Max takes about 6 minutes: raise the client's tool time-out (adapter README).
