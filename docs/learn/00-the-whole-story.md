# Chapter 0: The whole story in one sitting

> About 40 minutes. This is the map: the whole journey from "I want a gadget" to a working board in your hand,
> every step once, lightly. Each step gets its own chapter later, so don't try to hold every detail now. Aim to
> come out knowing what the steps are, why they come in this order, and where things go wrong.

---

## 1. What you're looking at

![One-Air-Max, top view](images/one-air-max.png)

*One-Air-Max: an air-quality station with a Wi-Fi module, battery and solar charging, and connectors for sensors.
About 99 × 73 mm, 4 layers of copper, 210 parts, 157 connections-to-make ("nets"), 1,654 pieces of track, 410 vias.
Drawn by perfboard's own renderer.*

How to read the colours in our pictures:
- **Red**: copper on the top side. **Blue**: copper on the bottom side.
- **Yellow**: the printed outlines and labels (on a real board this is usually white ink, the "silkscreen").
- **White dots and rings**: holes. The small ones with a ring are **vias** (more below).
- **Dark**: bare board material, no copper.

A **printed circuit board (PCB)** is a thin sandwich: sheets of copper patterns glued between sheets of
fibreglass. The copper patterns replace wires. Every connection that would be a wire in a hand-built circuit is a
strip of copper (a **track**, also called a trace) or a bigger copper area (a **zone** or **plane**). Each part is
soldered onto small bare copper patches called **pads**.

**The analogy we'll keep using: a PCB is a tiny multi-storey city.**
- **Parts** are buildings. Their **pads** are the doors.
- **Tracks** are roads between doors.
- The copper **layers** are the floors of the city. One-Air-Max has four floors.
- **Vias** are elevator shafts: small copper-lined holes that carry a connection from one floor to another.
- Big copper **planes** are like a whole floor paved solid: shared by everyone, for the most common
  connections (usually "ground", the shared return path; chapter 3 is all about it).

Here are One-Air-Max's four floors, one at a time:

| Top copper | Inner layer "PWR" |
|---|---|
| ![top copper](images/one-air-max-top-copper.png) | ![inner PWR layer](images/one-air-max-inner1.png) |
| **Inner layer "GND"** | **Bottom copper** |
| ![inner GND layer](images/one-air-max-inner2.png) | ![bottom copper](images/one-air-max-bottom-copper.png) |

Look at the GND layer: almost all copper. The round holes with dark rings are vias passing through on their way to
other floors; the dark channels are a few tracks that had to run on this floor. Section 2 zooms in on both. A
solid ground floor like this is one of the most important tricks in board design (chapters 3 and 11).

---

## 2. Inside the board: the sandwich, vias, and why

### The sandwich
Copper conducts electricity; the material between the copper layers does not. That insulating material is
usually **FR-4**: woven glass-fibre cloth (the same stuff as in fibreglass boats) soaked in epoxy resin (a hard
plastic glue). "FR" means flame retardant. It's there for four reasons:

1. **Insulation.** Each copper layer carries different connections. If two layers touched, every connection on one
   would be shorted to every connection on the other. The insulator keeps the floors apart.
2. **Support.** Copper foil is 0.035 mm thick, thinner than paper. It needs a stiff carrier to hold its shape and to
   hold the parts.
3. **Electrical behaviour.** How thick the insulator is, and what it's made of, decides how close a track sits to
   the copper plane below it. That sets how fast signals travel (in FR-4 about half the speed of light) and how they
   behave at high speed (chapter 12). That's why a board's layer list gives exact thicknesses.
4. **Heat.** It survives soldering (around 250 °C for a few seconds) and keeps its shape.

It comes in two forms. **Core**: a rigid, already-hardened sheet with copper on both sides. **Prepreg** (from
"pre-impregnated"): glass cloth in resin that is not hardened yet; it's the glue. The factory stacks
copper foil, prepreg, a core, prepreg, copper foil, and presses it all under heat until the prepreg hardens and
everything becomes one solid board.

One-Air-Max's own layer list (it's stored in the board file), seen from the side:

```
            ┌─────────────────────────────────────────┐
  mask      │ solder mask (coating)          0.01 mm  │
  F.Cu      │█████ top copper ███████████████ 0.035 mm│  parts and signals
            │░░░░░ prepreg (glue, FR-4)       0.1 mm  │
  In1.Cu    │█████ "PWR" copper █████████████ 0.035 mm│  power
            │                                         │
            │▓▓▓▓▓ core (rigid FR-4)          0.84 mm │
            │                                         │
  In2.Cu    │█████ "GND" copper █████████████ 0.035 mm│  ground
            │░░░░░ prepreg (glue, FR-4)       0.1 mm  │
  B.Cu      │█████ bottom copper ████████████ 0.035 mm│  signals
  mask      │ solder mask (coating)          0.01 mm  │
            └─────────────────────────────────────────┘
                     total about 1.2 mm
```

**Top and bottom** are the two outside faces: you can see and touch them, and parts are soldered there. On One-Air-Max
the battery holder, connectors, button and LED sit on top (18 parts) and all the chips sit underneath (192 parts).
**Inner layers** are buried inside; you never see them on the finished board. In our pictures the
top copper is red and the bottom copper is blue, drawn on top of each other as if the board were glass (an X-ray
view). On a real board you'd flip it over to see the blue side.

### Which side is the top?
If 192 of One-Air-Max's 210 parts are on the bottom, why isn't that side called the top? Because **top and bottom
are names the designer picks once, at the start, like choosing which way is north on a map**. Nothing about part
counts decides it. KiCad calls the two faces **Front** (`F.Cu`, `F.Silkscreen`, ...) and **Back** (`B.Cu`, ...);
factories say top and bottom. Same thing.

The choice then fixes a lot: the layer order (top copper is layer 1, and the stack is listed from there), which way
the printed text reads (bottom text is mirrored when you look from the top), and which side each part is on in the
pick-and-place file. Swapping the names later means mirroring the whole design; the factory wouldn't care, as long as
every file agrees.

What designers usually call the top:
- **The side people see and touch.** Buttons, LEDs, displays, connectors that face the outside of the box.
- **The side with the big or awkward parts.** Tall connectors, battery holders, parts with wire legs.
- Traditionally **the main assembly side** ("component side"; the other was the "solder side", where wire legs were
  soldered).

One-Air-Max follows the first two rules. Its 18 top items are exactly the parts a person deals with: the 18650 battery
holder, the USB-C socket, the DC power jack, the power switch, a push button, a blue LED, the sensor and solar
connectors, a temperature sensor next to the battery, two small capacitors, and six logos. All the electronics (the
Wi-Fi module, the charger, the regulators, the 192 small parts) hide underneath. So the top is the "face" of the
product, not the side with the most parts.

There's a manufacturing reason this works well, too. A board with parts on both sides goes through the soldering oven
twice. The first side passes through the oven a second time upside down, its parts held only by the melted solder's
grip. Small, light parts survive that; a heavy battery holder might fall off. So the side with only small parts is
soldered first, and the heavy parts go on the other side, which is soldered last, right side up. One-Air-Max's
layout fits: all the small parts on one side, the heavy and handled ones on the other.

How copper patterns are made: the factory starts with a sheet **fully covered** in copper and **etches away**
everything that isn't wanted. A track is the copper that was left standing. A "pour" just means "leave the copper
there".

### Why one layer isn't enough
Two tracks on the same layer can't cross: where they meet, they touch, and two connections become one (a short).
On one layer you can only connect things whose connections never need to cross, and almost no real circuit is
like that.

Try the old puzzle: three houses, and each must get water, gas and electricity, all lines on flat ground, no line
crossing another. It can't be done: the ninth line always has to cross one. A board with hundreds of nets hits this
problem everywhere.

A city solves crossings with bridges and tunnels; a board solves them with **a second layer and vias**. A track runs
on the top, reaches a crossing, takes a via down to the bottom layer, passes under the other track, and comes back
up. More layers are also needed because:
- **Ground and power want whole layers of their own** (One-Air-Max's PWR and GND), so every part is one via away
  from them. Of One-Air-Max's 410 vias, 208 do just that: connect a ground pin or a ground pour to the ground layer.
- **Dense chips trap their inner pins.** A chip with a grid of 200 balls underneath: the inner balls are walled in by
  the outer ones, so each inner ball drops straight down through a via to a layer where there's room ("fan-out").
- **Parts on both sides** need connections between the sides.
- **Heat:** groups of vias under a hot chip carry heat to other layers ("thermal vias").

Single-layer boards do exist (TV remotes, cheap LED strips). They solve crossings with **jumpers**: small wire
links or zero-ohm resistors that hop over a track.

### How a via connects some floors but not others
This is the key trick. A via is a hole drilled through the whole board, and the wall of the hole is plated with
copper, so it's a thin copper tube from top to bottom. The tube connects to a layer **only where that layer's copper
of the same net touches it**. On every other layer, the copper pattern is cut back to leave a ring of bare
insulator around the hole (an **anti-pad** or clearance), so the tube passes through without touching.

```
   via: a copper tube through all layers
                 │▓│
 top     ════════╡▓╞══════════     track of net A joins the tube: connected
                 │▓│
 PWR     ══════  │▓│  ═════════     copper cut back around the hole: passes through
                 │▓│
 GND     ══════  │▓│  ═════════     cut back again: passes through
                 │▓│
 bottom  ════════╡▓╞══════════     another track of net A joins: connected
                 │▓│
```

The elevator analogy, made exact: the shaft runs through every floor, but it only has doors on the floors where
the design wants them. On the other floors the shaft is walled off.

Your worry about short circuits is exactly the right instinct. That clearance ring is what prevents them, which is
why DRC checks it and why the factory's drilling accuracy matters: a hole drilled slightly off-centre can touch
copper it was meant to avoid.

Here is that in the board itself. The same small area of One-Air-Max, on the top layer and on the GND layer:

| Top copper (close-up) | GND layer, same spot |
|---|---|
| ![top close-up](images/top-closeup-vias.png) | ![GND close-up](images/gnd-closeup-vias.png) |

- The **block of about twenty vias** belongs to the 3.3 V supply (`+3V3`). On the top layer they sit inside a
  rectangle of 3.3 V copper, its own island with a dark gap all around. On the GND layer the copper is cut back
  around each of them, and since they're so close the cut-outs merge into one dark patch: they pass through the
  ground floor without touching it, on their way to the PWR layer.
- The **small white dots with no dark ring** are ground vias. On the GND layer the copper flows right up to them:
  connected. On the top they sit in the top layer's ground copper. Each one ties the two ground areas together
  ("stitching vias").
- The **two vias at the top with dark rings** belong to other signals passing through.

Vias that only go part-way (top to an inner layer: **blind**; inner to inner: **buried**; tiny laser-drilled ones:
**microvias**) exist too. They cost more and are used in phones and other dense boards. Ordinary boards like
One-Air-Max use only through-holes.

### The "channels" in a ground layer
A ground layer is filled with copper wherever possible, but sometimes a track of another net has to run on that
layer too. The fill then keeps a gap all around that track, the same way water in a lake flows around islands and
keeps off the shore. In the picture that gap is the dark outline; the track itself is the copper inside it.

![GND layer close-up with tracks](images/gnd-closeup-tracks.png)

*A close-up of One-Air-Max's GND layer. The wide shape snaking from the top left down and to the right is a wide
power track running inside the ground layer, with a dark gap all around it. The thin pairs of dark lines at the top
are thin signal tracks, each with a gap on both sides.*

This works, but it has a cost. Each channel is a cut in the ground floor. Current flowing in a track above
normally comes back through the ground right underneath it (chapter 3); where the ground is cut, that return
current has to detour around the cut, the loop gets bigger, and bigger loops send out and pick up more noise.
Good designers keep ground layers as solid as they can and route on them only when they must, which is what this
designer did.

---

## 3. The journey from idea to board

```mermaid
flowchart LR
  A[Idea] --> B[Requirements<br/>in numbers]
  B --> C[Block diagram]
  C --> D[Choose parts]
  D --> E[Schematic]
  E --> F[Footprints]
  F --> G[Board shape<br/>and layers]
  G --> H[Placement]
  H --> I[Routing]
  I --> J[Planes and pours]
  J --> K[Checks]
  K --> L[Factory files]
  L --> M[Fabrication]
  M --> N[Assembly]
  N --> O[Bring-up<br/>and test]
  O --> P[Certification]
  P --> Q[Production]
  K -. problems .-> H
  O -. mistakes .-> E
```

The arrows going back are the expensive part: a check that fails sends you back to placement; a mistake found on
the real board sends you back to the schematic and costs a whole new round of manufacturing ("a respin").

Let's walk through each step.

### Step 1: Requirements, in numbers
**What:** what the product must do, written as numbers you can test. Not "long battery life" but "runs 12 months on
one 18650 cell with 2 hours of sun a day".

For an air-quality station it might be: measure fine dust (PM2.5) every 5 minutes; send over Wi-Fi; run a year on
battery plus a small solar panel; work from −20 to 60 °C; parts under $25 at 1,000 units; fit a 100 × 75 mm case.

**Why it matters:** every later choice traces back to a number here. "Why this charger chip?" Because the
solar-panel requirement needed one. A board without numbers can't be checked, only argued about.

### Step 2: The block diagram
**What:** boxes and arrows. Which big functions exist and how energy and information flow between them. It's the
org chart of the product.

One-Air-Max's, roughly:

```
 solar panel ─┐
 USB-C ───────┼─► charger chip ─► battery ─► power switches ─► 3.3 V regulators ─► Wi-Fi module (the brain)
 DC jack ─────┘                                                                         │
                                                         sensors ◄── I²C / serial ──────┘
```

**Why it matters:** this is where the big decisions live: one brain or two? Battery or mains? Wi-Fi or a cable?
Mistakes here can't be fixed by good layout.

### Step 3: Choosing parts
**What:** picking the actual chips and components: which Wi-Fi chip, which charger, which sensor. There are millions
of parts. Each has a **datasheet**: a manual (how it works, how to use it) and a contract (what the maker
guarantees: voltages, temperatures, timing).

Trade-offs: price, size, power use, whether it's in stock, whether it will still be made in 5 years, and how hard it
is to solder.

**How parts are named.** Every part on a board gets a short label, its **reference designator** ("refdes"): a
letter code for its type plus a number that only tells parts apart (it doesn't mean anything else; it just counts).
The label is printed on the board next to the part and used everywhere: schematic, BOM, assembly file. So "U5" just
means "chip number 5".

| Letters | Type | Everyday picture |
|---|---|---|
| R | resistor | a narrowing in a water pipe |
| C | capacitor | a small water tank |
| L | inductor (a coil of wire) | a heavy flywheel in the pipe: hard to start, hard to stop |
| D | diode | a one-way valve |
| LED | light-emitting diode | a one-way valve that glows |
| Q | transistor | a tap that another signal turns |
| U | chip (integrated circuit), or a ready-made module | a whole machine in one package |
| J, P, USB | connector | a door to the outside |
| SW | switch or button | |
| F | fuse | a weak link that breaks first, on purpose |
| Y, X | crystal (a clock) | a metronome |
| TP | test point | a spot to touch with a probe |
| BAT | battery holder | |

Here are One-Air-Max's main parts. Most of them sit on the **bottom** side, so this picture shows the bottom copper;
the dashed white boxes are parts on the top side.

![One-Air-Max parts map](images/one-air-max-parts-map.png)

| Label | What it is | Its job |
|---|---|---|
| U1 | ESP32-C6-WROOM-1, a Wi-Fi + Bluetooth module | the brain: runs the software, talks over Wi-Fi |
| U5 + L1 | BQ25672 charger chip and its coil | charges the battery from USB, the power jack or a solar panel |
| U4 | BQ7790512 battery protector | cuts the battery off if it's over-charged, run too low or shorted |
| Q1, Q2 | power transistors (MOSFETs) | the switches U4 opens and closes to do that |
| U2 + L3, U6 + L2 | TPS6290x switching regulators and their coils | turn the battery's voltage into a steady 3.3 V, efficiently |
| U13–U18 | TPS27081 load switches | electronic taps: the brain turns each sensor's power off to save battery |
| U8 | WK2132 | adds two serial ports (sensors talk over these) |
| U12 | AT24CM02 | a small memory chip that keeps data with the power off |
| BAT1 | 18650 battery holder | holds the battery; it covers most of the top side |
| USB1, DC1, SW1 | USB-C port, power jack, button | on the top side, at the edges, where the case has holes |

Why a **module** for U1: it's a small ready-made board with the radio chip, its crystal and a tuned antenna,
already certified for radio use. Putting the bare radio chip on your own board is cheaper per unit, but you design the
antenna and pay for radio certification yourself.

### Step 4: The schematic
**What:** the logical drawing of the circuit. Every part is a **symbol** with numbered **pins**; lines between pins
say "these must be electrically connected". A group of pins that must all be connected together is a **net**, and
nets get names like `GND`, `+3V3` or `I2C_SDA`.

**The analogy:** the schematic is a **subway map**. It shows exactly which stations connect, but not where they
are, how far apart, or what the streets look like. The PCB is the **street map**: real distances, real
congestion, real one-way streets.

The schematic's real product is the **netlist**: the list of every net and the pins on it. That list is the
contract between the schematic and the board. ecc83 has 14 nets; One-Air-Max has 157; cm5 has 221.

### Step 5: Footprints
**What:** for every part, its **footprint**: the pattern of copper pads it sits on, its outline, its keep-out area
(the **courtyard**), and usually a 3D model.

The same schematic symbol can have many footprints. A plain resistor can be a through-hole part with wire legs
(ecc83's R1–R4) or a surface-mount chip as small as 1.0 × 0.5 mm (called "0402"; One-Air-Max uses parts like
that). Parts with legs that go through holes are **through-hole (THT)**; parts that sit on pads on the surface
are **surface-mount (SMD)**. Almost everything modern is SMD.

**What goes wrong:** a footprint that doesn't match the real part (pins swapped, pads too small, mirrored). The
board comes back from the factory and the chip doesn't fit or doesn't work. This is one of the most common and most
painful mistakes, and a big reason we want automatic footprint checks (perfboard's milestone M9).

### Step 6: Board shape and layers
**What:** the outline (usually dictated by the case: where the mounting screws go, where the USB port must poke
out), and the **stackup**: how many copper layers and what each one is for.

One-Air-Max: top layer (parts and signals), "PWR" (power), "GND" (ground), bottom layer (signals). Typical layer
counts:

| Product | Copper layers |
|---|---|
| Simple gadget, audio kit (ecc83, multichannel) | 2 |
| Wi-Fi / IoT device (One-Air-Max) | 4 |
| Small computer carrier with HDMI, PCIe, Ethernet (cm5) | 6 |
| Phone | 10 or more, with tiny laser-drilled vias |
| Server motherboard | 16 to 30+ |

More layers = more room and better electrical behaviour, but more cost.

### Step 7: Placement, the step that decides everything
**What:** where each part sits on the board and which way it faces.

Experienced layout engineers say most of a board's quality is decided here, before a single track is drawn.
Placement rules of thumb (each gets explained properly in chapter 9):
- **Connectors go where the case has holes.** Not negotiable.
- **Small "decoupling" capacitors go right next to the power pins of each chip.** Think of them as small water tanks
  next to each tap: when the chip suddenly needs current, it drinks from the tank first, because the main supply is
  too far away to respond fast enough. A tank across the room is useless. (Chapters 2 and 11.)
- **Keep the noisy away from the quiet.** Switching power supplies are noisy neighbours; sensors, audio and radio
  are light sleepers. City planning: don't build the steel mill next to the hospital.
- **The antenna goes at the edge with nothing under it.** Copper near an antenna detunes it.
- **Heat sources get space and copper around them.**
- **Parts that talk a lot sit close**, so their connections are short.

Here is perfboard placing parts on the multichannel mixer. 19 small parts of channel 2 (resistors, capacitors, a
chip) start off the board, on the left. Their place is on the **bottom** side, under channel 2's knobs, so these
pictures show the bottom copper.

| Before | After perfboard's placement search |
|---|---|
| ![before placement](images/placement-before.png) | ![after placement](images/placement-after.png) |

Zoomed in on channel 2, the same two moments:

![channel 2 before and after](images/placement-zoom.png)

The search took about half a second (8 tries with different random starts, run in parallel; the best one wins).
The estimated total wire length went from 3,350 mm to 2,011 mm. The parts are placed but not connected yet: they
have no tracks, because routing is the next step.

**A real bug, found by reading this picture.** The first version of this chapter showed an older placement, and the
founder asked why copper seemed to overlap. It did: the search put small parts on the bottom right on top of the
knobs' through-hole pins. It thought a top part and a bottom part could never collide, which is true for their bodies
but not for a drilled pin, whose copper goes through the board. KiCad's checker found 17 "hole inside a courtyard"
errors and 8 shorts. Now every drilled pad blocks both sides, and the checker runs after every placement in our tests
(task D1-T13b):

![the same column before and after the fix](images/placement-fix.png)

*Left, the first version: pads pushed into the knobs' three-pin rows and into a mounting pad. Right, now: every pad
keeps clear. (The square pin in each row is pin 1's normal marker, not a fault.)*

**How perfboard places parts (intuitively):** a search called **simulated annealing**. Start from any layout. Try a
small change: move a part, turn it, swap two. If the board got better (shorter connections, no overlaps, rules
met), keep it. If it got worse, *sometimes* keep it anyway, more often early on and less as time goes by. That
"sometimes accept worse" is what lets the search climb out of dead ends, like shaking a jar of rice so it settles
tighter. perfboard tries close to a million changes per second on one processor core (0.99 million on
One-Air-Max), on several cores at once.

**Rules versus goals, and why the result is predictable.** perfboard separates two kinds of wishes:
- **Rules** are never broken: no two parts overlap; everything stays on the board; fixed parts don't move
  (connectors, mounting holes and test points stay put unless asked); parts of a channel stay inside that channel's
  placement area; nothing sits in a keep-out zone; edge rules hold ("this connector on the left edge, facing out").
  A result that breaks a rule is refused, never applied.
- **Goals** are scored and traded off: short connections, decoupling capacitors close to their pins. Each goal has a
  weight the caller can turn up or down.
- **Repeatable:** the same board, rules and starting number ("seed") give the same placement, byte for byte, on any
  machine and with any number of cores. Every placement is one entry in the journal, so it can be undone exactly.
- **Coming next** (milestone M6, backlog B89): keep-together groups, heat and airflow, the size of current loops and
  "can this be routed" in the score, and several alternatives side by side to choose from.

### Step 8: Routing
**What:** drawing the copper path for every connection the netlist asks for.

Before routing, a design tool shows each missing connection as a straight thin line, the **ratsnest** (think
"rubber bands"). Routing turns every rubber band into real tracks and vias that obey the rules:
- **Width:** a track carrying more current must be wider, or it heats up (chapter 4).
- **Clearance:** minimum spacing between copper of different nets, so the factory can make it and nothing shorts.
- **Vias:** to change layers. Each one costs space on every layer it passes through.
- **Special pairs and lengths:** fast signals like USB, HDMI and PCIe travel as **differential pairs**: two tracks
  side by side carrying opposite copies of the signal, kept equal in length and spacing (cm5 is full of them;
  chapter 12).

The same four ideas, drawn:

![routing rules](images/routing-rules.png)

And on a real board: the HDMI connector of the cm5 Raspberry Pi carrier, close up.

![cm5 HDMI close-up, labelled](images/cm5-hdmi-labelled.png)

*About 16 × 14 mm of the cm5 board. Red is top copper, blue is bottom copper, seen through the board. HDMI sends
its picture over four differential pairs (three data pairs and a clock), each a + track and a − track, 0.13 mm
wide. The 5 V supply track to the connector is about twice as wide, because it carries more current. White dots are
ground vias. The two yellow outlines are ESD protection chips, which catch static from a plugged-in cable before it
reaches the computer.*

Routing by hand can take days to weeks on a dense board. **Autorouters** are programs that do it automatically.
perfboard hands routing to an open-source autorouter called **Freerouting** for now: on the multichannel board it
routes every connection in about 22 seconds. Our own router is a later milestone (M7).

### Step 9: Planes and pours
**What:** filling empty areas with copper connected to a net, usually ground. Design tools call this a **zone**;
filling it is a **pour** or **fill**. A whole layer of it is a **plane**. One-Air-Max's GND layer above is one.

**Why:** every current flows in a loop, and has to come back to where it started. A solid ground plane gives every
signal a short, wide way home, right underneath it. This is the most important idea in the course. Chapter 3 builds
the intuition, chapter 11 the practice.

### Step 10: Checks
**What:** before anything is made, the design is checked:
- **ERC (electrical rules check)** on the schematic: an output driving another output, a pin left floating, a
  power pin with no power.
- **DRC (design rules check)** on the board: copper too close, tracks too thin, holes too small, parts overlapping,
  connections still missing. It is a building inspector with a rulebook.
- **Physics checks** that experts do with simulation tools and experience: **signal integrity** (do fast signals
  arrive clean?), **power integrity** (does every chip get steady voltage?), **EMC** (does the board send out too much
  radio noise, or get upset by it?), **thermal** (does anything overheat?).

A surprising fact: One-Air-Max, a finished open-source board, shows 228 DRC errors and 249 warnings under its own
rules. 199 of the errors are one rule about drill sizes (KiCad stops counting a type at 199), 14 are spacing, 11
are solder mask. Some are real problems, many come from how the rules were set up. Reading a DRC report means
telling the two apart, and that's a skill.

### Step 11: Factory files
**What:** what you send to the factories:
- **Gerber files**: one image per layer (copper, solder mask, silkscreen, outline). They're the printing plates.
- **Drill file**: every hole, its position and size.
- **BOM (bill of materials)**: the shopping list: every part, how many, its exact part number.
- **CPL / pick-and-place file**: where each part goes: x, y, rotation, top or bottom. The assembly robot follows it.

### Step 12: Fabrication (making the bare board)
Roughly, for a multi-layer board:
1. Start from fibreglass sheets (**FR-4**) covered in copper foil.
2. For inner layers: print a protective image of the pattern, etch away the copper you don't want.
3. Press the layers together with glue sheets under heat ("lamination"). The board is now one solid sandwich,
   usually 1.6 mm thick.
4. Drill all the holes.
5. Plate the holes with copper, so they connect the layers. That's what makes a via.
6. Pattern and etch the outer layers the same way.
7. Add the **solder mask** (the green, or here dark, coating that covers copper except the pads) and a surface
   finish on the pads so they solder well.
8. Print the silkscreen, test every connection electrically, cut the board out of its panel.

A small 2-layer prototype costs a few dollars for 5 boards at a low-cost factory and takes a few days plus shipping.

### Step 13: Assembly (putting the parts on)
1. A metal **stencil** with holes at every pad lets a squeegee spread **solder paste** (tiny solder balls in a sticky
   flux) onto the pads.
2. A **pick-and-place** machine puts every part in place: up to tens of thousands of parts an hour.
3. The board rides through a **reflow** oven: the paste melts, surface tension pulls each part onto its pads, it
   cools and freezes in place.
4. Cameras check every joint (**AOI**); X-ray checks the joints you can't see (under chips with balls underneath,
   **BGA**).
5. Through-hole parts are soldered by a wave of molten solder or by hand.

### Step 14: Bring-up and test
**What:** the first power-on of a new board. Engineers use a bench power supply with a current limit (so a short
can't burn anything), check every supply voltage, then load the firmware and test each function.

Typical first-board problems: a footprint mirrored, two pins swapped, a missing pull-up resistor, a noisy supply,
an antenna that doesn't reach. Small fixes are made with thin wires soldered on by hand ("bodge wires"). Then the
fixes go into the design for **revision B**. A respin costs weeks and money, which is why the checks in step 10
matter so much.

### Step 15: Certification
**What:** before selling, the product is tested in a lab: it must not send out too much radio noise (**emissions**)
and must keep working when hit by static, radio fields and power glitches (**immunity**). This is **EMC**
(electromagnetic compatibility): FCC rules in the US, CE marking in Europe. Radio products also need radio
approval, which is why using a pre-certified module like One-Air-Max's ESP32-C6-WROOM saves a lot.

Failing EMC is common, expensive and late: it shows up after the design feels done. Most failures trace back to
placement, grounding and return paths, decided in steps 7 to 9. Chapter 13 covers this.

### Step 16: Production
Volume manufacturing: panels of many boards, test fixtures that check each board in seconds, yield (the share of
boards that work first time), and cost-down (cheaper parts, fewer layers) for the next revision.

---

## 4. Who does what, and how long it takes

| Role | What they do | On a board like One-Air-Max |
|---|---|---|
| Electrical / hardware engineer | Requirements, block diagram, parts, schematic | weeks |
| Layout (PCB) engineer | Footprints, stackup, placement, routing, checks, factory files | 1–3 weeks |
| Signal / power integrity specialist | Simulates fast signals and power on dense boards | days (cm5 needs it, ecc83 doesn't) |
| EMC engineer | Designs for and fixes certification problems | days to weeks, often late |
| Manufacturing / test engineer | Makes it buildable and testable at volume | days |
| Firmware engineer | Software on the chips; drives bring-up | ongoing |

In small companies one or two people wear all these hats. That's a big reason boards are slow, and a big reason
perfboard exists.

---

## 5. Why it's hard: five deep truths

Behind the thousand small rules of board design sit a handful of physical truths. Learn these and most rules stop
being arbitrary.

1. **Current flows in loops.** Whatever goes out comes back. The return path is half of every circuit, and the
   area of the loop decides how much noise it sends and picks up. (Chapters 1, 3, 11, 13)
2. **Speed problems come from fast edges, not fast clocks.** A signal that switches only a million times a second
   but flips in 1 nanosecond behaves, at each flip, like a signal of about 350 MHz (a handy rule:
   bandwidth ≈ 0.35 ÷ rise time). Modern chips flip fast whether you need it or not. (Chapters 2, 12)
3. **Every piece of copper is also a resistor, an inductor, a capacitor and an antenna.** A wire is never just a
   wire. Which of those matters depends on how fast the current changes. (Chapters 2, 4, 12, 13)
4. **Heat has to go somewhere.** Every watt a part uses becomes heat that must flow out through copper, air or the
   case. (Chapter 14)
5. **If it can't be made, assembled, tested and certified, it doesn't matter.** A perfect design that the factory
   can't build, or that fails EMC, is worth nothing. (Chapters 13, 15)

And one more that makes it all hard together: **everything is coupled.** Move one part and you change the routing,
which changes the loops, which changes the noise, which changes the heat, which changes the cost. Experts carry
these trade-offs in their heads. That's exactly the knowledge we want an AI to hold too.

---

## 6. Numbers to feel

| Thing | Typical size |
|---|---|
| A human hair, for scale | 0.07 mm |
| A signal track | 0.15–0.25 mm wide |
| A power track | 0.5–2 mm or more |
| Spacing between copper (clearance) | 0.1–0.2 mm |
| A via | a 0.3 mm hole with a 0.6 mm copper ring |
| Board thickness | 1.6 mm (the common default) |
| Copper thickness | 0.035 mm ("1 ounce" copper) |
| Smallest common resistor or capacitor | 1.0 × 0.5 mm ("0402"); phones use 0.6 × 0.3 mm ("0201") |
| Ball spacing under a dense chip (BGA) | 0.4–1.0 mm |
| Prototype cost | a few dollars for 5 small 2-layer boards; more for 4+ layers and assembly |
| Prototype time | a few days to make, plus shipping |
| One respin | weeks, plus the cost of another round |

---

## 7. Where this lives in perfboard

perfboard is an engine that an AI drives through a defined set of calls (an API). Today it covers the middle of the
journey; the rest is on the roadmap.

| Step | Today, by hand | perfboard now | Later |
|---|---|---|---|
| Requirements, block diagram, parts | engineer | — | the harness, the AI's front end (M8a) |
| Schematic | engineer in KiCad | reads KiCad's schematic data | a headless schematic engine (M8b) |
| Placement | layout engineer, hours to days | **placement search**: parallel, seeded, legal, decoupling capacitors pulled to their pins (D1a) | smarter search, routability in the score (M6) |
| Routing | layout engineer or autorouter | **route step through Freerouting**, as one step you can undo exactly (D1-T13) | our own router (M7) |
| Planes and pours | design tool | refills every zone after routing | refill on any edit (M5) |
| Checks | DRC in the tool, physics by experts | **full DRC** with KiCad's own engine; **pictures** | fast checks and physics estimates after every change (M5) |
| Factory files | design tool | — | saved copies opened in KiCad (D1-T18) |
| Proof | — | **a journal of every change with its reason, exact undo, and replay that proves the result** | the Evidence Pack (M9) |

That last row is perfboard's own idea: an AI's design changes are only trustworthy if each one is recorded,
reversible and reproducible.

---

## 8. Check yourself

Answers in [answers.md](answers.md#chapter-0).

1. In the subway-map analogy, what does the schematic leave out that the board layout has to decide?
2. Why might One-Air-Max give a whole inner layer to ground?
3. A decoupling capacitor ends up 20 mm from its chip instead of 1 mm away. Which step made that decision, and what
   suffers?
4. Name three files a factory needs and what each one is for.
5. Why might a team use a ready-made, pre-certified Wi-Fi module instead of putting the Wi-Fi chip directly on their
   board?
6. A board switches its signals only 1 million times per second, but each switch takes 1 ns. Roughly what frequency
   should you worry about, and why?
7. A via goes through all four layers of One-Air-Max. Why doesn't it short the ground layer to the power layer?
8. Why can't a board with hundreds of connections be done on one copper layer, and what are two other reasons
   boards have more layers?
9. A board has parts labelled C14, U3 and J2. What does each label tell you, and what doesn't it tell you?
10. In perfboard's placement, what's the difference between a rule and a goal? Give one of each, and say what
    happens to a result that breaks a rule.

**Hands-on (5 minutes):** open the four layer pictures of One-Air-Max above side by side. Find a via that shows up
on all four layers (a small ring in the same spot on each). That's one elevator shaft through every floor. Then find
a spot where a track on the top layer ends in a via and continues on the bottom layer: a road taking the elevator.
If you have KiCad installed, open `third_party/kicad/demos/openair-max/One-Air-Max.kicad_pcb` and press Alt+3 for
the 3D view.

---

**Next:** [Chapter 1, Electricity from zero](01-electricity-from-zero.md): voltage, current and resistance, why current
flows in loops, and the two rules that every circuit obeys.
