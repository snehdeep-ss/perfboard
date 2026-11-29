# Physics estimates

perfboard checks a few things KiCad does not: power loops (M5-T14), return paths (M5-T16), tracks too thin
(M5-T17). Each is an **estimate**: a number worked out from the board's geometry by a simple rule, tested on boards
with hand-worked answers. None is a field solver or a measurement. This page says, for each, what is estimated,
how, from what, and what it does not see. Every answer that shows a number says it is an estimate. Three ways to
ask: `perfboard-engine hello` (each estimate's block), `Analyze` over gRPC (M5-T18, below) and the MCP tool
`check_physics` (M5-T19, which sends one `Analyze`; its answer: `docs/design/mcp-tools.md`, "The physics answer").
None of them runs after an edit by itself yet: that, and its 50 ms, come after the launch (BACKLOG B808).

## How an answer says it is an estimate (M5-T18, `Analyze`)
Over gRPC, `Analyze` (`LOOP_AREA`, `RETURN_PATH`, `TOO_THIN`) gives one `AnalysisReport` per estimate. What each
section below says it estimates, its own choices and what it does not see travel as fields of that report, never only
as prose: `estimate` (one line), `heuristics` (one choice a line), `cant_know` (one a line), `limits_brief` (M5-T19:
the most that matters of `cant_know` in one plain sentence, at most about 220 bytes, for a short answer) and
`sources` (page and quote), from `src/perfboard/analysis/EstimateWords.cpp`, which keeps the short form of this page:
change both together. Those words hold no BACKLOG row number (M5-T19: a user and their AI read them); the rows that
wait are named on this page only. The three `limits_brief` sentences, as the engine sends them:
- power loops: "it reads where the parts stand, pad centre to pad centre, not the routed tracks, vias or planes; it
  gives a length, not an inductance, and finds regulators by their pin names only";
- return path: "it guesses which nets are fast from their names and knows no edge rates, and a gap matters only for
  fast edges; a plane two layers away is named, not judged; copper drawn as shapes is not read";
- too thin: "the current is the one you gave, never known from the board; a pour beside the track, parallel tracks,
  vias and the heat around the track are not counted, and a short neck heats less than the fit says". Each finding keeps its own `why`, and a return-path finding its `likely_fast`
guess. `fills_stale` says when the pours' fills are an older placement's (a refill gives a fresh answer). The return
path lists the findings on nets a name calls fast first; the others are counted and summed in one line unless the
caller asks for them (`list_slow_findings`, or by naming the nets in an `items` scope: then they are listed in full).
The fast guess reads net and class names only, so a fast net with a plain name is among those counted (a caller can't
mark a net as fast yet: B806). Naming a plane net (GND) keeps every finding over that plane, but lists only the likely
fast ones and counts the others, so the answer does not flood. The power loops' sources are the parts' datasheets
quoted below (exit check 20). The scopes (a region, parts and nets named) only
pick findings; each analysis always runs on the whole board. The rules: the proto's `AnalyzeRequest` and the M5
plan's "M5-T18 notes".

## Power loops (M5-T14)

Code: `src/perfboard/analysis/PowerLoops.hpp`. Shown by `perfboard-engine hello` (`power_loops`) and `Analyze`
(`LOOP_AREA`), checked by `scripts/power-loops.sh`. Known-answer board: `tests/boards/power-loops` (every sum in its README).

### Why it matters
A switching regulator chops its input current on and off hundreds of thousands of times a second. That chopped
current flows round a small loop: the input capacitor, the chip's high-side switch, the switch node, the low-side
switch, the chip's power ground, back to the capacitor. The faster the edges, the more this loop radiates and the
more its own inductance rings on the switch node. Every regulator datasheet we read says the same: put the input
capacitor as close as possible between the input pin and the ground pin (quotes below). A decoupling capacitor's
loop (capacitor, IC supply pin, IC ground pin) matters for the same reason, at the chip's own edge rates.

### What is measured
- **A loop:** capacitor + pad → IC pin, IC ground pin → capacitor − pad.
- **Its length:** the two connections, capacitor + to the IC pin plus the IC ground pin to capacitor −, each a
  straight line from pad centre to pad centre, rounded to the nanometre. In mm, from those whole nanometres. It is the
  least copper the two tracks must cover. It grows as the capacitor moves away from the pins, and a capacitor turned
  round (its + pad to the ground side) gets longer by itself.
- **Its area (rough):** half the length × the capacitor's pad gap, in mm². This is the area if the two connections
  ran side by side one pad gap apart **with no plane under them**. On a board with a ground plane under the loop
  the real area is smaller (about the length × the height to the plane). The model has the stackup since M5-T15,
  but the area over a plane is not written yet (BACKLOG B637). So the area is printed, tested on known answers and the property test, and **not used** for
  any decision: D5 uses the length.
- **The switch node:** the straight line from the chip's switch pin to the inductor's pad on that net, in mm (the
  nearest pair if there are several pads). Its routed length (the net's tracks) is given by the too-thin check's
  switch nodes (M5-T17, below).
- **Totals:** the board's hot-loop total is the sum of its closed hot loops' lengths (the number decision D5 reads);
  the switch-node total and the decoupling total likewise.

### How a hot loop is found (a heuristic: pin names and refdes letters)
1. **A switch node:** a part with at least 3 pads and a pin named SW, LX or PH (a number may follow: SW1, SW2)
   whose net also holds a pad of an inductor (refdes L and a number, 2 pads). Each such net of the chip is one
   switch node. A pin named SW with no inductor on its net (a load switch) is not one. **What kind of converter**
   decides whether its hot loop is measured (M5-T14's review: the input capacitor's loop is the hot loop of a buck
   only):
   - **a controller:** the chip has a gate-drive pin, named HO, LO, HG, LG, DRVH, DRVL, UGATE, LGATE, HDRV, LDRV,
     TG or BG (a number may follow). Its switches, and so its hot loop, are outside it. **Named, not measured.**
   - **a boost:** the inductor's other end is on the net of one of the chip's input pins (step 2's names). Its hot
     loop runs switch, rectifier, output capacitor, ground: on the output side. **Named, not measured.**
   - **an inverting converter:** the inductor's other end is on the net of one of the chip's ground pins (step 3's
     names). Its hot loop also runs through the output side. **Named, not measured.**
   - **a buck-boost** (the BQ25672 form): the inductor's other end is on another switch node of the same chip.
     Each side is measured as a buck.
   - **a buck:** anything else (the inductor's other end is the output). Measured.

   A converter that is not measured still has its switch node measured, and its answer says what it is and why
   no loop is given (B269), so a far output capacitor is never scored as a good loop.
2. **Its input pin:** of the chip's power input pins, named PVIN, PVDD or PMID, and **SYS on a buck-boost**, else
   (a chip with none of these) of its pins named VIN, the one nearest the switch pin in the chip's own frame (a
   number may follow each name). A power input pin is preferred, as PGND is preferred over GND: on a chip with
   both, VIN usually feeds the control circuit, PVIN the switches. Why SYS: a 4-switch buck-boost (BQ25672) has
   two hot loops, the buck side's through the PMID capacitor and the boost side's through the SYS capacitor (its
   datasheet's Figure 11-1 and layout items 1 and 2, below). On a plain buck, SYS is an output, so it is left out.
3. **Its ground pin:** of the chip's pins named PGND or PVSS (a number may follow), else GND or VSS, the one
   nearest the switch pin in the chip's own frame. AGND and SGND (the quiet grounds) are not power grounds.
4. **Its capacitor:** of the capacitors (refdes C and a number, 2 pads) between the input pin's net and the ground
   pin's net, the one with the **shortest whole loop now** (not the one whose + pad is nearest the pin); ties to the
   lower refdes in natural order (C9 before C10). Any value counts (bulk capacitors too, unlike the decoupling
   pairs).

Pin names are read with KiCad's markup taken out (`V_{IN}` is VIN, `P_{GND}` is PGND) and with case ignored. The
rule reads **pin names, not net roles**: One-Air-Max's U6 has its VIN on a net called `Net-(U6-EN)`, which no
name rule calls power. The pins come from names and the chip's own frame, so moving parts never changes them;
only the capacitor (the shortest now) and the lengths depend on where parts stand. Every hot loop carries its
reason (which pins, which nets, how many capacitors could close it), so a person or the AI can check it.

**Decoupling loops** are the pairs `FindDecoupling` already gives (D1-T9: refdes C, power to ground, below 10 µF,
its IC's supply pin nearest on the board as opened, the IC's ground pin nearest that in the IC's frame), measured
by the same length rule.

### Choices where the plan left one open
- **The shortest capacitor, not the one nearest the input pin.** The plan said "the capacitor closest to a pin
  named VIN". We take the capacitor whose whole loop (both connections) is shortest: a capacitor whose + pad is near
  VIN but whose − pad points away is not the better one. A power engineer reads the loop, not one end of it.
- **Which input and ground pin:** the nearest of its kind to the switch pin, in the chip's own frame. For a dual
  converter this picks each converter's own pins (nPM1300's SW2 gets PVSS2, not PVSS1); for a buck-boost, SW1 gets
  PMID and SW2 gets SYS.
- **Two grounds (One-Air-Max's GND and PGND):** a loop closes only through a capacitor on the chip's own ground
  pin's net. U2 (TPS62902) has its GND pin on `GND`; U5 and U6 on `PGND`. A capacitor to the other ground does not
  count, even if a plane joins them somewhere (BACKLOG B640).
- **Area:** half the length × pad gap (above), labelled as the no-plane figure (`area_no_plane_mm2`), until the
  stackup (B637).
- **Distances** are model::RoundedDistance: exact, in integers, the same on every machine (no `std::hypot`, whose
  last bit differs between libraries). The property test's 5 mm step is rounded in integers too.

### What it does not see
- **Tracks, vias and planes.** It is pad centre to pad centre, straight. A routed track that wanders, a via in the
  loop, or a return through a plane on another layer changes the real loop; none of that is read. A loop that is
  short here can still be routed badly. (The switch node's routed length is in the too-thin check, M5-T17.)
- **Inductance and frequency.** No nH, no dB, no current, no edge rate. Length is a proxy that grows with the
  loop's inductance; it is not the inductance.
- **More than one capacitor.** The loop takes the single shortest capacitor. Parallel capacitors, their values
  and the larger bulk loop are not weighed (B640).
- **Regulators of other shapes.** A boost, an inverting converter and a controller with gate-drive pins are found
  and named, but their hot loop (through the output side, or through external switches) is not measured (B269).
  SEPIC, Ćuk, flyback (a transformer, not an L), and pins named otherwise (L1/L2, PHASE, VOUT as the boost side, a
  controller's gate pins under other names) are not found at all, and a chip whose switch pin is not on an inductor
  says nothing. A capacitor on a rail shared by several regulators can be chosen by more than one of them (B639).
- **Only one side of a chip.** A chip with an input and ground pair on each side of its switch pin (some 2-row
  packages) gets one input pin and one ground pin, the nearest; a capacitor sitting right on the other pair is
  measured to the far pins and reads long (B642).
- **An exposed pad as the power ground.** A chip whose power ground is only its exposed pad, named EP, PAD or a bare
  number, has no ground pin by name: its loop can't be closed and says so (B642).
- **A module with the inductor inside.** A power module (the inductor in the package) has no inductor on the board,
  so no switch node is found and nothing is said about it (B642).
- **The property test is guaranteed by geometry.** Moving a capacitor straight away from its pins (from the middle
  of its two IC pins to the middle of its two pads) can't shorten the sum of the two distances: that sum is convex
  along a line and doesn't fall at the start. So the test checks that the code does what the rule says, not that
  the rule tracks real noise. Only measurements on real boards could show that, and we have none.

### The real boards, checked against datasheets (M5 exit check 20)
Read on 2026-11-19 from the datasheets' own text (TI PDFs fetched from ti.com).

| Board, part | Datasheet, page | What it says (quote) | Our loop |
|---|---|---|---|
| One-Air-Max U2, TPS62902 | TI SLVSFM1A (March 2021, revised November 2023), §8.5.1 Layout Guidelines, p. 41 | "The input capacitor should be placed as close as possible between the VIN and GND pin of TPS62902." | VIN (pin 6) and GND (pin 4) with the shortest capacitor between `+5V` and `GND`: agrees |
| One-Air-Max U6, TPS62903QRYTRQ1 | TI SLVSG65A, TPS62903-Q1 (May 2022, revised March 2023), §9.6.1 Layout Guidelines, p. 43 (the order code ends Q1: the automotive version's datasheet) | "The input capacitor must be placed as close as possible between the VIN and GND pin of TPS62903-Q1." | VIN (pin 6, on `Net-(U6-EN)`) and GND (pin 4, `PGND`): agrees |
| One-Air-Max U5, BQ25672 | TI SLUSEB9B (December 2020, revised July 2023), §11.1 Layout Guidelines, p. 133, Figure 11-1 "Buck-Boost Converter High Frequency Current Path" | "1. Place the SYS output capacitors as close to SYS and GND as possible. Place a 0.1 µF small size (such as 0402 or 0201) capacitor closer than the other 10 µF capacitors." "2. Place the PMID input capacitors as close to PMID and GND as possible." "5. Place the inductor input terminal to SW1 and the inductor output terminal to SW2 as close as possible." | two loops, PMID–GND (SW1 side) and SYS–GND (SW2 side), and both switch nodes: agrees |
| Jetson U7, U69, TPS564247 | TI SLUSEN2 (April 2022), §10.1 Layout Guidelines, p. 20 | "The input capacitor and output capacitor should be placed as close to the device as possible to minimize trace impedance." "Keep the SW trace as physically short and wide as practical to minimize radiated emissions." | VIN (pin 1) and GND (pin 3): agrees (the datasheet names "the device", not pins) |
| cm5 U702, AP3441 | not read (the datasheet could not be fetched) | — | **heuristic**: VIN (pin 3), PGND (pin 4), LX (pin 6) by pin names (B638) |
| RoyalBlue U2, nPM1300 | not read (could not be fetched) | — | **heuristic**: PVDD (pin 4), PVSS2 (pin 6), SW2 (pin 5); SW1 is unconnected, so one loop (B638) |
| Jetson U8, U11, U12, U13, U65, U75, SiC431 | not read (could not be fetched) | — | **heuristic**: V_{IN} (pin 2), P_{GND} (pin 4), SW (pins 5 to 9) (B638) |

The plan's sources for the hot loop in general (ADI's *Layout for Power Designs #1*, 2018; TI AN-1149 and AN-1229)
were read for the playbook (SK-T9); the datasheets above are the parts' own word.

### Decision D5 (written before it ran, M5 plan)
The loop number goes on to M5-T19 and T20 only if (1) the property test has 0 exceptions on the core and extended
boards, and (2) the engineer's One-Air-Max hot-loop total is at or below every saved `sk-t10c` run. The numbers are
in the M5 plan's "M5-T14 notes". The bar was chosen after a rough look at those runs, so it says nothing about which
arm is better.

## Return paths (M5-T16)

Code: `src/perfboard/analysis/ReturnPath.hpp` (with `PlaneFills.hpp`, `ReturnPathVias.hpp`). Shown by
`perfboard-engine hello` (`return_path`, each list worst first) and `Analyze` (`RETURN_PATH`, the likely fast first),
checked by `scripts/return-path.sh`. Known-answer board: `tests/boards/return-path` (every
case and its expected finding in its README); the unit tests build the same board by hand.

### Why it matters
A fast signal's current goes out on the track and comes back in the plane next to it, right under the track: at
high frequency the return takes the path of least inductance, which is the one that keeps the loop smallest. A
gap in that plane (a slot, a split between two nets, the plane's edge) forces the return current round it, and a
layer change moves the track to another plane, which the return current can only reach through a via or a
capacitor. Each makes the loop bigger: more emission, more crosstalk, a step in impedance. TI says it plainly:
"High-speed signals should be routed over a solid GND reference plane and not across a plane split or a void in the
reference plane unless absolutely necessary." "Routing across a plane split or a void in the reference plane
forces return high-frequency current to flow around the split or void." (SPRAAR7J, §2.4, p. 6.)

### What is checked
- **Which nets:** the nets `NetRoles` calls `signal`. Ground and power nets are the planes; `unknown` nets (a pour
  on a net no name explains, B137) are listed by name, not checked; tracks with no net are skipped.
- **Plane fills:** the fills of zones on ground or power nets (teardrops left out), as KiCad stores them. A layer
  with any such fill is a **plane layer**.
- **The reference of a track** on layer L: its neighbours in the stack (one up, one down) that are plane layers,
  nearest first by `LayerDistance`. A plane two layers away is shielded by the layer between. No plane layer next to
  it: "no plane", counted, not checked. The height h is the distance to the nearest reference.
- **A gap:** each straight piece of a signal track (a segment, or a straight piece of an arc's polyline) is cut where
  it crosses a plane fill's edge on its references; a part whose middle lies in no plane fill there has no plane
  under it. Parts that meet where exactly two pieces of the net meet are joined into one **stretch**.
- **Its reach:** from the middle of the stretch's longest part, along the plane's edge where the track leaves the
  plane (so a slot crossed at a slant is measured along the slot), each way to the first plane fill, or "none"
  (no fill before the fills' box ends). With no plane at either end: at right angles to the track.
- **The band:** the return current spreads under the track. Johnson and Graham give its density as
  I/(πh) · 1/(1 + (x/h)²) at a distance x to the side; integrated, the share within ±x is (2/π)·arctan(x/h), so
  **90 % flows within ±6.31 h** (tan(0.45 π) = 6.3138). We did not read the book: the formula is the plan's, the
  page not checked, and the 90 % is our choice (**heuristic**).
- **Kinds and when each is reported:**
  - `split`: two of its ends lie over two different nets of one plane layer. Always: the return can't go round in
    the plane, only through a capacitor or another layer. A split between GND and PGND (or AGND), tied together at one point
    only, is reported too, and rightly: the return has to go round to the tie point, which is the loop the split
    was made to keep apart. (Ends over two nets of two layers, an inner track between
    two planes, are judged by the reach instead.)
  - `void`: plane both ways along the edge (a hole). Reported if the way round, the shorter reach, is longer than the
    band **and** longer than the crossing (this second clause is our own choice: **heuristic**, B783). A slot crossed across is (its way round is half its length, its crossing
    its width); a via's clearance hole is not (its way round is about its radius, under its crossing). A row of vias
    whose holes merge is a slot: TI SCAA082A p. 16, "Because of wrong via placement, especially with bus signals,
    slots in the ground plane can arise."
  - `off-plane`: the plane is open on one side (its edge). If the track leaves the plane and ends off it, reported
    when the part off the plane is longer than the band; else reported when the plane on the closed side is
    farther than the band; open both ways: always.
- **A layer change:** a via of a signal net whose tracks end at it on two or more layers. For each two neighbouring
  layers it joins, each layer's references at the via are its plane-layer neighbours with a plane fill within *d*
  (the nearest fill gives the net). If the two layers share a reference (a plane between them), the return passes
  round the via's own hole: fine. Else a return is needed within *d*, centre to centre: for two planes of **one net**,
  a via of that net on both plane layers (a stitching via) or a plated through pad of that net (a through-hole pin,
  or a via made a footprint, as tinytapeout's stitching vias are); for **two nets**, a capacitor (refdes C, 2 pads) between
  them with a pad that near. None: a finding, with the nearest such via or capacitor on the board.
- ***d* = 5.08 mm (200 mils):** TI SPRAAR7J §2.4, p. 8: "If unable to maintain the same GND reference, via-stitch both
  GND planes together to ensure continuous grounding and uniform impedance. Place these stitching vias symmetrically
  within 200 mils (center-to-center, closer is better) of the signal transition vias." For a capacitor the source
  gives no number: "place stitching capacitors across the split to provide a return path for the high-frequency
  current ... placed as close as possible to the plane crossing" (p. 7); we use the same 5.08 mm (**heuristic**).
- **Order:** worst first: no way round (or no return on the board) first, then the longest way round (the farthest
  return).

### What it does not see
- **A plane two layers away.** Only the neighbour layer is taken as a track's reference. Where a ground or power
  plane on a farther layer lies under a whole `void` or `off-plane` stretch, the finding names it (`far_plane`:
  layer, net, height) and says "the return may run there; whether it can get there (a via or a capacitor near each
  end) is not judged". A part of the stretch in the far plane's clearance hole round a via of the track's own net
  (the via's radius plus 0.5 mm, **heuristic**) still counts as under it. Such a finding may be harmless: One-Air-Max's REGN (In2's PGND under it) and vme-wren's two
  worst (In3's GND under them) are of this kind. The planted slot carries it too (In2's GND under it), and rightly
  stays a finding: at the slot's edges the return has to change planes. Judging that change is a later rule.
- **Which signals are fast.** The board doesn't say. A slow signal (an enable, a thermistor) over a gap does no
  harm; the finding is real geometry all the same. Each finding carries a "likely fast" flag from the net's name or
  class (CLK, USB, D+, ETH, SPI, SDIO, ...): a **heuristic**, and many fast nets have plain names.
- **Frequency, edge rate, impedance.** No dB, no nH. The band uses the height only.
- **Differential pairs:** each track of a pair is judged alone, as a single-ended track over its plane; the pair's
  own coupling is not weighed.
- **Other return paths:** the plane pair's own capacitance (a power plane right next to a ground plane), a capacitor
  farther than *d*, and the track's own layer
  (a coplanar ground pour beside it). Whether a capacitor near a via really joins the two planes (through its own
  vias) is not checked.
- **A hole crossed lengthwise:** a long cut-out along the track (way round shorter than the crossing) is quiet by
  the void rule, though the return runs beside it all the way; a hole about as wide as it is long too.
- **Junctions:** a stretch is joined through a bend where two pieces meet, not at a T or where three meet (it is
  then judged in parts).
- **Stale fills.** After a placement edit the fills are the old placement's until a refill: the answer says so
  (`fills_stale`), as the copper does. Copper drawn as shapes is not in the copper (B647).
- It is an estimate from geometry, not a field solver.

### The sources
| Source | Page | What we take from it (quote) |
|---|---|---|
| TI, *High-Speed Interface Layout Guidelines*, SPRAAR7J (November 2018, revised February 2023) | §2.4, p. 6 | "Routing across a plane split or a void in the reference plane forces return high-frequency current to flow around the split or void." |
| the same | §2.4, p. 7 | "If routing over a plane-split is completely unavoidable, place stitching capacitors across the split to provide a return path for the high-frequency current. ... These capacitors should be 1 µF or lower and placed as close as possible to the plane crossing." |
| the same | §2.4, p. 8 | "Place these stitching vias symmetrically within 200 mils (center-to-center, closer is better) of the signal transition vias." (*d*) |
| TI, *High-Speed Layout Guidelines*, SCAA082A (November 2006, revised August 2017) | §1.6, p. 9 | "If this return path, mostly the ground plane, has a slot, the return current has to take another way and this results in a loop area" |
| the same | §2.5, p. 15 to 16 | "A good way to realize this is to add some ground vias around the signal via." "Because of wrong via placement, especially with bus signals, slots in the ground plane can arise." |
| Johnson and Graham, *High-Speed Digital Design* (1993), the ground-plane chapter | not checked (book not read): so the density formula counts as **heuristic** until a page is read | the return-current density under a track over a plane; the 90 % band built on it is ours (heuristic) |

The TI PDFs were read on 2026-11-20 (fetched from ti.com, text taken out page by page). What the check finds on the
corpus boards, its times, and an engineer's reading of the worst findings: the M5 plan, "M5-T16 notes".

## Tracks too thin (M5-T17)

Code: `src/perfboard/analysis/TooThin.hpp` (with `OwnCopper.hpp`). Shown by `perfboard-engine hello --currents FILE`
(`too_thin`, worst first) and `Analyze` (`TOO_THIN`, with `currents`), checked by `scripts/too-thin.sh`. Known-answer board: `tests/boards/too-thin` (every case and its answer
worked by hand in its README); the unit tests build the same board by hand.

### Why it matters
A track carries its current as heat: the narrower it is, the hotter it runs. A track that is too thin for its
current can lift, open, or cook the parts beside it, and the voltage it drops shows up as noise on a power rail.
BQ25672's own layout list says of its switch node: "make the trace wide enough to carry the inductor current"
(SLUSEB9B, §11.1 item 5, p. 133). Nothing in the router knows a net's current (B240), so this check says when a
track is too thin; it fixes nothing (no tool tells the router a width yet: M7-T16's net classes and M7-T18's
current rule are not built, B240).

### What is checked
- **Which nets:** only those the caller names, each with a current (mA) and the temperature rise it allows (°C),
  **both with their sources** (kind, title, locator; the calculator refuses one without). Nothing else knows a net's
  current, so there is no default current and no default rise. In `hello` the list comes from a JSON file
  (`HelloTooThin.hpp`); `Analyze` carries the same list (`AnalyzeRequest.currents`, M5-T18), for that call only.
- **Each layer the net has tracks on** (segments, and arcs with their width and their length along the circle): its
  **narrowest** track against the width the current needs at that rise.
- **The width needed:** `calc::CalculateTrackWidth`, the function the MCP tool `calc_track_width` runs (SK-T6), so
  the two answers are the same to the nm. Brooks and Adam's fit of IPC-2152's charts, outer layers: ΔT = 215.3 × I² ×
  W^-1.15 × Th^-1.0 (I in A, W and Th in mil; Eq. 3-2, p. 11), solved for W and rounded up to the next nm. Inner
  layers: the calculator's 2 oz fit (Table 3-1, p. 15); any other inner weight is refused, so it reads **not
  checked** (B225). The answer carries the calculator's sources and warnings for each fit it used: the outer fit's
  (with its 1 oz note) first, then the inner fit's (with its fitting note), each once.
- **The copper thickness:** the stackup's for that layer, with its source "the board's own stackup", or "KiCad's
  default stackup, assumed: <why>" when the board has none of its own. An outer layer is the stackup's first or last.
- **Answers:** `too thin` (narrower than needed and not on its own net's copper, below: every such track of that net
  and layer is listed with its place and length, so a short neck reads apart from a long thin run, and the rise the
  fit gives the narrowest of them at that current, the calculator again with the width given); `covered by its own
  copper: not judged` (below); `wide enough`; `not checked` with the calculator's refusal (code, message, hint).
  Order: too thin first, worst first (the narrowest's share of the needed width), then covered, then wide enough,
  then not checked. Tracks of no length are counted and never the narrowest.
- **The rise is a figure of the fit, not a temperature.** It is what Brooks and Adam's fit for a long track gives at
  that width and current. The answer says "by the fit for a long track it would rise about X °C", and when X is more
  than 3 times the allowed rise (our own line, **heuristic**) it adds "far outside what the fit was made from: read
  it as far too thin by the fit, not as a temperature". Where the source's data stops is not checked yet (B233).
- **A thin track on its own copper is not judged (heuristic, our own; `OwnCopper.hpp`).** A pin's escape that runs
  inside its own pad and its net's own pour carries little of the current by itself, and a long-track rise for it
  means nothing. So each track narrower than needed has its centre line sampled (both ends, then every 0.1 mm, at
  least its middle; 0.1 mm is about the smallest gap a fab etches between two copper areas, so a stretch off its own
  copper wider than that can't fall between two samples). A sample is covered if it lies inside the copper box of a
  pad of the same net on that layer (KiCad's pad shapes as `kicad::ReadRouting` reads them: exact at 90° steps, a
  little larger at odd angles) or inside a fill polygon of the same net on that layer (even-odd). If every thin track
  of a net on a layer is covered: `covered by its own copper: not judged`, counted apart from the too thin ones, with
  the widths and lengths shown and no rise. Else `too thin`, listing only the tracks not covered (the covered ones
  counted). **Not** softened by "the net has a pour somewhere on this layer": a track beside its pour, not on it, is
  still judged. Fills made for another placement (stale) are not used for this, and the answer says so; `hello` reads
  the pads only when currents are given.
- **Named, never skipped in silence:** nets with tracks and no current given (counted; `hello` names the first 20),
  given names with no net on the board, given nets with no tracks, a name given twice (its first current counts),
  and tracks on no net (counted).
- **Our own choices (heuristic, said in the answer):** a pour (a zone's fill, not a teardrop) of the net on the same
  layer is said, "it carries current too: where it runs beside the track the track alone is not the limit": such a
  finding may be harmless. Copper outside 0.5 to 3 oz (1.35 mil an ounce, the calculator's convention), the weights
  Brooks and Adam fitted (Table 3-1, p. 15, as B233 records it), is said, not refused.
- **The switch node's routed length:** for each switch node `PowerLoops` finds, the sum of its net's tracks on every
  layer, how many tracks and vias, the narrowest width, and the layers where the net has a pour, beside PowerLoops'
  straight line. **Tracks only:** the net's pours (One-Air-Max's SW1 and SW2 each have three), the vias' barrels and
  the pads are left out.

### What it does not see
- **The current.** Given by the caller, never known from the board. For One-Air-Max the 3.3 A is the chip's input
  current ceiling used as a stand-in (B795). A switched or pulsed current heats by its RMS
  value, not its average: the given number should be that (the calculator's own warning says so).
- **Inner layers** heat differently (no air on either side): only 2 oz has a sourced fit; other weights read not
  checked (B225).
- **The real copper weight.** The stackup's number as drawn; a fab's plating on outer layers (often thicker than
  the base foil) is not known.
- **Copper in parallel.** A pour on the layer is said; a second track in parallel, or a pour on another layer joined
  by vias, is not seen: the net may carry its current in more copper than its narrowest track.
- **A short neck is not a long track.** The fit is for a long track; a short neck into a pad heats less (Brooks and
  Adam, Table 5-1, p. 31: their 1 oz, 200 mil track at 15 A rose 94.7 °C at 6" long and 81.5 °C at 2"). The answer
  gives the length of the thin tracks, not a verdict on necks.
- **Vias and pads.** Their current is not checked (B224).
- **The fit's range.** The ranges of width, current and rise Brooks and Adam's charts cover have no source yet (B233);
  only the copper weight's is said.
- **The heat around the track.** The rise is above the board around the track; the ambient temperature is not known,
  and a switch node lies between the charger and the inductor, which heat that copper too.
- **A thin track's own copper** is judged by its centre line only (every 0.1 mm), not by its edges; a gap under
  0.1 mm can fall between two samples.
- **A board on FR4.** IPC-2152's data came from polyimide boards; on FR4 a track may run hotter (the calculator's
  warning, p. 30 to 31).
- It is an estimate from the copper's widths and the given currents, not a thermal simulation.

### The sources
| Source | Page | What we take from it (quote) |
|---|---|---|
| Brooks and Adam, *Trace Currents and Temperatures Revisited* (2015) | §3, Eq. 3-2, p. 11 | the outer fit, ΔT = 215.3 × I² × W^-1.15 × Th^-1.0 (through `calc::CalculateTrackWidth`; quotes and checks in `docs/design/calculators.md`) |
| the same | §3, Table 3-1, p. 15 | the inner 2 oz fit (constant 300, Th^-1.52); the weights fitted, 0.5 to 3 oz (B233) |
| the same | §5, Table 5-1, p. 31 | a shorter track runs cooler: 94.7 °C at 6", 81.5 °C at 2" (1 oz, 200 mil, 15 A) |
| TI, BQ25672 datasheet, SLUSEB9B (December 2020, revised July 2023) | §1 Features, p. 1 | "input current dynamic power management (IINDPM) up to 3.3 A"; "3-A charging current with 10-mA resolution" |
| the same | §9.2.2.1 Inductor Selection, p. 128 | "Because the converter might be either operated in the buck mode or the boost mode, so the inductor current is equal to either the charging current or the input current." (Our reading for One-Air-Max's SW1 and SW2, in `tests/boards/too-thin/one-air-max-currents.json`: 3.3 A: the chip's input current ceiling, used as a stand-in. In buck mode the inductor carries the charge current plus the system load, which can be more (B795). The board's own settings are not known.) |
| the same | §11.1 Layout Guidelines, item 5, p. 133 | "Minimize the copper area of this trace to lower electrical and magnetic field radiation but make the trace wide enough to carry the inductor current." |

The BQ25672 quotes were read on 2026-11-20 from the text M5-T14's fetch of ti.com's PDF took out page by page
(2026-11-19); the PDF fetched again on 2026-11-20 is the same revision, SLUSEB9B, 143 pages (sha256 `77cb16c3…`). The datasheet gives no temperature rise for its traces: the 20 °C used for One-Air-Max is our
choice (exit check 23's figure), source kind `user`, and says so. What the check finds on the corpus boards and on
One-Air-Max: the M5 plan, "M5-T17 notes".
