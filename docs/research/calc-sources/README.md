# The calculators' sources (SK-T2)

The documents behind SK's calculators: the method each one uses, and worked examples with numbers that its tests
must reproduce. Read on 2026-11-03. The files are vendor documents, so they are not in the repo:
`scripts/get-calc-sources.sh` downloads them from the URLs below into `build/calc-sources/` and checks each sha256
(one, from st.com, must be downloaded by hand; the script says where to put it).
The quotes are short, with their page, so a reader can check them; numbers are copied as printed.

The rule (SK-T2, written before reading): a calculator is built only if it has both a method we can quote and a
worked example with numbers in a vendor application note, a datasheet, a standard or a published paper. A forum post
or a calculator web page that doesn't print its method doesn't count. Where a calculator has several steps, each
step names its own source below, and a step with no worked example of its own says so.

A few words used below: **θJA** (theta-JA) is the thermal resistance from the chip to the air around it, in °C per
watt: how many degrees hotter the chip gets for each watt it turns into heat. **η** (eta) is a regulator's efficiency,
the share of the input power that reaches the output. **I_GND** is the current a linear regulator uses for itself
(its ground-pin or quiescent current). A **high-K board** is the standard test board with copper planes that thermal
figures are measured on. **Mil** is a thousandth of an inch (25.4 µm).

## The files
| File | Document | Copy read (URL) | sha256 |
|---|---|---|---|
| `an2867-rev25.pdf` | STMicroelectronics AN2867 "Guidelines for oscillator design on STM8AF/AL/S and STM32 MCUs/MPUs", Rev 25, 13 October 2026, 60 pages: the current revision, the one cited | st.com, **downloaded by hand** in a browser (its server refuses scripts; the script says where to save it), read on 2026-11-03 (B227): https://www.st.com/resource/en/application_note/an2867-oscillator-design-guide-for-stm32-microcontrollers-stmicroelectronics.pdf | `cc868fd2b301d422bb4f58c11c8d9f7214037ae4414a2da56ab9c55f78b5d578` |
| `an2867-rev10-raltron.pdf` | STMicroelectronics AN2867 "Oscillator design guide for STM8S, STM8A and STM32 microcontrollers", DocID15287 Rev 10, August 2015, 36 pages: read first, the same §3.3 and §3.4 (equations, examples and numbers) as Rev 25, on p. 13–14 | a copy on Raltron's site (a crystal maker), re-saved by a browser engine in 2016 (its PDF says PDFium, created 2016-08-09), kept because a script can fetch it: https://www.raltron.com/webproducts/technical/technical_notes/Oscillator-design-guide-for-STM8S-STM8A-and-STM32-microcontrollers-ST-MICRO-1.pdf | `93cd3c281d6e1a7b471cdb94d46d9c4e31528d2d79d1a317428272b61b72f0e2` |
| `swra478.pdf` | Texas Instruments SWRA478D "Measuring CC13xx and CC26xx Current Consumption", February 2015, revised January 2019, 36 pages | https://www.ti.com/lit/pdf/swra478 | `893a09d7e1b32f348dd2c0a68d4676e3f09e9e6ec86ad5c32be129843937c3f7` |
| `swra349.pdf` | Texas Instruments SWRA349 "Coin cells and peak current draw" (white paper, Mathias Jensen), 2010-09-30, 14 pages | https://www.ti.com/lit/pdf/swra349 | `adbc6c86ed9fdb2cbf159e57e2c61e76fd7ef43ac6ee7ae5c6bbe75f3a18ea88` |
| `sbva027.pdf` | Texas Instruments SBVA027 "Packaging Limits Range of Linear Regulators" (Scot Lester), May 2010, 4 pages | https://www.ti.com/lit/pdf/sbva027 | `09ab8a59fea1327f26acd32b244d03186e687c222cbc4a17a36aadb48fd88611` |
| `lm26420.pdf` | Texas Instruments LM26420 datasheet, SNVS579L, February 2009, revised May 2018, 49 pages | https://www.ti.com/lit/ds/symlink/lm26420.pdf (TI re-made the file on 2026-09-15, so its hash may change with no change to its content) | `691d0f33d437be9fd525d4a974bf5ab38705b927df95740fffc93b5b199ec21d` |
| `snva951.pdf` | Texas Instruments SNVA951 "PCB Thermal Design Tips for Automotive DC/DC Converters", November 2020, 20 pages | https://www.ti.com/lit/pdf/snva951 | `de9a25c2e8d9d46b3ae593c71cbcf6cebfc81b5a86fad15b0a422a48e621d36b` |
| `pcbtempr.pdf` | Douglas G. Brooks with Johannes Adam, "Trace Currents and Temperatures Revisited", April 2015 (edit 2015-07-20), 47 pages: a white paper the authors published themselves (UltraCAD Design), not peer reviewed | a copy on a personal blog (mathscinotes.com, saved 2016-06-21); UltraCAD's own site is gone: https://mathscinotes.com/wp-content/uploads/2016/06/pcbtempr.pdf | `167b702e1ebe1e2473d7e330b1af0bb7aefcda5c498141148d262d0cb3463f84` |
| `nina-b4-sim.pdf` | u-blox "NINA-B4 series, Stand-alone Bluetooth LE modules, System integration manual", UBX-19052230 R13, 27 October 2025, 63 pages (the layout playbook, SK-T9) | https://content.u-blox.com/sites/default/files/NINA-B4_SIM_UBX-19052230.pdf | `8ac3121a4052c36ec5fb62c99b1097b7a19014a4f94dfad467cfe4ea7f9a7a9c` |
| `snva021.pdf` | Texas Instruments SNVA021C (National's AN-1149) "Layout Guidelines for Switching Power Supplies", October 1999, revised April 2013, 5 pages (the layout playbook) | https://www.ti.com/lit/pdf/snva021 | `b094d3c5a7b7cdd9dbe58da06b9127970fe596643123d6663f30313ebc57ce73` |
| `snva054.pdf` | Texas Instruments SNVA054C (National's AN-1229) "SIMPLE SWITCHER PCB Layout Guidelines", June 2002, revised April 2013, 15 pages (the layout playbook) | https://www.ti.com/lit/pdf/snva054 | `2ddd88ce573c9a68a0b171ac18de40c3e32870b0711cc2502795c1837e99e35c` |
| `szza009.pdf` | Texas Instruments SZZA009 "PCB Design Guidelines For Reduced EMI", November 1999, 23 pages (the layout playbook) | https://www.ti.com/lit/pdf/szza009 | `317f4cb67ff85ae16c769592cabc0128e69f1eaff6a98747ef77be217564e6d2` |

## Per calculator

### Crystal load capacitors: build
- **Method:** AN2867 Rev 25 §3.3 "Load capacitance", p. 12: "The following equation gives the expression of CL":
  CL = (CL1 × CL2) / (CL1 + CL2) + Cs. With CL1 = CL2, each is 2 × (CL − Cs).
- **Worked example,** p. 13: "For example, with CL = 15 pF and Cs = 5 pF", CL1 × CL2 / (CL1 + CL2) = 10 pF, "hence
  CL1 = CL2 = 20 pF". (Rev 10 §3.3 has the same equation and example, both on p. 13.)
- **Warnings it gives** (Rev 25): p. 11, "Cs: stray capacitance, sum of the device pin (OSC_IN and OSC_OUT) and the
  PCB (a parasitic) capacitances"; p. 28, the load capacitance moves with "the variation of the stray capacitance
  (CS) due to PCB manufacturing process deviation"; p. 12, "For the frequency to be accurate, the oscillator circuit
  must show the same load capacitance to the crystal as the one the crystal was adjusted for".

### Average current and power budget: build (two steps wait)
- **Average current over a cycle** (SWRA478D §6.3.3 "Power Consumption Calculator", p. 23): Equation 1, an event's
  average, Σ (I_State n × t_State n) / t_Total; Equation 3, the whole interval, the awake part at the event's average
  and the rest at the standby current. Worked examples:
  - Equation 4, p. 24, as printed: "((1 s − 2.425 ms) × 0.965 µA + (2.425 ms × 3.619 mA)) / 1 s = 9.74 µA" (a CC26xx
    Bluetooth Low Energy connection with a 1 s interval);
  - the spreadsheet pictured on p. 24, eight states from "Re-charge 83 µs, 3.13 mA" to "Device goes to Standby 284
    µs, 0.696 mA": 2425 µs in all, 8778.334 mA·µs, "Average Current draw during connection event [mA] 3,619931546",
    "Average current draw accounting for sleep [mA] 0,009741" (a test reproduces the whole table);
  - the same picture's advertising table, sixteen states from "Re-Charge 83 µs, 1.6 mA" to "Going to Standby 230 µs,
    0.85 mA": 4071 µs, 17420.14, "Average Current draw during advertising event [mA] 4,27908", and with 1.49 µA
    standby over the 100 ms interval "0,175630742" (read at 400 dpi in SK-T5; both tables are transcribed in
    `tests/unit/calc/AverageCurrentTest.cpp`).
- **Modes over a day** (the same spreadsheet, "Combined activities", p. 24): hours per mode times each mode's average,
  "Average current 0.00751 mA". The arithmetic reproduces from the printed state tables, but the table's labels look
  swapped (its "Connected" row shows the advertising average, 0.176 mA) and "Shutdown 23 h 22.75 min" is used as
  22.75 h; a test may use it only with those quirks written down.
- **A rail through a switching regulator:** input power = output power / η, so the loss is P_OUT × (1/η − 1)
  (LM26420, below; worked: 2.4 W at 86.2 % → 384 mW lost, 2.784 W in).
- **A rail through a linear regulator:** input current = output current + I_GND (SBVA027 Equation 1, p. 2, below).
  Its worked example leaves I_GND out, so a non-zero I_GND has **no worked example of its own** (B228); the answer
  says so.
- **Warnings it gives:** SWRA478D p. 21, the same connection measured directly averaged "approximately 10.2 µA" (the
  calculation gives 9.74 µA); p. 3, "A variety of factors will influence the battery life of a Bluetooth Low Energy
  product. Measurements should be performed on hardware in a controlled environment".

### Battery life: build (self-discharge waits)
- **Method:** SWRA478D §6.3.3, Equation 5, p. 24: "Battery Life = Battery Capacity / I_Avg"; the capacity is a cited
  input (the datasheet's figure at the test load and temperature: cold and pulse loads lower it, see the warnings).
- **Worked examples:** Equation 6, p. 24, "assume that the battery capacity is 230 mAh (a common capacity value for a
  CR2032 coin cell battery)": 230 mAh / 9.74 µA, "23613 hrs", "approximately 984 days"; the spreadsheet on p. 24
  gives "23612 Hours", "984 Days" for 0.009741 mA (230 / 9.74 = 23613.96 is cut, not rounded, to 23613; a test
  allows 1 h), and for the day's modes "30 609 Hours", "1 275 Days", "3,49 Years".
- **Self-discharge per year: waits** (B229): no worked example found.
- **Warnings** (SWRA349, read in full): the rated capacity "is typically given for a low, steady state current"
  (p. 4, note 1); with pulsed loads some cells gave only "app. 50% of rated capacity" (p. 4); internal resistance
  rises as the cell is used, the limit about 30 Ω at 30 mA peaks and 60 Ω at 15 mA (p. 6); "At low temperatures it
  probably becomes even more important to use a capacitor since the internal resistance increases with lowering
  temperatures" (p. 9). Appendix A (p. 10–11) sizes a buffer capacitor: 87 µF, recharge 169 ms (B226).

### Regulator heat, linear: build
- **Method:** SBVA027 §2, p. 2: Equation 1, "P_D = (V_IN − V_OUT) × I_OUT + I_GND × V_IN"; Equation 2,
  "T_J = T_A + P_D × θJA"; Equation 3, the two with I_GND left out.
- **Worked example,** p. 2–3: TPS73401, θJA 200 °C/W (TSOT23-5, high-K board) and 65 °C/W (SON-6), T_A +85 °C, T_J
  +125 °C (40 °C to spare), 250 mA: in TSOT23-5 "the designer must either lower the voltage drop across the regulator
  to less than 0.8 V" (40 / (200 × 0.25) = 0.8 V). At a 1.7 V drop, read from its Figure 3, the TSOT23-5 limit is
  "above 115 mA" (the formula gives 117.6 mA: a graph reading, so a test allows the difference).
- **Warnings it gives** (p. 2): θJA is measured on "an industry-standard printed circuit board", which "is not
  thermally representative of an end-user application board"; it is "best suited for making relative thermal
  performance comparisons ... or as a good first estimate".

### Regulator heat, switching: build
- **Method:** LM26420 §8.2.1.2.5 "Calculating Efficiency and Junction Temperature", p. 23–25: η = P_OUT / (P_OUT +
  P_LOSS) (Equations 17–18), so P_LOSS = P_OUT × (1/η − 1); only the losses inside the chip (P_INTERNAL, Equation 34:
  P_LOSS without the inductor's) heat it. §10.3, p. 34, Equation 36: R_θJA = (T_J − T_A) / P_INTERNAL.
- **Worked examples:**
  - LM26420 Table 3, p. 25: V_IN 5 V, V_OUT 1.2 V, I_OUT 2 A, P_OUT 2.4 W, P_LOSS 384 mW, η 86.2 %, P_INTERNAL 304
    mW (P_IND 80 mW in the inductor); §10.3.2, p. 35: shutdown at 165 °C with the oven at 152 °C, "R_θJA = (165 °C −
    152 °C) / 304 mW = 42.8 °C/W" (the four-layer 3 cm × 3 cm demo board); then the hottest ambient for a 125 °C
    junction, 125 °C − 42.8 °C/W × 304 mW = 112.0 °C (Equations 43–44, p. 35: the direction the calculator runs).
  - SNVA951 §9, p. 17 (LMR33630, 24 V to 3.3 V, 3 A, T_A 85 °C, T_J max 125 °C): "An efficiency of about 87% is found
    at an ambient of 25°C ... Reduce this to 85%", "The power dissipation is calculated to be about 1.7 W" (9.9 W ×
    (1/0.85 − 1) = 1.75 W), "correct this power down to about 1.57 W" without the inductor, so θJA at most "about
    25°C/W" ((125 − 85) / 1.57 = 25.5).
- **Warnings it gives:** LM26420 p. 25, "These calculations assume a junction temperature of 25°C. The RDSON values
  are larger due to internal heating"; p. 34, the board's copper, layers and thermal vias "can greatly affect RθJA";
  SNVA951 p. 4, "the efficiency found in most data sheets will be taken at an ambient temperature of 25°C. The
  efficiency at higher temperatures will be somewhat lower", and "In some cases the published efficiency includes the
  losses in the inductor" (p. 3).

### Track width: build, outer layers at any copper weight and inner layers at 2 oz (other inner weights wait)
- **Method:** Brooks and Adam, a fit of IPC-2152's charts (IPC-2152 itself is paid: the SK plan's Q3 a, B221).
  - Outer layers, Equation 3-2, p. 11: "ΔT = 215.3 × C^2 × W^-1.15 × Th^-1.0", one fit for every copper weight
    (Table 3-1, p. 15): C the current in A, W the width and Th the copper thickness in mils (the paper's widths are
    in mils, p. 10, and its calculator works in "mil" and "Amps", p. 33), ΔT the temperature rise in °C.
  - Inner layers, Table 3-1, p. 15 (and Appendix 6, p. 46): one fit per copper weight; 2 oz: constant 300 (300.3 in
    Appendix 6), C^2, W^-1.15, Th^-1.52. Table 3-1's 300 gives the calculator's 33.22 °C on p. 33; Appendix 6's 300.3
    gives 33.26 °C, so SK-T6 uses 300.
- **Worked examples,** p. 33, the authors' own calculator (Figures 6-1 and 6-2): a 100 mil wide, 2 oz trace carrying
  10 A rises **39.97 °C** on an outer layer ("IPC 2152 Air External") and **33.22 °C** on an inner one ("IPC 2152 Air
  Internal"). The fits give exactly these with 2 oz = 2.70 mil (1.35 mil per oz), which the paper doesn't print: we
  worked it out from the 39.97 °C, so the copper thickness is always a cited input of the calculator, never a fixed
  rule. (Our first reading used p. 25's "about 25 degree" for 5 mil at 1 A; that sentence doesn't match its own
  Figure 5-1, so it is only a rough check.)
- **Warnings it gives**, each answer repeats them (the 1 oz one on outer layers only; inner layers get the inner fits'
  own, below):
  - "there is no separate 1 Oz. external data in IPC 2152" (p. 12): its 1 oz curves (Figure 3-6, p. 13) are
    "generated from Equation 3-2", so a 1 oz answer is the fit's extension, not IPC data.
  - The IPC data were taken on polyimide boards; "FR4 has a lower thermal conductivity than does Polyimide" (p. 30),
    and their FR4 run rose 122.9 °C against 94.7 °C (Table 5-1, p. 31); a copper resistivity of 2.1 µΩ·cm instead of
    1.7 gave 122.0 °C. So "Except for material selection (and perhaps changes in resistivity), the IPC curves
    generally represent a 'worst case' scenario" (p. 31): most boards are FR4, so for them the fit may read low.
  - A shorter trace and planes nearby cool it (2" long: 81.5 °C; a plane below: 47.9 °C, Table 5-1, p. 31; "Trace
    Length", p. 26; "Presence of Planes", p. 28).
  - The inner fits: "Fitting the Internal IPC data does not go quite so smoothly"; their constants differ, and the
    authors suspect the differences "reflect a control issue in the study" (p. 13).
  - Skin effect: at 30 MHz the authors' calculator gives "almost 114" °C for p. 33's outer example (p. 34). The fit
    is for a steady current; that a pulsed current heats by its RMS value is our practice note, not the paper's.
  - Narrow traces are steep, and fabrication tolerance matters (Figure 5-2: 5 and 10 mil traces against 4 and 9 mil,
    p. 25–26): "if trace temperature for very narrow traces is a concern, designers might want to be particularly
    conservative in specifying trace widths" (p. 26).
  - "trace current/temperature relationships are too complex to represent with equations or graphs; thermal
    simulation models are required" (abstract, p. 1).
  - Every answer names the method as Brooks and Adam's fit of IPC-2152's charts, and says that IPC-2152 itself may
    give another width (the SK plan's Q3 a).
- **Inner layers at 0.5, 1 and 3 oz: wait** (B225): their constants change with width (Appendix 6, p. 46), and the
  paper prints no worked numbers for them.

### Via current: waits (B224)
No quotable method with a worked example was found. Searched on 2026-11-03: IPC-2152's via data is in the paid
standard; Brooks and Adam's 2015 paper covers traces only (it names "the copper plating in drill holes" as not
addressed, p. 31); the via examples found were calculator web pages reading a chart.

## The layout playbook's sources (SK-T9)
The playbook (`adapters/mcp/src/perfboard_mcp/playbook/layout.md`) cites these, read at their makers' own copies on
2026-11-04 and 2026-11-05. `docs/research/product-to-board.md` §3 first read them, some on mirrors.
- **TI SZZA009** (page numbers as printed: p. 12 and p. 14 are the PDF's pages 16 and 18) §2.3 Board Zoning, p. 12:
  "placing like functions on a board in the same general area, as opposed
  to mixing them together"; "High-speed logic, including micros, are placed close to the power supply, with slower
  components located farther away, and analog components even farther still"; "Locate the microcomputer next to the
  voltage regulator, and the voltage regulator next to where V Batt enters the board"; cables that fold over the
  oscillator "can pick up noise and carry it elsewhere". §2.5 Cables and Connectors, p. 14: "the radiation due to
  cables interconnecting the PCB"; "the conducted path for the return has a very low RF impedance".
- **TI AN-1149 (SNVA021C)**, all p. 2: §2 Feedback, "keeping it away from inductor EMI and other noise sources is the
  more critical of the two"; §3 Filter Capacitors, "as close to the VIN pin of the IC as possible. This will eliminate
  as much trace inductance effects as possible"; §4 Compensation; §5 Traces and Ground Plane, "The inductor, output
  capacitors, and output diode should be as close to each other possible", "switching current loops curl in the same
  direction", and the rules of thumb "15 mils (0.381mm) per Ampere" and "one standard via per 200 mA"; §6 Heat Sinking,
  "the PCB can often be used as the heatsink".
- **TI LM26420 (SNVS579L)** §10.1 Layout Guidelines, p. 32: "The most important consideration is the close coupling of
  the GND connections of the input capacitor and the PGND pin", connected "with at least two through-holes"; "The FB
  pin is a high impedance node"; "making the traces wide increases radiated noise".
- **TI SNVA951** §5, p. 8: "Most of the heat will be dissipated to ambient through the layer that is on the same side
  as the converter"; θJA curves "for a very specific set of conditions". p. 9: "the most effective place for the
  thermal vias is under the DAP". §6, Table 6-1, p. 13: "Avoid crowding together heat producing sources"; "a compromise
  must be found".
- **ST AN2867 Rev 25** §7.1 PCB design guidelines, p. 45: "Mount the crystal as close as possible to the MCU/MPU";
  "Long tracks/paths behave as antennas"; a guard ring "is essential to avoid capturing unwanted noise, which can
  affect oscillation stability"; a dedicated ground plane that "prevents interferences between the oscillator
  components and other application components", "distinct from the application PCB ground plane"; a metallic package:
  "do not connect it to the oscillator ground". (Rev 10 printed this as §5.1, p. 26.)
- **Espressif, ESP32 Hardware Design Guidelines**, "PCB Layout Design", a web page with no page numbers or version
  beyond "latest": https://docs.espressif.com/projects/esp-hardware-design-guidelines/en/latest/esp32/pcb-layout-design.html
  (read 2026-11-04 and 2026-11-05). Section "Positioning a Module on a Base Board": "place the module's on-board PCB
  antenna outside the base board"; "A clearance of at least 15 mm is recommended in all directions." Section "Crystal":
  "The gap should be at least 2.7 mm", "There should be no vias for the clock input and output traces". Section "Power
  Supply": "Add a 10 µF capacitor before the power trace enters the chip", "to ensure a short return path". Section "RF
  Layout on Four-layer PCB": "The RF trace should have a 50 Ω characteristic impedance", "should be routed on the outer
  layer without vias", "at a 135° angle, or with circular arcs", "The ground plane on the adjacent layer needs to be
  complete", and an antenna's extra matching circuit "as close to the antenna as possible", validated "through both
  simulation and real-world testing". Section "Typical Layout Problems and Solutions": a match "reduces reflections to
  the minimum". Its module section's full heading is "General Principles of PCB Layout for Modules (Positioning a Module
  on a Base Board)"; it also says the module "should not be placed in the center of the board with clearance created
  by hollowing out on all four sides". Section "Crystal" also: "Components in series to the crystal trace should be
  placed close to the chip side", and the capacitors "on the two sides of the crystal", "to make sure the ground pad of
  the capacitor is close to that of the crystal"; "Ensure a complete GND plane for the RF, crystal, and chip".
- **u-blox NINA-B4 system integration manual (UBX-19052230 R13)** §2.6.2.1, p. 26–27: "it is important to place the
  module on the edge of the main PCB with the antenna facing outwards"; "A ground plane extending at least 10 mm on
  both sides of the module is recommended"; the keep-out "on all layers"; no tall parts "closer than 10 mm to the
  module antenna"; "a 10 mm clearance between the antenna and the casing". §2.6.1, p. 22: the ground plane "effectively
  becomes part of the antenna" and no smaller than a quarter wavelength, "Quarter wavelength = 3.125 cm" at 2.4 GHz.
  External antennas "do not impose any physical restrictions" (p. 22); NINA-B4x6 "cannot be mounted inside a metal
  enclosure" (p. 26). The research's "a corner works best" came from other modules' manuals on a mirror site;
  NINA-B4's own says an edge.
- **Brooks and Adam** and perfboard's own measurements (the head-to-head, D1c): cited by section in the playbook.

- **ADI Layout for Power Designs #1: Hot Loops (2018)**, Christian Kueck, 24 January 2018, a web page with no page
  numbers: https://www.analog.com/en/resources/technical-articles/layout-for-power-designs-1-hot-loops.html. Its site
  refuses a scripted download, so the user copied its text from a browser and pasted it on 2026-11-05; so it has no file
  or hash here, and **its figures were not seen** (B238): the rules come from the text beside them, and this list is
  the lasting record of what was read. "The most important source of EMI in switch mode regulators is the loop where the
  current is switched"; "AC currents flows through the input capacitor and the switches in the part" (beside Figure 3:
  an LT8611, both switches inside, so this says nothing of a catch diode or external FETs); "proportional to the current
  switched and the area covered"; "a buck circuit operating backwards" (Figure 4); "belongs to both hot loops" (the
  4-switch buck-boost, Figure 5); "has a solid GND plane on the next layer" (one good SEPIC board, Figure 8); inverting
  "is very similar to SEPIC" (Figure 9); the flyback, "We get two main hot loops as in the buck-boost case" (Figure 10).
  Last paragraph: "keep the hot loops as small as possible", "the smallest copper spacing your design rules allow", "the
  shortest and flattest ceramic decoupling capacitor", "There is nothing wrong with using several blocking or decoupling
  capacitors for the hot loop in parallel", "with the larger packages right behind it". The parts of a SEPIC's and an
  inverter's loops aren't in this text: the playbook gives them as our reading, by the difference method.
- **TI AN-1229 (SNVA054C)**, read for what is cited (pp. 2–9 and 12): §3, p. 5: "it is the AC paths that are considered
  critical, whereas the DC paths are not... This is also true for any topology", and find "the 'difference traces'". §4,
  p. 6: "clearly two components need to be acap. These are the input bypass capacitor and also the catch diode"; p. 6–7:
  in a boost "the current into the output capacitor is pulsed"; in a buck-boost or flyback "both the input and the output
  capacitor currents are pulsed" (its buck-boost is the one-switch inverting type, not ADI's 4-switch); p. 7: "place the
  catch diode very close to the IC and connect it directly to the SW pin and GND pins"; p. 8: "the input capacitor and
  catch diode are on the same layer as the IC". §5, p. 9: "the area of the copper around the switching node to be reduced,
  not increased". §6.3, p. 12: thermal vias "(0.3 mm–0.33 mm barrel diameter)", pitch "1 mm–1.2 mm", "Too large a hole can
  cause 'solder wicking' problems", some advise vias "close to, but never directly under"; "very little heat can come out
  this way"; "Overestimating the amount of the copper plane for device cooling is a common mistake, and can lead to
  excessive EMI". It also says a Cuk has no AC trace sections; the playbook doesn't use that.

**Left out, with a note in the playbook:**
- u-blox NINA-B3 and NORA-B1: read only on a mirror site.
