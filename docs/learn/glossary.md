# Glossary

Every term the course uses, in plain words. The chapter where it's explained properly is in brackets.

- **Ampere (amp, A):** the unit of current: how much charge flows past a point each second. 1 mA is a thousandth. [1]
- **Anti-pad (clearance ring):** the ring of bare insulator left around a via or pin on a layer it must not connect to. [0, 8]
- **AOI (automated optical inspection):** cameras that check every solder joint after assembly. [0]
- **Assembly:** putting the parts on the bare board and soldering them. [0, 15]
- **Autorouter:** a program that draws the tracks automatically. perfboard uses Freerouting for now. [0, 10]
- **Bare strip (mask opening):** a shape drawn on the solder mask layer, where the coating is left off and copper shows. Other wires' copper there can be shorted by solder. [9]
- **BGA (ball grid array):** a chip with a grid of solder balls underneath instead of legs at the sides. [0, 6]
- **Blind via / buried via / microvia:** vias that go only part-way: outer to inner layer, inner to inner, or tiny laser-drilled ones; costlier, used in dense boards. [0, 8]
- **Bodge wire:** a thin wire soldered on by hand to fix a mistake on a prototype board. [0]
- **BOM (bill of materials):** the shopping list: every part, how many, and its exact part number. [0, 15]
- **Bring-up:** the first power-on and testing of a new board. [0]
- **Bulk capacitor:** a larger capacitor (µF) that refills the small decoupling ones over microseconds. [2]
- **Capacitor:** two conducting plates with an insulator between them. It stores charge and resists fast changes in
  voltage (I = C × dV/dt). Measured in farads (pF, nF, µF). [2]
- **Chassis ground, earth:** chassis ground is a metal case or shield, joined to the board at chosen points; earth is
  the protective conductor of a mains plug, for safety. Neither is the same as signal ground. [3]
- **Clearance:** the minimum spacing between copper of different nets. [0, 10]
- **Common impedance coupling (ground shift, ground bounce):** one circuit's return current flowing through copper
  another circuit uses as its reference, so that circuit's "0 V" moves. Slow: resistance × current. Fast: inductance ×
  rate of change. [3]
- **Congestion map (global routing):** a rough plan of which areas of the board each wire will use, made before any copper is drawn, to show where roads get crowded. [10b]
- **Conventional current:** current drawn as flowing from + to −. Electrons actually move the other way; the
  convention is older than the discovery. [1]
- **Core:** a rigid, already-hardened insulating sheet with copper on both sides, at the centre of a multi-layer board. [0, 8]
- **Courtyard:** the keep-out area around a part's footprint; two courtyards shouldn't overlap. [0, 6]
- **CPL / pick-and-place file:** where each part goes on the board: position, rotation, side. [0, 15]
- **Crosstalk:** a fast edge on one track coupling a small copy onto a neighbouring track. [2, 12]
- **Datasheet:** a part's manual and contract: how to use it and what the maker guarantees. [0, 6]
- **DC / AC:** direct current is steady (a battery); alternating current goes up and down (mains, audio, signals). [1]
- **DC bias (of a ceramic capacitor):** the loss of capacitance of X5R/X7R ceramics when a DC voltage is across them;
  often half or more near the rating. [2]
- **Decoupling capacitor:** a small capacitor right next to a chip's power pin; a local "water tank" for sudden
  current needs. [0, 2, 11]
- **Differential pair:** two tracks side by side carrying opposite copies of a fast signal (USB, HDMI, PCIe). [0, 12]
- **DRC (design rules check):** automatic check of the board layout against its rules (spacing, widths, holes). [0, 10]
- **DSN and session files:** the job sheet we give Freerouting (the parts, pins, wires and rules), and the list of roads it gives back. [10]
- **EMC (electromagnetic compatibility):** not sending out too much radio noise, and not being upset by it;
  needed for certification. [0, 13]
- **ERC (electrical rules check):** automatic check of the schematic (outputs fighting, pins left floating). [0, 7]
- **ESD (electrostatic discharge):** a spark of static electricity, e.g. from a finger or a cable; ESD protection chips catch it before it reaches sensitive parts. [0, 13]
- **ESR / ESL:** the small series resistance and series inductance every real capacitor has. ESL (and the connection's
  inductance) decides above which frequency a capacitor stops helping. [2]
- **Etching:** removing unwanted copper chemically; the tracks are the copper left standing. [0, 8]
- **Fan-out:** short tracks and vias that bring a dense chip's inner pins out to where there's room. [0, 10]
- **Ferrite bead:** an inductor made lossy on purpose: almost a short at DC, a resistor to high-frequency noise, which
  it turns into heat. [2, 3]
- **Flyback diode:** a diode across a coil (relay, motor) that gives its current a safe path when it is switched off,
  so no voltage spike destroys the switch. [2]
- **Footprint:** the pattern of copper pads (and outline) a part is soldered onto. [0, 6]
- **FR-4:** the common board material: fibreglass cloth in epoxy resin. [0, 8]
- **Freerouting:** an open-source autorouter, run by perfboard's route step. [0, 10]
- **Gerber files:** the factory's images of each layer, one file per layer. [0, 15]
- **Ground (GND):** the shared reference voltage of a circuit, and the common return path for its currents. [0, 3]
- **Hard rule vs goal:** in placement, a rule is never broken (no overlaps, stay on the board); a goal is scored and traded off (short connections). [0, 9]
- **HPWL (half-perimeter wire length):** the quick wire estimate: wrap one connection's pins in the smallest box, and add its width and height. [9]
- **Impedance:** how hard it is to push a current that wiggles at a given frequency, in ohms. A capacitor's falls with
  frequency, an inductor's rises. [2]
- **Inductor:** a coil that stores energy in a magnetic field and resists fast changes in current (V = L × dI/dt).
  Measured in henries (nH, µH). [2]
- **Jumper:** a wire link or zero-ohm resistor that hops one track over another on a single-layer board. [0]
- **Keep-out:** an area where something is forbidden: parts, tracks, vias or copper fill. [0, 9]
- **Kirchhoff's laws:** current into a node equals current out; voltages around any closed loop add up to zero. [1]
- **Layer:** one sheet of copper pattern in the board sandwich. [0, 8]
- **Length tuning:** a deliberate wiggle in a track to make it as long as its partner. [0, 12]
- **Linear regulator:** a regulator that drops the extra voltage across itself as heat: simple and quiet, but wasteful
  when input and output are far apart. [1]
- **Load switch:** a chip that turns power to another part on and off. [0, 11]
- **Logic levels:** the voltages a digital input reads as 0 or 1. With 3.3 V logic, typically below about 1 V is 0 and
  above about 2.3 V is 1; in between is undefined. [1]
- **Loop area:** the area enclosed by a current and its return. It sets how much the loop radiates, how much it picks
  up, and its inductance. Keep it small. [3]
- **mAh, Wh:** a battery's capacity: milliamps it can deliver for an hour; times its voltage gives energy in
  watt-hours. [1]
- **MLCC (ceramic capacitor):** multi-layer ceramic capacitor, the common small capacitor. Its insulator type sets its
  stability: C0G (stable, small values), X7R and X5R (big values, lose capacitance with voltage and temperature). [2]
- **Module:** a small ready-made board (often pre-certified) used as one part, like the ESP32-C6-WROOM. [0]
- **Net:** a set of pins that must all be electrically connected; nets have names like `GND` or `+3V3`. [0, 7]
- **Netlist:** the list of every net and its pins; the contract between schematic and board. [0, 7]
- **Node:** a junction in a circuit: one connected piece of copper, one voltage. On a board, a net. [1]
- **Ohm (Ω), Ohm's law:** the unit of resistance; V = I × R. [1]
- **Optimizer (Freerouting's):** an optional tidy-up after routing. It saves some vias, takes longer, and skips boards that aren't fully connected. We keep it off. [10]
- **Pad:** a bare copper patch where a part's pin is soldered. [0, 6]
- **Parasitics:** the capacitance and inductance of pins, tracks and vias that nobody drew in the schematic, but that
  matter for fast edges. [2]
- **Pass (of a router):** one round over all the unfinished wires. Freerouting keeps going until things stop improving, or until a limit we set. [10]
- **PathFinder:** a 1995 routing method. Wires may share a road at first, then tolls rise on crowded roads until nobody shares. [10b]
- **PCB (printed circuit board):** a sandwich of copper patterns and fibreglass that holds and connects the parts. [0]
- **Placement:** deciding where each part sits and which way it faces. [0, 9]
- **Plane:** a whole layer (or most of one) of copper connected to one net, usually ground or power. [0, 3, 11]
- **Pour / fill / zone:** a copper area filled in around everything else and connected to one net. [0, 11]
- **Power (watt, W):** the rate of turning energy into heat or work: P = V × I, and for a resistor I² × R. [1]
- **Prepreg:** glass cloth in not-yet-hardened resin, used as the glue between layers. [0, 8]
- **Push and shove:** a way of routing where drawing a wire pushes the wires in its way aside. KiCad has one, written at CERN. [10b]
- **Ratsnest:** the straight thin lines a design tool draws for connections not routed yet. [0, 10]
- **Reference designator (refdes):** a part's label on the board, like R7 or U1: a type letter plus a counting number. [0, 7]
- **Reference plane:** the plane right next to a signal layer, which carries that layer's fast return currents. A
  power plane can be one if capacitors tie it to ground. [3]
- **Reflow:** melting solder paste in an oven so parts solder onto their pads. [0, 15]
- **Respin:** making a new revision of the board because the last one had a mistake. [0]
- **Return current, return path:** the current coming back from a load to its source. Slow returns take the least
  resistance; fast returns flow right under their track, the least inductance. [3]
- **Ringing:** an edge overshooting and wobbling before it settles, from a track's inductance and an input's
  capacitance trading energy. [2]
- **Rip-up and retry:** removing the wires that block a stuck wire, drawing the stuck one, then drawing the others again. [10]
- **Routing:** drawing the copper tracks and vias for every connection. [0, 10]
- **Saturation (inductor):** the current above which an inductor's core can hold no more magnetism and its inductance
  collapses. [2]
- **Schematic:** the logical drawing of the circuit: symbols, pins and connections. [0, 7]
- **Seed:** the starting number of a random search; the same seed gives the same result. [0, 9]
- **Self-resonant frequency:** where a capacitor's capacitance and its own inductance cancel and its impedance is
  lowest; above it, it acts like an inductor. [2]
- **Series, parallel:** one after another (same current, resistances add) or side by side (same voltage, currents
  add). [1]
- **Silkscreen:** the printed labels and outlines on the board (usually white). [0, 8]
- **Simulated annealing:** a search that tries small changes and sometimes keeps a worse one to escape dead
  ends; perfboard's placement search uses it. [0, 9]
- **SMD (surface-mount device):** a part that sits on pads on the surface. [0, 6]
- **Solder mask:** the coloured coating over the copper, open only at the pads. [0, 8]
- **Solder paste:** tiny solder balls in sticky flux, printed onto pads before parts are placed. [0, 15]
- **Split plane:** a plane cut into areas for different nets (for example GND and PGND) joined at one point. Signals
  crossing the cut lose their return path. [3]
- **Stackup:** the board's layers in order: which are copper, what each is for, and how thick each is. [0, 8]
- **Star ground:** every circuit's ground wired separately to one point. Good for low-frequency audio and box wiring,
  poor at high frequency. [3]
- **Stencil:** a thin metal sheet with holes at the pads, used to print solder paste. [0, 15]
- **Stitching vias:** many ground vias that tie ground areas on different layers together. [0, 3, 11]
- **Switching regulator:** an efficient chip (with a coil) that turns one voltage into another by switching very fast. [0, 1, 2, 5, 11]
- **Symbol:** a part's drawing in the schematic, with its pins. [0, 7]
- **Thermal vias:** vias under a hot part that carry heat to other layers. [0, 14]
- **THT (through-hole):** a part whose wire legs go through holes in the board. [0, 6]
- **Time constant (τ):** R × C: how long a capacitor takes to charge 63 % of the way through a resistor. [2]
- **Track (trace):** a strip of copper that connects pads, like a road. [0, 10]
- **Via:** a small copper-plated hole that connects copper on different layers, like an elevator shaft. [0, 8]
- **Voltage divider:** two resistors in series; the middle point gives a fixed fraction of the input voltage. [1]
- **Voltage:** the electrical "pressure" difference between two points, in volts (V). Always measured against
  something, usually ground. [1]
