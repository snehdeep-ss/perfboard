# From product to board: how engineers do it, for perfboard's stage skills

Written 2026-11-01 for BACKLOG B175 (the user's answers, all ⭐: one skill per design stage, each filling a
template the next stage reads, every number from a tool or a datasheet line with its page). This note is the
base the skills are built on. The skills and templates go in the harness (a separate program); the calculators
are tools both the harness and our MCP adapter call; the layout playbook also ships with the adapter.

How to read it: **sourced** rules name their document and section. Rules marked *(practice)* are common
engineering practice with no single source; a skill may use them, but must say so. Nothing here was taken from
memory alone where a vendor document says it.

## 1. The user's questions, answered

| Question | Answer |
|---|---|
| Is a block diagram always made before the schematic? | **Yes.** Requirements first, then the architecture: block diagram, power tree, interface list, power budget; then parts; then the schematic. In formal industries it is a gate: "No schematic generation before architecture and pin/interface allocations are approved" ([R1] stage 2). Startups make it lighter but don't skip it *(practice)*. |
| Is the radio always placed a set way? | **Yes, very strictly.** A module's maker publishes how to place it, and the radio's certification and range depend on following it: antenna past or at the board edge, no copper on any layer under the antenna, ground plane as drawn, metal kept away ([S1], [S2]). |
| Group the schematic into blocks, place each block, then fit the blocks? | **Yes.** It is called floor planning or board zoning: decide where each kind of circuit goes before any track, keep like functions together, and keep noisy and quiet circuits apart ([S3] §2.3). Inside a block, the support parts sit around their chip, decoupling at the pins ([S1], [S4], [S5]). |
| Who decides the board size and the edges? | Usually the enclosure (the mechanical design), not the parts ([R1] stage 6: "Import enclosure/connector/mechanical keep-outs. Place connectors and module first"). With no enclosure, parts the user plugs in, presses or must see go at an edge *(practice)*. |
| Should numbers be calculated with tools? | **Yes.** Engineers use the standard's method or the vendor's tool and quote datasheet values with their test conditions. Several old rules of thumb are known to be rough: IPC-2152 replaced IPC-2221's track-width charts, which came from 1950s tests ([S7]). |

## 2. The stages, and what each skill's template holds

The user's PDF report [R1] (section 7) lists 14 stages with actions, outputs and a gate each. Our seven skills
cover them as below. Each template field is either a **fact with a source**, a **number from a tool run**, or a
**decision with its reasons**; the gate says what must be true before the next stage starts.

| # | Skill (template) | From [R1] | Template holds | Gate before the next stage |
|---|---|---|---|---|
| 1 | **Discovery → product spec** | stage 0 | what it does; who uses it and how; where it lives (temperature range, water, dust, drops, vibration); power source and battery life target; size and enclosure; interfaces to the outside; certifications (radio, safety); cost and volume; service life; **unknowns listed, never filled with defaults** | the critical environment, power, connector, interface and standards inputs are known ([R1] stage 0: "Ask for missing critical inputs; do not fill them with defaults") |
| 2 | **Architecture → block diagram, power tree, interfaces** | 1, 2 | blocks and their links; power tree (each rail: source, regulator, loads); power budget per rail (tool); interface list (each connector: signals, levels, protection); grounding plan; where radio, power and quiet analogue live | approved before any schematic ([R1] stage 2) |
| 3 | **Parts → trade-off table and decision log** | 3 | per part: the needs it meets, 2–4 candidates scored on ratings, package and footprint, temperature grade, lifecycle, second source, stock, price; the choice and why; the risks | no silent substitution of a part, footprint or lifecycle status ([R1] stage 3) |
| 4 | **Schematic → design calculations and review** | 4 | each block from the maker's reference circuit; each calculation (tool run ID); every unused pin's handling; review checklist | netlist equals the design intent; every unused pin decided ([R1] stage 4) |
| 5 | **Layout → placement playbook** | 5, 6, 7 | floor plan (zones), blocks and their places, radio and antenna, power stages, clocks, connectors and edges, board size; then routing order | connector orientation, mounting and thermal limits approved ([R1] stage 6) |
| 6 | **Checks and manufacturing review** | 8, 9, 10 | DRC with no rule switched off; the named factory's limits; test points; the release files read back and compared | the named factory's limits, not generic rules ([R1] stage 9) |
| 7 | **Bring-up plan** | 11, 12 | power-up order, rail checks, current limits, what to measure first, expected numbers with their source | results tied to the exact board, firmware and setup ([R1] stage 12) |

The harness already has stages and gates; these templates give each stage real content.

## 3. Layout rules (the layout skill's core), with sources

### 3.1 Floor plan first (zoning)
- Define where each kind of circuit goes on the blank board **before drawing any track**; place like functions
  together, not mixed ([S3] §2.3, p. 12).
- Fast logic and microcontrollers near the power supply, slower parts farther away, analogue parts farther
  still ([S3] §2.3).
- Oscillators away from analogue circuits, slow signals and connectors; no cable folding over the oscillator or
  microcontroller after assembly ([S3] §2.3).
- Order: enclosure and keep-outs, then connectors and modules, then zones for power conversion, quiet analogue
  and fast signals, then each block's support parts "with physical loop goals" ([R1] stage 6).

### 3.2 Blocks
- A block is a chip and the parts that serve it: its decoupling capacitors, its crystal and load capacitors, its
  regulator's inductor and capacitors, a connector's ESD and filter parts. Schematic sheets often already draw
  these blocks *(practice)*; the wiring confirms them (perfboard's decoupling pairs, D1-T9, already find chip and
  capacitor pairs).
- Place inside each block first, at the distances its maker gives (below); then place the blocks per the floor
  plan *(practice; the order in [R1] stage 6)*.

### 3.3 Radio modules and antennas
- **ESP32 modules** ([S1], "Positioning a Module on a Base Board"): the module's PCB antenna goes **outside the
  base board**, its feed point close to the board edge. If it can't stick out, keep the feed point as close to
  the edge as possible and cut the base board away beside and below the antenna. Don't put the module in the
  middle of the board. Inside the product's housing, "a clearance of at least 15 mm is recommended in all
  directions" around the antenna (the guide doesn't say from which point it is measured).
- **u-blox modules** ([S2], NINA and NORA integration manuals; NINA-B4's own manual, read in SK-T9, says an **edge**:
  `docs/research/calc-sources/README.md`): a **corner** works best, an edge is possible with
  somewhat less range; the antenna keep-out applies **on all layers**; the ground plane at least a quarter
  wavelength of the lowest frequency, larger is better (NINA-B4: ground at least 10 mm on both sides of the
  module). Read via a mirror of the manuals; confirm each number on u-blox's own copy before a skill uses it.
- **Chip radio with its own antenna** ([S1], RF layout): 50 Ω RF track over a solid ground layer, the matching
  parts close to the chip pin, bends at 135° or arcs, an extra matching circuit close to the antenna, checked by
  simulation and test.
- The rule for any module: **its maker's keep-out drawing wins**; take the numbers from that module's own
  document, never from another module's *(practice; both [S1] and [S2] give per-module drawings)*.

### 3.4 Switching regulators ([S4], National/TI AN-1149, "Layout Guidelines for Switching Power Supplies")
- Input ceramic capacitor as close to the regulator's VIN pin as possible.
- Inductor, output capacitors and output diode as close to each other as possible.
- Arrange the parts so the switching current loops of both switch states turn the same way.
- Feedback track away from the inductor and noisy power tracks, ideally on the other side with a ground plane
  between; compensation parts close to the IC and not next to the inductor.
- Grounds of the IC, input and output capacitors and diode joined close together straight to a ground plane.
- The "hot loop" (the loop carrying the fast-switching current, through the input capacitor and the switches) is
  the main source of noise; keep its area small. ADI's note on hot loops [S8] covers it per topology; its exact
  wording is still to be read (the page timed out).
- AN-1149's numbers ("15 mils per ampere", "one via per 200 mA") are 1999 rules of thumb: the skill must use the
  track and via calculator instead (§4).

### 3.5 Crystals ([S5], ST AN2867 Rev 10 §5.1, p. 26; [S1] "Crystal")
- Crystal as close as possible to the microcontroller, short tracks; a ground guard ring around the crystal
  connections; high-frequency tracks routed away from it; a local ground plane under the oscillator tied to the
  nearest microcontroller ground ([S5] §5.1).
- No vias on the clock tracks; no fast digital tracks under the crystal; magnetic parts (inductors) kept away
  ([S1] "Crystal").
- The two guides differ on distance: ST says as close as possible to the microcontroller ([S5]); the ESP32 guide
  says "The crystal should be placed far from the clock pin to avoid interference on the chip. The gap should be
  at least 2.7 mm" ([S1] "Crystal"). So the chip's own guide wins over a general one, and a skill must read the
  chip's guide, not apply one rule to all chips.

### 3.6 Decoupling
- The ESP32 guide: 10 µF where power enters the chip, 0.1 µF or 1 µF beside it; decoupling at every power pin;
  the ground via next to the capacitor's ground pad for a short return path ([S1] "Power Supply").
- A capacitor far from its pin does little at high frequency *(practice)*; our engine
  already scores capacitor-to-pin distance (D1-T9).

### 3.7 Connectors, edges, board size, heat
- With an enclosure: its openings decide where connectors, buttons, LEDs and antennas go ([R1] stage 6).
- Without one: connectors, buttons, switches, status LEDs, antennas and sensors that need air or light at an
  edge, facing out *(practice)*. Our engine already keeps placed connectors at the edge (D1-T6).
- Cables to other boards are where most radiation leaves; the return path through the connector must have low
  impedance ([S3] §2.5).
- **Board size:** no standard number. We measure it: the parts' courtyard area divided by the board area on
  finished boards (our test boards, then the open-board corpus B170), per layer count. Until measured, the skill
  says "estimate, not measured".
- Heat: a surface-mount power IC can use the board's copper as its heatsink, per its datasheet ([S4]).

## 4. Numbers that need a tool (decision 4: the first calculators)

| Calculator | Method and source | Checked against |
|---|---|---|
| **Track width and via current** | IPC-2152 (2009), which replaced IPC-2221's charts ([S7]). The standard is paid; its charts are a conservative baseline for isolated tracks. Needs a licensed copy or a published, cited fit of its charts. | worked examples from the standard or a vendor calculator that cites it |
| **Crystal load capacitors** | CL = (CL1 × CL2)/(CL1 + CL2) + Cs, where Cs is the pins' plus the board's stray capacitance ([S5] §3.3, p. 13; the equation is a picture in the PDF). Worked example there: CL = 15 pF, Cs = 5 pF gives CL1 = CL2 = 20 pF. | that example; the crystal's datasheet CL |
| **Battery life** | average current from a current profile (each state's current × its share of time), against the cell's capacity **at the stated test load and temperature**, less self-discharge per year (both from the cell's datasheet). A coin cell under pulse loads gives less: TI's tests of CR2032 cells at 15 mA and 30 mA peaks found some makers' cells gave about half their rated capacity ([S6]). | a vendor example (Nordic or TI) |
| **Power budget per rail** | each load's current from its datasheet (the line and page), summed per rail with each regulator's efficiency or drop | the datasheets' own numbers |
| **Regulator heat** | linear: (Vin − Vout) × I; switcher: Pout × (1/efficiency − 1); temperature rise = power × the package's thermal resistance from its datasheet | the datasheet's example |

Every calculator returns its inputs, the formula's source and its result, so a critic can check each number.

## 5. Open points
- Read and quote ADI's hot-loop article [S8] (timed out) and TI SWRA349 [S6] itself before the battery
  calculator uses its numbers.
- IPC-2152's charts need a licensed copy or a cited published fit: the user's call (a cost).
- u-blox numbers were read on mirrors; confirm on u-blox's own pages. (SK-T9: NINA-B4's own manual read, and it says an
  edge, not a corner; ADI's hot-loop article refuses a script, but the user pasted its text, so it is read;
  `docs/research/calc-sources/README.md`.)
- Board size: measure the fill factor on our boards first.
- The plan for building the skills and calculators comes next, for the user's approval.

## Sources
- [R1] The user's PDF: "AI PCB Engineering Harness: Industry Research and Architecture Report", section 7
  (stages 0–13, pages 10–12).
- [S1] Espressif, ESP32 Hardware Design Guidelines, "PCB Layout Design" (sections: Positioning a Module on a
  Base Board; Crystal; Power Supply; RF Layout):
  https://docs.espressif.com/projects/esp-hardware-design-guidelines/en/latest/esp32/pcb-layout-design.html, and
  "Schematic Checklist" (power supply: 3.3 V, at least 500 mA, 10 µF at the power entrance):
  https://docs.espressif.com/projects/esp-hardware-design-guidelines/en/latest/esp32/schematic-checklist.html
- [S2] u-blox system integration manuals (NINA-B3, NINA-B4, NORA-B1), antenna placement sections, read via
  manualshive.com mirrors; confirm on u-blox.com.
- [S3] Texas Instruments, SZZA009, "PCB Design Guidelines for Reduced EMI", November 1999, §2.3 Board Zoning
  (p. 12), §2.5 Cables and Connectors (p. 14): https://www.ti.com/lit/an/szza009/szza009.pdf
- [S4] National Semiconductor (now TI, SNVA021), AN-1149, "Layout Guidelines for Switching Power Supplies",
  Clinton Jensen, October 1999 (read from bitsavers.mirrorservice.org).
- [S5] STMicroelectronics, AN2867 "Oscillator design guide for STM8S, STM8A and STM32 microcontrollers",
  Rev 10, August 2015, §3.3 (p. 13) and §5.1 (p. 26) (read from a Raltron copy); the current revision is on st.com.
- [S6] Texas Instruments, SWRA349, "Coin cells and peak current draw" (Mathias Jensen), as summarised by a search;
  to be read in full: https://www.ti.com/lit/pdf/swra349
- [S7] IPC-2152, "Standard for Determining Current-Carrying Capacity in Printed Board Design" (2009); trade
  press on its release: https://pcdandf.com/pcdesign/index.php/2009-archive-articles/5305-the-new-ipc-2152
- [S8] Analog Devices, "Layout for Power Designs #1: Hot Loops":
  https://www.analog.com/en/resources/technical-articles/layout-for-power-designs-1-hot-loops.html (not yet read)
