# Designing a Great PCB, Broken Into Small Tasks

**Goal:** list every small task that goes into designing a complex, production-quality circuit board. For each one: what it is, what's involved, how well AI does it **today**, and what tool would help it.

**AI ratings:** 🟢 does well · 🟡 does it with help · 🔴 struggles, so a tool should do the work and the AI should only guide it.

---

## Stage 1: Understand and plan

### 1. Understand the requirements
Before anything else, someone has to turn a vague idea into clear facts: what the product does, how it's powered, how long the battery should last, how big it can be, where it will be used (outdoors, in a car, near water), how many will be made, the target cost per board, and which certifications it needs (FCC, CE, BIS). Good engineers ask the questions the customer didn't think of, like "will the probe touch wet soil, so does it need protection from static shocks?". Missing one requirement here can make the whole board wrong later. **AI today: 🟢** It's great at asking smart questions and writing a clear spec. **Help needed:** a requirements checklist per product type, so nothing is forgotten.

### 2. Plan the system (block diagram)
The product is split into blocks: power input and charging, the voltage regulators, the main processor, the radio, sensors, connectors, protection and debug. The engineer decides how the blocks connect and which signals flow between them, for example the processor talks to the radio over a 4-wire bus. This is the "architecture" that everything else follows. **AI today: 🟢** It's good at this for common product types, because these patterns appear everywhere in its training. **Help needed:** a library of proven reference designs to start from.

### 3. Work out the power budget
Add up how much current every part uses in each mode (sleeping, measuring, sending by radio), then work out battery life, which regulators are needed, how much heat they make, and whether the supply can handle peak bursts like a radio transmit. The result is a "power tree" showing which supply feeds what. Mistakes here mean the battery dies early or the board resets when the radio switches on. **AI today: 🟡** It understands the method but makes arithmetic slips and uses wrong numbers from memory. **Help needed:** a calculator tool fed with real numbers taken from the datasheets.

### 4. Choose the components
Every part has to be picked: the exact processor, regulator, connector, even each capacitor. A good choice meets the electrical needs, is **in stock**, isn't being discontinued, costs the right amount, ideally has a second source, and is supported by the assembly factory. One complex board can have 100–500 parts. **AI today: 🟡** It knows the popular parts but suggests discontinued or made-up ones, and can't see live stock. **Help needed:** a live parts database (stock, price, lifecycle) plus parametric search that the AI queries instead of guessing.

### 5. Read the datasheets
Each important part comes with a long PDF datasheet listing its pins, limits, the circuit the manufacturer recommends, and layout advice ("put this capacitor within 2 mm of pin 7"). The engineer pulls out the facts that matter and follows them. Many board failures come from missing one line in a datasheet. **AI today: 🟡** It's good at reading text, but makes mistakes in complex tables and diagrams, and sometimes invents details. **Help needed:** a datasheet tool that extracts facts into structured data with page references, plus a second check for anything critical.

### 6. Create and check symbols and footprints
Every part needs a **symbol** (how it looks in the circuit diagram) and a **footprint** (the exact copper pads it's soldered onto). The footprint must match the real part to a fraction of a millimetre, with pin 1 in the right place. A wrong footprint means the part physically doesn't fit, and the board must be remade. **AI today: 🔴** It can't reliably build a footprint from a PDF drawing. **Help needed:** a verified library of trusted parts, a tool that reads the manufacturer's drawing, and automatic checks that compare pads, pin count and pin 1 against the drawing.

---

## Stage 2: Design the circuit (schematic)

### 7. Design each circuit block
For each block, the engineer designs the actual circuit: which resistors, capacitors and protection parts go around each chip, and with which values. Examples: a voltage divider that sets the regulator's output, filter capacitors that keep the supply clean, pull-up resistors for a data bus. Most of it follows the manufacturer's recommended circuit, adjusted for this product. **AI today: 🟢 for common circuits, 🔴 for unusual ones.** **Help needed:** a library of **verified circuit blocks** (tested building blocks with adjustable values) so the AI combines proven pieces instead of inventing new ones.

### 8. Calculate and simulate
Some parts of a circuit need maths or simulation to be sure they work: will this filter remove noise at the right frequency, is this power supply stable, will it still work when parts are at the edge of their tolerance or it's hot? Engineers use a circuit simulator (SPICE) for this. **AI today: 🟡** It knows the formulas but can't run a simulation in its head. **Help needed:** a simulator the AI can run and read the results of, and tolerance checks done automatically.

### 9. Draw the schematic
All the blocks are drawn into one clean circuit diagram with every connection, sensible names for the wires ("USB_D+", "3V3"), and pages organised by block. It must be readable by a human, because it's the main document people review and fix later. **AI today: 🟡** Writing connections as text works well, but it leaves pins unconnected or wired wrong, and can't lay out a tidy drawing. **Help needed:** generate connections as structured data, run automatic connection checks, and have a tool lay out the drawing neatly.

### 10. Review the schematic
Before layout, the circuit is checked: are all power pins connected, do voltage levels match between chips, are pull-ups present, is there protection on connectors, are values correct per the datasheets? Basic rule checks catch wiring mistakes, but most real errors are "legal but wrong" and need someone to compare against datasheets. **AI today: 🟢** This is one of AI's strongest areas, as long as it has the datasheets. **Help needed:** a checklist-driven review that cites the datasheet for each finding, plus the standard electrical rule check.

### 11. Plan for testing and power-up
Good boards are designed to be tested: test points on every power supply and key signal, a programming/debug connector, status LEDs, and sometimes jumpers to isolate sections during first power-up. This turns "it doesn't work" into "rail 3 is missing" in minutes. **AI today: 🟢** It follows these rules well. **Help needed:** rules for where test points must go, and an automatic first power-up checklist made from the design.

---

## Stage 3: Prepare for layout

### 12. Fit the mechanical constraints
The board has to fit a real enclosure: exact outline, mounting holes, where connectors poke out, height limits for tall parts, keep-out areas near screws or antennas. This usually comes from a 3D CAD model of the case. **AI today: 🟡** It understands the constraints when given numbers, but can't read a 3D model by itself. **Help needed:** a tool that reads the enclosure file and turns it into the outline, holes and keep-out areas automatically.

### 13. Choose the layer stack and the factory
Decide how many copper layers (2, 4, 6…), how thick the board and copper are, and which factory makes it. Each factory has limits (smallest track, smallest hole) and standard stack options. For fast signals the layer stack decides the "impedance", meaning how signals travel, so it has to be calculated. **AI today: 🟡** It picks sensible layer counts but can't calculate impedance reliably. **Help needed:** factory presets (for example JLCPCB 4-layer) and an impedance calculator.

### 14. Set up the design rules
Turn the requirements into rules the layout must follow: how wide tracks must be for the current they carry, spacing between high-voltage parts, which wire pairs must run together (USB, Ethernet), which signals must match in length, minimum spacing set by the factory. These rules guide everything after this point. **AI today: 🟢 with tools.** **Help needed:** calculators (current → track width, and so on), and rules stored as data so every later tool obeys them.

---

## Stage 4: Lay out the board

### 15. Floorplan: decide rough zones
Before placing individual parts, decide where each block lives on the board: power section near the input connector, radio at the edge with its antenna clear, noisy switching circuits away from sensitive analog ones, connectors where the enclosure needs them. A good floorplan makes everything after it easy. **AI today: 🟡** It has good judgement about *what* should go where, but is weak at geometry and fitting things into space. **Help needed:** the AI proposes zones and groups, and a geometry tool checks they actually fit.

### 16. Place every component
Every part gets an exact position and rotation. This is the **hardest and most important task**. Decoupling capacitors must sit right next to their chip's pins, power loops must be tiny, related parts must be close, parts must not overlap, the assembly machine needs room, and hot parts need space. A good placement makes routing easy; a bad one makes it impossible. **AI today: 🔴** This is mostly a geometry and search problem with millions of combinations. **Help needed:** a fast **placement optimizer** that tries thousands of layouts and scores them, with the AI setting goals and groups and judging the results.

### 17. Fan out from dense chips
Big chips with hundreds of tiny pins packed underneath (BGAs) need their signals "escaped": short tracks and small holes (vias) that bring each pin out to where it can be routed. This needs careful patterns and layer choices. **AI today: 🔴** **Help needed:** an algorithm that generates fan-out patterns automatically from the chip's pin layout and the rules.

### 18. Route the critical signals
Some signals need special care: fast data pairs (USB, Ethernet, HDMI) must run together at a controlled impedance, clocks must be short and shielded, memory signals must match in length, radio lines must be smooth and exact. These are routed first, by hand, by experts. **AI today: 🔴** **Help needed:** a router that understands these rules (pairs, length matching, impedance), with the AI deciding priorities and checking the results.

### 19. Design the power delivery
Power must reach every chip with low loss and little noise: wide copper areas (planes and pours), enough vias to carry the current, decoupling at every chip, and a check that the voltage doesn't drop too much under load. Getting this wrong causes random resets and overheating. **AI today: 🟡** It knows the principles, but can't see if the copper is enough. **Help needed:** a voltage-drop and current-density checker, and plane and pour generation tools.

### 20. Route everything else
The remaining (usually majority of) connections get routed: slower signals, LEDs, buttons, sensors. Classic autorouters do this quickly but often messily. Good routing is tidy, short, uses few vias, and leaves space for later changes. **AI today: 🔴** Drawing copper is a geometric task. **Help needed:** a good autorouter that obeys the rules, with the AI reviewing images of the result and asking for fixes.

### 21. Ground, return paths and shielding
Every signal's current needs a clean path back through ground. Fast signals must not cross gaps in the ground layer, sections need stitching vias, and board edges may need shielding. This is the main thing that decides whether the product **passes EMC (radio-noise) testing**, and it's where most first certification attempts fail. **AI today: 🔴** It knows the rules but can't see problems in the copper. **Help needed:** an analysis tool that finds return-path breaks, big current loops and missing stitching, and highlights them.

### 22. Manage heat
Hot parts (regulators, motor drivers, processors) need copper areas and vias to spread heat, space around them, and to be kept away from heat-sensitive parts. Too hot means short life or shutdowns. **AI today: 🟡** It follows rules of thumb. **Help needed:** a simple heat estimator that flags hot spots.

### 23. Silkscreen, labels and finishing touches
Add part labels, pin 1 and polarity marks, connector labels, the logo, revision number and notes for the factory. Teardrops (smooth joins between tracks and pads), clean copper edges and tidy text make the board easier to assemble, test and repair. **AI today: 🟡** **Help needed:** automatic label placement with rules that stop labels overlapping pads or each other.

---

## Stage 5: Check everything

### 24. Rule check and schematic match
The finished board is checked against every design rule (spacing, widths, holes), and it's confirmed that the copper connects exactly what the schematic says, with nothing missing and nothing shorted. **AI today: 🟢 at reading results**; the tool does the actual check. **Help needed:** a fast rule checker that can check just the area that changed, and a guarantee that no rule has been silently switched off.

### 25. Check signal quality, power quality and radio noise
For complex boards, engineers simulate how fast signals behave (reflections, crosstalk), how clean the power is, and how much radio noise the board will emit. This needs physics-based simulation tools that are expensive and need experts to drive. **AI today: 🔴** **Help needed:** simulation and analysis tools the AI can run, starting with simple fast estimates and using full simulation only where needed.

### 26. Check manufacturability and assembly
Will the factory be able to make and assemble it reliably? That means checking parts are not too close for the assembly machine, the solder-mask openings are right, there are no tiny copper slivers, there are fiducial marks for the machines, and every part can be placed by the factory. **AI today: 🟢 with a rules tool.** **Help needed:** the factory's real rules built into an automatic checker.

### 27. Overall design review
A senior engineer reviews the whole design with fresh eyes: does it meet the requirements, is anything risky, would I sign my name to this? They use checklists and experience, looking at the schematic, the layout images and the reports together. **AI today: 🟢** This is a strong area when it has checklists, images and all the reports. **Help needed:** review checklists, rendered images of every layer, and a summary of all check results.

---

## Stage 6: Release and after

### 28. Create the manufacturing files
Export everything the factory needs: copper and drill files, the parts list (BOM), the placement file for the assembly robots, assembly drawings, and stack and finish notes. Each factory wants slightly different formats. **AI today: 🟢** It's a deterministic tool job. **Help needed:** one-click exports per factory, checked automatically.

### 29. Source parts and order
Confirm every part is in stock at the right quantity, choose alternates where needed, get quotes and place the order with the fab and assembly house. Stock changes daily, so this is done right before ordering. **AI today: 🟢 with live data.** **Help needed:** live connections to supplier and factory systems (stock, price, order).

### 30. Bring up and debug the first boards
When the boards arrive: power them up step by step, measure each supply, program the processor, test each block and find faults. Finding the cause of a problem ("this rail is 0 V, so the enable pin was never pulled high") needs the design plus measurements. **AI today: 🟡** It's very good at reasoning about faults, but can't measure anything itself. **Help needed:** the auto-generated power-up guide, and later, links to lab instruments.

### 31. Revisions and changes
Real products go through Rev A, B and C. Every fix must update the schematic and the board together, be easy to compare ("what changed?"), and keep the history of why each decision was made. **AI today: 🟡** **Help needed:** visual diff tools, a change log that records the reason for each change, and checks that the schematic and board stay in sync.

---

## Summary: where AI does well and where it needs tools

| # | Task | AI today | What makes it work |
|---|---|---|---|
| 1 | Requirements | 🟢 | Checklists per product type |
| 2 | Block diagram | 🟢 | Reference designs |
| 3 | Power budget | 🟡 | Calculator + real datasheet numbers |
| 4 | Component choice | 🟡 | Live parts database |
| 5 | Datasheet reading | 🟡 | Structured extraction with page references |
| 6 | Symbols and footprints | 🔴 | Verified library + drawing checker |
| 7 | Circuit blocks | 🟢/🔴 | Verified block library |
| 8 | Calculations and simulation | 🟡 | Simulator the AI can run |
| 9 | Draw schematic | 🟡 | Structured connections + auto layout |
| 10 | Schematic review | 🟢 | Datasheet-backed checklists |
| 11 | Test planning | 🟢 | Test-point rules |
| 12 | Mechanical fit | 🟡 | Enclosure file reader |
| 13 | Layers and factory | 🟡 | Factory presets + impedance calculator |
| 14 | Design rules | 🟢 | Calculators, rules stored as data |
| 15 | Floorplan | 🟡 | AI proposes, geometry tool checks |
| 16 | **Placement** | 🔴 | **Placement optimizer** |
| 17 | Fan-out | 🔴 | Fan-out generator |
| 18 | Critical routing | 🔴 | Rule-aware router |
| 19 | Power delivery | 🟡 | Voltage-drop checker, pour tools |
| 20 | General routing | 🔴 | **Good autorouter** |
| 21 | Ground and return paths | 🔴 | Return-path and loop analysis |
| 22 | Heat | 🟡 | Heat estimator |
| 23 | Labels and finishing | 🟡 | Auto label placement |
| 24 | Rule check | 🟢 | Fast, scoped rule checker |
| 25 | Signal, power and noise checks | 🔴 | Simulation and analysis tools |
| 26 | Manufacturability | 🟢 | Factory rules checker |
| 27 | Design review | 🟢 | Checklists + images + reports |
| 28 | Fab files | 🟢 | One-click exports |
| 29 | Sourcing and ordering | 🟢 | Live supplier connections |
| 30 | Bring-up | 🟡 | Power-up guide, instruments later |
| 31 | Revisions | 🟡 | Diffs + change history |

### The pattern
- **AI is the engineer's brain:** understanding, choosing, reviewing and explaining (tasks 1, 2, 10, 11, 14, 27).
- **Tools must do the geometry and physics:** placement, routing, fan-out, return paths, simulation (tasks 16–21, 25). These are the 🔴 tasks, and **that's where perfboard's engine does its own work**.
- **Data must be true:** parts, footprints and datasheet facts (tasks 4–6) need verified databases, not the AI's memory.

**Next step:** go through KiCad's current architecture task by task and mark each one as "KiCad already has it", "KiCad has part of it", or "we must build it".
