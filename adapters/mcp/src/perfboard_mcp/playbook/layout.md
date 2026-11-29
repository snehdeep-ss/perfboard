# Layout playbook

How to lay out a board with the perfboard tools (SK-T9). Plain Markdown, for any model. Each rule has four parts:
the rule; why; the check (a perfboard tool, or "none yet"); and its source (document, section, page), or
"(practice)" when it comes from practice, not a document; "(practice, measured by perfboard)" when it comes from
perfboard's own runs. Words in quotation marks are the source's; a Why without them is our own reasoning. A chip's or
module's own guide wins over a general rule: read it, and follow its drawings and numbers.

## order: The order of work

Route the board as the user placed it first (step 5), and check it. Place parts with the search (step 4) only when
the user asks (a task that asks for placement counts as asking); steps 3 and 4 are for then. The search is
experimental. Before it commits, KiCad's clearance, short and hole-clearance checks judge the parts it moved: a try
with a new finding is not committed (it takes the next best clean try, or refuses: "not legal: copper", the parts
named). Pours, the old tracks and the other DRC types are not judged then. On a board packed tighter than our rule
allows (roughly: no two parts' courtyards may meet) it may refuse, or spread parts wider than a designer would. A
refusal names each part's rule and the other part, and says how many of the parts it moves already broke the rule
before the job; then a longer search is not likely to help: keep the board as placed, or try moving fewer parts
(it may still be refused).
Always check what it gives.

1. `open_board`, then `show_regions` (the sheets and groups: often the blocks) and `show_decoupling` (which
   capacitor serves which chip pin). If `metrics` shows the board has tracks, ask the user before any move: the next
   `route_board` with `auto` then starts from empty, hand-routed tracks included.
2. Size what can change the copper or the placement, only what this board needs, every input with its source:
   `calc_regulator_heat`, `calc_track_width`, `calc_crystal_caps`, `calc_average_current`, `calc_power_budget`,
   `calc_battery_life`. No datasheet? Say so; never invent an input or a source.
3. Decide the floor plan (section floor-plan). With `move_parts`, place by hand what the search can't judge: radio
   modules first (section radio); parts that line up or sit at an edge (section lining-up); then each chip's crystal
   and its capacitors (section crystals), each regulator's hot loop (section switching-regulators), its large
   capacitors (section decoupling), and a connector's ESD parts.
4. `place_parts` with all of them in `fixed`. The search knows wires, paired decoupling capacitors and legal places,
   not your zones, hot loops or crystals. To hold a zone, move its main chip there and list it in `fixed`; add
   `movable` with the block's other parts to keep other blocks still, and look: only wires pull them to the chip. Its
   answer lists what it kept; `picture` with `marks` `decoupling` shows the pairs. Then search again from its result
   (section routing).
5. `route_board`, then `check_drc`. Fix what it finds, and place or route again (section routing). Once the route is
   complete and clean, stop moving parts unless a rule in this playbook asks for it, such as a decoupling distance or a
   hot loop. Sections tracks and heat say what to check in the copper.
6. `check_physics` after the route, before you call the board done: estimates of hot loops, switch nodes, return
   paths, and tracks too thin for currents from a datasheet or the user (never a guess). Pass on what it can't know.
7. Tell the user which rules no tool could do or check (section routing).

## floor-plan: Floor plan first

- **Rule:** Decide where each kind of circuit goes before any track: like functions together, not mixed.
  - **Why:** noisy and quiet circuits stay apart, and tracks stay short.
  - **Check:** `show_regions`, `picture`
  - **Source:** TI SZZA009, §2.3 Board Zoning, p. 12
- **Rule:** Fast logic and the microcontroller near the power supply; slower parts farther away; analogue parts
  farther still. (A 1999 note for microcontroller boards.)
  - **Why:** "the high-speed logic has less chance to pollute other signal traces".
  - **Check:** `picture`
  - **Source:** TI SZZA009, §2.3 Board Zoning, p. 12
- **Rule:** The power entry, the regulator and the microcontroller close together, with a gridded or solid ground
  joining the three.
  - **Why:** the note's "single-point ground": the three share one quiet reference.
  - **Check:** `picture`
  - **Source:** TI SZZA009, §2.3 Board Zoning, p. 12
- **Rule:** A switching regulator is itself a noise source, so this qualifies the rule above: a first-stage switcher
  near the power entry, a point-of-load one near its load; in both, its inductor and switch node away from the crystal,
  analogue circuits and the antenna. Beside a microcontroller, put the crystal on the far side.
  - **Why:** its fast currents radiate; the crystal and the radio are the parts they upset most.
  - **Check:** `picture`
  - **Source:** (practice)
- **Rule:** Keep oscillators away from analogue circuits, slow signals and connectors; no cable that folds over
  the oscillator or the microcontroller after assembly.
  - **Why:** such cables "can pick up noise and carry it elsewhere".
  - **Check:** none yet
  - **Source:** TI SZZA009, §2.3 Board Zoning, p. 12
- **Rule:** Think in blocks: a chip with its decoupling capacitors, crystal and regulator parts; a connector with its
  ESD and filter parts. The search pulls only paired decoupling capacitors to a chip; place the rest of a block by
  hand.
  - **Why:** a block's parts work only close to their chip; the sheets and groups often already draw the blocks.
  - **Check:** `show_regions`, `show_decoupling`
  - **Source:** (practice)
- **Rule:** Board size: there is no measured number yet. Say an estimate is an estimate.
  - **Why:** we found no standard that gives one, and perfboard has not yet measured the fill factor (the parts'
    courtyard area over the board's area) on finished boards.
  - **Check:** none yet
  - **Source:** perfboard, docs/research/product-to-board.md, §3.7

## lining-up: Parts that must line up or sit at an edge

- **Rule:** Fix the parts that must line up (knobs, LEDs, connectors on a front panel) first, by hand on their
  grid, then search again around them: `place_parts` with them in `fixed`.
  - **Why:** the search knows wires, not the panel. One head-to-head run did this on multichannel: 16 pots in four
    columns 22 mm apart, fixed, then a search (1,636 mm of estimated wire, 2,178 mm of track, 73 vias, no DRC error),
    as good as or better than every run without the search on every number.
  - **Check:** `place_parts` with `fixed` (its answer lists what it kept); `list_parts`
  - **Source:** perfboard, docs/research/head-to-head-d1.md, section "What it shows", point 4
- **Rule:** Before a search, see what it would keep by itself (connectors, holes, test points, keepouts' owners, and
  anything locked): `picture` with `marks` `fixed`. That mark doesn't show the parts you list in `place_parts`' `fixed`.
  A dashed outline is a guess: move the part with `move_parts`, or name it in `movable` together with every other part
  the search may move (a `movable` list moves only its parts; patterns work). A solid outline is firm: naming it does
  nothing.
  - **Why:** the guesses come from library names and from what a keep-out overlaps, so check them.
  - **Check:** `picture` with `marks` `fixed`
  - **Source:** perfboard, proto/perfboard/engine/v2/perfboard_engine.proto, section "mark_fixed_parts"
- **Rule:** Connectors, buttons, switches, status LEDs, and sensors that need air or light go at an edge, facing
  out; with an enclosure, its openings decide where.
  - **Why:** the user reaches them, and the case has holes only there.
  - **Check:** `picture`
  - **Source:** (practice)
- **Rule:** A connector's ESD diodes and filter parts close to it, where the power or signal comes in.
  - **Why:** they stop a surge or noise before it reaches the board. The source says "Place them close to the power
    input"; for signal connectors this is our practice.
  - **Check:** `picture`
  - **Source:** Espressif, ESP32 Hardware Design Guidelines, PCB Layout Design, section "Power Supply"; (practice)
- **Rule:** Give each cable to another board a low-impedance return path through its connector.
  - **Why:** "the radiation due to cables interconnecting the PCB" is the problem at the system level; the key
    is that "the conducted path for the return has a very low RF impedance".
  - **Check:** none yet
  - **Source:** TI SZZA009, §2.5 Cables and Connectors, p. 14

## decoupling: Decoupling

- **Rule:** A decoupling capacitor at each power pin, close to it, with the values from the chip's datasheet.
  Example, ESP32: 10 µF before the power trace enters the chip, with 0.1 µF or 1 µF in parallel if wanted, and
  "appropriate decoupling capacitors at the rest of the power pins".
  - **Why:** a capacitor far from its pin does little at high frequency.
  - **Check:** `show_decoupling`; `picture` with `marks` `decoupling`
  - **Source:** Espressif, ESP32 Hardware Design Guidelines, PCB Layout Design, section "Power Supply"; (practice)
- **Rule:** The search doesn't pull a capacitor of 10 µF or more to a pin: `show_decoupling` lists it as bulk, with no
  pair. It lists others as unpaired too, when no chip has pins on both its nets (an op-amp on ±15 V with no ground
  pin, say). Place all of these by hand (a 10 µF at a chip's power entry, a regulator's large input capacitor) and
  list them in `place_parts`' `fixed`.
  - **Why:** otherwise the search may leave them anywhere.
  - **Check:** `show_decoupling`; `place_parts` with `fixed`
  - **Source:** perfboard, docs/design/ai-views.md, section "Decoupling view"
- **Rule:** A ground via next to the capacitor's ground pad.
  - **Why:** "to ensure a short return path".
  - **Check:** none yet
  - **Source:** Espressif, ESP32 Hardware Design Guidelines, PCB Layout Design, section "Power Supply"

## crystals: Crystals

- **Rule:** Mount the crystal as close as possible to the microcontroller, with short tracks and a guard ring to
  ground around them. But read the chip's own guide first: the ESP32's asks for at least 2.7 mm from the clock pin.
  - **Why:** long tracks "behave as antennas"; the guard ring keeps out noise that "can affect oscillation
    stability". The two guides differ, so the chip's own wins.
  - **Check:** `list_parts` (the crystal's place); `picture`
  - **Source:** ST AN2867 Rev 25, §7.1, p. 45; Espressif, ESP32 Hardware Design Guidelines, PCB Layout Design,
    section "Crystal"
- **Rule:** The two load capacitors on the two sides of the crystal; parts in series with its tracks close to the
  chip.
  - **Why:** "to make sure the ground pad of the capacitor is close to that of the crystal".
  - **Check:** `list_parts`; `picture`
  - **Source:** Espressif, ESP32 Hardware Design Guidelines, PCB Layout Design, section "Crystal"
- **Rule:** High-frequency tracks away from the oscillator; no track under the crystal; no vias on the clock
  tracks; no inductors nearby.
  - **Why:** they couple noise into the oscillator.
  - **Check:** `picture` with `highlight_nets`
  - **Source:** ST AN2867 Rev 25, §7.1, p. 45; Espressif, ESP32 Hardware Design Guidelines, PCB Layout Design,
    section "Crystal"
- **Rule:** The ground under the oscillator: the guides differ again. ST (for its own chips) asks for a dedicated
  plane "distinct from the application PCB ground plane", tied to the nearest microcontroller ground, and says of a
  metal crystal package "do not connect it to the oscillator ground". Espressif asks for "a complete GND plane for the
  RF, crystal, and chip". Follow the chip's guide. If it is silent: one solid plane under the oscillator, nothing else
  routed there. Never cut the main plane where other signals cross it.
  - **Why:** ST's plane "prevents interferences between the oscillator components and other application components";
    a slot in the main plane forces return currents around it, a common cause of EMC failures.
  - **Check:** none yet
  - **Source:** ST AN2867 Rev 25, §7.1, p. 45; Espressif, ESP32 Hardware Design Guidelines, PCB Layout Design,
    section "Crystal"; (practice)
- **Rule:** Size the two load capacitors from the crystal's CL and the stray capacitance.
  - **Why:** the crystal runs at its frequency only with the load it was adjusted for.
  - **Check:** `calc_crystal_caps`
  - **Source:** ST AN2867 Rev 25, §3.3, p. 12–13

## switching-regulators: Switching regulators

- **Rule:** The hot loop first: the loop where the current is fully switched. Keep it as small as possible, with a
  solid ground plane on the next layer. On a buck it is the ceramic input capacitor and the two switches: inside the
  chip, or outside it as FETs or a catch diode. Put them side by side on the chip's layer, with no via inside the loop.
  Switches inside: the capacitor right at the VIN pin, its ground end next to the PGND pin, at least two vias to the
  plane. A catch diode: "very close to the IC", directly to its SW and GND pins. External FETs: the capacitor across
  the FET pair, not at the controller's VIN pin (our reading).
  - **Why:** "The most important source of EMI in switch mode regulators is the loop where the current is switched";
    its field "is proportional to the current switched and the area covered". The datasheet: "The most important
    consideration is the close coupling of the GND connections of the input capacitor and the PGND pin."
  - **Check:** `check_physics` with `checks` `power_loops` (an estimate); `picture` (a large input capacitor has no
    decoupling pair: section decoupling)
  - **Source:** ADI Layout for Power Designs #1: Hot Loops (2018), text on Figures 1–3 (figures not seen); TI
    LM26420 (SNVS579L), §10.1, p. 32; TI AN-1229 (SNVA054C), §4, p. 6–8
- **Rule:** Close the hot loop with the shortest, flattest ceramic capacitor, larger ones in parallel right behind it,
  and "the smallest copper spacing your design rules allow". But a board's rules aren't a safety distance: never below
  the clearance its voltage needs, and no ground plane or joined ground across an isolation gap.
  - **Why:** "There is nothing wrong with using several blocking or decoupling capacitors for the hot loop in
    parallel", and a flatter part makes a smaller loop. The limits are our practice.
  - **Check:** `picture`
  - **Source:** ADI Layout for Power Designs #1: Hot Loops (2018), last paragraph; (practice)
- **Rule:** Other regulator types: find the hot loop as the difference between the current loops of the two switch
  states, and read the regulator's own layout section. A boost is "a buck circuit operating backwards": "the current
  into the output capacitor is pulsed", so its loop is the low-side switch, the diode or top switch, and the output
  capacitor. A 4-switch buck-boost is a buck then a boost, with both hot loops. A flyback has "two main hot loops".
  SEPIC: the switch, coupling capacitor, diode and output capacitor. Inverting with two inductors: the switch, coupling
  capacitor and diode; with one: the input capacitor, switch, diode and output capacitor. The parts named for boost,
  SEPIC and inverting are our reading, by that method.
  - **Why:** "it is the AC paths that are considered critical, whereas the DC paths are not", in any topology.
  - **Check:** `picture`
  - **Source:** ADI Layout for Power Designs #1: Hot Loops (2018), text on Figures 4–10 (figures not seen); TI
    AN-1229 (SNVA054C), §3, p. 5, and §4, p. 6–7
- **Rule:** With the hot loop placed, the inductor and output capacitors close to each other. The grounds "of the IC,
  input capacitors, output capacitors, and output diode (if applicable)" joined close together, directly to a ground
  plane. Keep the switch node small: "the area of the copper around the switching node to be reduced, not increased".
  - **Why:** it reduces "the EMI radiated by the power traces due to the high switching currents".
  - **Check:** `check_physics` with `checks` `power_loops`; `check_physics` with `checks` `too_thin` (its routed
    length); `picture`
  - **Source:** TI AN-1149 (SNVA021C), §5 Traces and Ground Plane, p. 2; TI AN-1229 (SNVA054C), §5, p. 9
- **Rule:** Arrange the parts so that the current loops of both switch states curl in the same direction.
  - **Why:** "This prevents magnetic field reversal ... and reduces radiated EMI."
  - **Check:** none yet
  - **Source:** TI AN-1149 (SNVA021C), §5 Traces and Ground Plane, p. 2

## tracks: Power tracks, return paths, feedback and vias

- **Rule:** Power tracks short and direct, and wide, but weigh that: "making the traces wide increases radiated noise".
  `calc_track_width` gives a floor for heat, not for voltage drop or EMI. No tool sets a track's width: `check_physics`
  with the net's current (from a datasheet or the user) finds a routed track narrower than that floor; tell the user.
  - **Why:** AN-1149's "15 mils (0.381mm) per Ampere" is a rule of thumb; the calculator cites a fit of data.
  - **Check:** `calc_track_width`; `check_physics` with `checks` `too_thin` (only the nets you give a current)
  - **Source:** TI LM26420 (SNVS579L), §10.1, p. 32; TI AN-1149 (SNVA021C), §5, p. 2; Brooks and Adam, Trace Currents
    and Temperatures Revisited (2015), Eq. 3-2, p. 11
- **Rule:** Via current has no calculator yet: "one standard via per 200 mA" is the only rule we have, a rule of thumb.
  - **Why:** no method with a worked example was found; a via too few overheats unseen.
  - **Check:** none yet
  - **Source:** TI AN-1149 (SNVA021C), §5, p. 2
- **Rule:** The feedback track short, and far from the inductor and noisy power tracks, ideally on the other side with
  a ground plane between; compensation parts close to the IC, not next to the inductor.
  - **Why:** "The FB pin is a high impedance node"; "keeping it away from inductor EMI ... is the more critical".
  - **Check:** `picture` with `highlight_nets`
  - **Source:** TI AN-1149 (SNVA021C), §2 Feedback and §4 Compensation, p. 2; TI LM26420 (SNVS579L), §10.1, p. 32
- **Rule:** A fast signal runs over an unbroken plane on the next layer: not across a split, a hole or the plane's
  edge. Where it changes layer between two planes, put a return via (two planes of one net) or a stitching capacitor
  (two nets) near its via; the source asks for vias within 200 mils (5.08 mm). A slow net (I2C, an enable) seldom
  needs this.
  - **Why:** "Routing across a plane split or a void in the reference plane forces return high-frequency current to
    flow around the split or void" (TI SPRAAR7J, §2.4, p. 6, as perfboard's physics page records it).
  - **Check:** `check_physics` with `checks` `return_path` (an estimate: which nets are fast is a guess from names)
  - **Source:** perfboard, docs/design/physics-estimates.md, section "Return paths (M5-T16)"

## radio: Radio modules and antennas

- **Rule:** A module's own keep-out drawing and numbers win; never take them from another module's document.
  - **Why:** each module's antenna differs, and its maker measured its own.
  - **Check:** none yet
  - **Source:** (practice)
- **Rule:** Place the radio module first, and list it in `place_parts`' `fixed`. A keep-out drawn on the board shows in
  `show_regions` and stays where it is when the module moves, and no tool moves it: leave the module on it, or ask the
  user to redraw it. A keep-out inside the footprint moves with the module, but `show_regions` doesn't list it and the
  search can't see it: keep parts out by hand; `check_drc` finds a breach. If `show_regions` lists none, say you can't
  tell which it is, or whether one exists.
  - **Why:** an antenna with no working keep-out detunes, and nothing else reports it.
  - **Check:** `show_regions`; `check_drc`
  - **Source:** (practice)
- **Rule:** An ESP32 module's PCB antenna goes outside the base board, its feed point near the edge; if it can't, cut
  the base board away beside and below the antenna. Not in the center of the board with the clearance hollowed out
  around it. Keep 15 mm clear around it in the housing.
  - **Why:** "to minimize the impact of the base board material on the PCB antenna".
  - **Check:** `picture`
  - **Source:** Espressif, ESP32 Hardware Design Guidelines, PCB Layout Design, section "General Principles of PCB
    Layout for Modules"
- **Rule:** A u-blox NINA-B4x6 (its antenna on the module): at the edge of the board, antenna facing out; ground at
  least 10 mm on both sides; the antenna keep-out on all layers; nothing tall within 10 mm of the antenna; 10 mm from
  the antenna to the casing; never inside a metal enclosure.
  - **Why:** "it is important to place the module on the edge of the main PCB with the antenna facing outwards".
  - **Check:** `picture`
  - **Source:** u-blox NINA-B4 system integration manual (UBX-19052230 R13), §2.6.2.1, p. 26–27
- **Rule:** An antenna you add to the board, such as a patch (not one on the module): its ground plane at least a
  quarter wavelength of the lowest frequency radiated (3.125 cm at 2.4 GHz), and two antennas at least that far apart.
  External antennas "do not impose any physical restrictions" on the board.
  - **Why:** the ground plane "effectively becomes part of the antenna".
  - **Check:** none yet
  - **Source:** u-blox NINA-B4 system integration manual (UBX-19052230 R13), §2.6.1, p. 22
- **Rule:** A chip radio's RF track: 50 Ω, one width, no branch, as short as possible, on the outer layer with no
  vias, over a complete ground plane, bends at 135° or arcs; matching parts close to the pin. A PCB antenna: an extra
  matching circuit as close to it as possible, validated "through both simulation and real-world testing".
  - **Why:** a match "reduces reflections to the minimum"; "dense ground vias around" the track shield it.
  - **Check:** none yet (impedance has no calculator yet)
  - **Source:** Espressif, ESP32 Hardware Design Guidelines, PCB Layout Design, section "RF Layout on Four-layer
    PCB" and section "Typical Layout Problems and Solutions"
- **Rule:** The antenna away from crystals and fast clocks; no fast signals close to the RF track; USB and UART
  lines as far from the antenna as possible.
  - **Why:** they interfere with the radio.
  - **Check:** `picture` with `highlight_nets`
  - **Source:** Espressif, ESP32 Hardware Design Guidelines, PCB Layout Design, section "RF Layout on Four-layer
    PCB"
- Left out: other u-blox modules' numbers (NINA-B3, NORA-B1, read only on mirror sites). Use the module's own
  manual.

## routing: Room, routing and checks

- **Rule:** Search more than once. A first search from a heap (parts still off the board) can stop far from its best:
  run `place_parts` again from its result, with the same lists and `gap_mm` (each search stands alone), plus any part
  you have placed by hand since. Compare its answer's wire and decoupling; if they aren't better, `undo` with `steps` 1.
  - **Why:** on multichannel, the first route after one search had 95 to 136 vias, after two or more 75 to 86, and each
    second search cut the wire by 29 to 44 %, though gap, seeds or hand moves changed too. On One-Air-Max a second
    search gained 0.7 % and made decoupling worse, and was undone.
  - **Check:** `place_parts`; `route_board`
  - **Source:** (practice, measured by perfboard)
- **Rule:** When a route is complete and clean, stop moving parts unless a rule in this playbook asks for it (a
  decoupling distance, a hot loop). Worse means unrouted connections or DRC errors; more vias alone is not. If a move a
  rule asks for makes it worse, shift a neighbour and route again. If a tidying move makes it worse, `undo` with `steps`
  2 (the move and its route): the routing comes back too.
  - **Why:** our reasoning: each route takes time, and a few vias either way is noise. On multichannel (routed by
    Freerouting, before the in-house router became the default), moving 1 to 5 parts gave 79, 79, then 91 with 1
    unrouted, then 80 vias; and 77, then 80 with 13 unrouted, then 77, then 74.
  - **Check:** `route_board`; `check_drc`; `undo` with `steps`
  - **Source:** (practice, measured by perfboard)
- **Rule:** If routing leaves connections unrouted, try room between parts: `place_parts` again with the same `fixed`
  and `movable` lists, and `gap_mm` 1. Compare the routed count, whether it stays legal, and decoupling. It is a trade,
  and one try says little. 1 mm is room for One-Air-Max's 0.8 mm via: another board's rules give another number.
  - **Why:** on One-Air-Max routed by Freerouting (before the in-house router became the default), no gap to 1 mm,
    unrouted by seed went from 11 / 20 / 5 to 2 / 8 / 15 (the median, 8, one better than the engineer's own
    placement), but estimated wire rose from 2,404 to 3,366 mm, vias from 178 to 243, decoupling distance from
    3.98 to 6.33 mm, legal search seeds fell from 6–7 of 8 to 3–6, and one route took over 2,000 s, past
    `route_board`'s 1,800 s limit. 0.5 mm routed worse than none. On the whole multichannel board seed 1 routed
    one fewer and seed 2 wasn't legal with the gap: a hard gap can make a crowded job illegal.
  - **Check:** `place_parts` with `gap_mm`; `route_board`; `show_decoupling`
  - **Source:** (practice, measured by perfboard)
- **Rule:** After placing a board that was routed, route it again from empty. Hand-routed tracks go too, so ask the
  user first.
  - **Why:** a placement moves parts, not copper: the old tracks then short and crowd the moved pads.
  - **Check:** `route_board` with `existing_tracks` `auto` (it starts empty when parts moved)
  - **Source:** (practice, measured by perfboard)
- **Rule:** A legal placement is not a clean board: check DRC after routing.
  - **Why:** "legal" covers courtyards, the gap, the outline, areas, keepouts and edge rules, not every DRC rule.
  - **Check:** `check_drc`
  - **Source:** (practice, measured by perfboard)
- **Rule:** Many rules here need copper no tool can draw yet: a guard ring, ground vias at a pad, thermal vias, an
  oscillator's plane, a 50 Ω track, feedback on the other side, a clearance for a high voltage. `route_board` takes no
  per-net instruction. Say which of these are not done; never claim them.
  - **Why:** a clean DRC doesn't show them, so the user can only learn it from you.
  - **Check:** none yet
  - **Source:** (practice)

## heat: Heat

- **Rule:** A surface-mount power IC can use the board's copper as its heatsink, as its datasheet shows: most heat
  leaves through the copper layer on its own side. Cite the θJA for your copper: `calc_regulator_heat` takes it as
  given and doesn't check the copper.
  - **Why:** datasheets give θJA against copper area "for a very specific set of conditions".
  - **Check:** `calc_regulator_heat`
  - **Source:** TI AN-1149 (SNVA021C), §6 Heat Sinking, p. 2; TI SNVA951, §5, p. 8
- **Rule:** Heat copper goes on ground or a part's tab, not the switch node. If a buck diode's tab forces it there, tell
  the user: a tab is usually the switch node.
  - **Why:** at the switch node "very little heat can come out this way"; "Overestimating the amount of the copper
    plane for device cooling is a common mistake, and can lead to excessive EMI".
  - **Check:** none yet
  - **Source:** TI AN-1229 (SNVA054C), §6.3, p. 12
- **Rule:** Thermal vias under the chip's thermal pad, in the datasheet's pattern; if it gives none, a 0.3–0.33 mm barrel
  at a 1–1.2 mm pitch. Some advise close to, but never under, a part's tab or pins.
  - **Why:** "the most effective place for the thermal vias is under the DAP" (the pad under the chip), but "Too large a
    hole can cause 'solder wicking' problems".
  - **Check:** none yet
  - **Source:** TI SNVA951, §5, p. 9; TI AN-1229 (SNVA054C), §6.3, p. 12
- **Rule:** Keep heat sources apart, and heat-sensitive parts away from them. A regulator and its inductor still sit
  together for the switch node's sake, so that is a trade.
  - **Why:** "Avoid crowding together heat producing sources"; "a compromise must be found".
  - **Check:** `picture`
  - **Source:** TI SNVA951, §6, Table 6-1, p. 13; (practice)
