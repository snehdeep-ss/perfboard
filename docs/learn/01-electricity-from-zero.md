# Chapter 1: Electricity from zero

Everything on a circuit board is about one thing: moving electric charge around on purpose. This chapter builds
the few ideas you need for everything after it: voltage, current, resistance, power, and the two rules every circuit
obeys. You'll use them on every page of this course.

**Contents:** 1. The water picture · 2. Voltage is always "between" · 3. No loop, no current · 4. Ohm's law ·
5. Power and heat · 6. Series, parallel, dividers · 7. Kirchhoff's two rules · 8. Signals: when voltage carries
information · 9. Where the energy comes from · 10. Measuring · 11. Where this lives in perfboard · 12. Check yourself

---

## 1. The water picture (and where it breaks)

Think of wires as pipes full of water. The water is already there; a pump pushes it around.

| Electricity | Water picture | Unit | Everyday numbers on a board |
|---|---|---|---|
| **Charge** | the water itself | coulomb (C) | you rarely use it directly |
| **Voltage** | pressure difference that pushes the water | volt (V) | 3.3 V logic, 5 V USB, 3.7 V a lithium battery |
| **Current** | how much water flows past per second | ampere, amp (A) | a sensor 1 mA, a Wi-Fi burst a few hundred mA, a charger 2 A |
| **Resistance** | how narrow the pipe is | ohm (Ω) | a resistor 10 Ω to 1 MΩ; a short track 0.01 Ω |

1 mA (milliamp) is a thousandth of an amp; 1 µA (microamp) a millionth. 1 kΩ is 1,000 ohms, 1 MΩ a million.

Two facts make the picture work:
- **The pipes are always full.** Electrons are already in every wire. When you close a switch, the push travels at
  nearly the speed of light, so the light comes on at once, even though each electron only drifts along at about a
  millimetre per second. Like a full hose: water comes out of the far end the moment you open the tap.
- **The water goes round and round.** It isn't used up. It comes back to the pump. (Section 3.)

Where the picture breaks: water has weight and inertia that electricity doesn't have in quite the same way, and the
energy in electricity actually travels in the electric and magnetic fields around the wires, not inside the copper.
For now that doesn't matter. In chapter 2 (capacitors and inductors) and chapter 12 (fast signals) it starts to.

**Direction, a historical accident:** we draw current flowing from + to −. Electrons actually move the other way,
because Benjamin Franklin guessed the sign before anyone knew electrons existed. Engineers keep Franklin's direction
("conventional current") and it never causes a problem. Just don't be surprised.

## 2. Voltage is always "between" two points

A voltage is never a property of one point. It's a difference, like height: "how high is this hill?" means "how
much higher than something else", usually sea level.

On a board the "sea level" is **ground** (GND): a net we agree to call 0 V. When someone says "this pin is at
3.3 V", they mean "3.3 V higher than ground". A battery's "3.7 V" means its + end is 3.7 V above its − end.

Why this matters right away: if two parts disagree about where ground is, they disagree about every voltage. A chip
whose ground sits 0.2 V higher than its neighbour's (because a large current flows through the copper between them)
sees every signal from that neighbour 0.2 V lower. Chapter 3 is about keeping everyone's ground the same.

## 3. No loop, no current

Current only flows around a **closed loop**: out of the source, through the load, and back to the source. Cut the
loop anywhere and the flow stops everywhere in it at once. That's all a switch is: a deliberate cut.

```
      +  ┌─────────── wire ───────────┐
   battery                          lamp
      −  └────── wire (the return) ───┘
```

The second wire, the **return**, is half the circuit. Beginners draw the "important" wire and forget the return; on
a board the return is usually the ground copper, and it's just as important. Every milliamp that leaves a chip's
supply pin comes back through its ground pin. Hold that thought: chapter 3 builds the whole topic of grounding on it.

## 4. Ohm's law: the one formula you'll use daily

For a resistor, the current is proportional to the voltage across it:

> **V = I × R** (volts = amps × ohms)

Rearrange it as you need: I = V / R, R = V / I. Three examples from real boards:

**An LED on One-Air-Max.** The blue LED (LED2) is driven by a pin of the Wi-Fi chip through R71, a 210 Ω resistor.
The pin gives 3.3 V; a blue LED drops about 3.0 V across itself when lit (its datasheet gives the exact figure).
What's left for the resistor is 3.3 − 3.0 = 0.3 V, so the current is I = 0.3 V / 210 Ω ≈ 1.4 mA. That's dim but
visible, and kind to a battery. Change R71 to 100 Ω and the LED gets about twice the current and twice as bright.

**A copper track.** Copper is a very good conductor but not a perfect one. Standard board copper (35 µm thick, sold as
"1 oz") has about 0.5 mΩ for every square of track. A square means "as long as it is wide", whatever the size. A
track 0.2 mm wide and 50 mm long is 250 squares, so about 0.12 Ω. At 1 A that's 0.12 V lost in the copper, almost 4 %
of a 3.3 V supply, before the current even reaches the chip. That's why power tracks are wide (chapter 4).

**A pull-up resistor.** Many signals idle at 3.3 V through a 10 kΩ resistor and get pulled to ground by a switch or
a chip. While pulled low, the resistor carries 3.3 V / 10 kΩ = 0.33 mA. Small, but on a battery device it never
sleeps.

## 5. Power and heat

Current pushed through a resistance turns energy into heat. The rate is power, in watts (W):

> **P = V × I**, and for a resistor also **P = I² × R** and **P = V² / R**

- The 0.12 Ω track at 1 A: P = 1² × 0.12 = 0.12 W, spread along 50 mm: warm, fine.
- A small resistor (size 0402, 1.0 × 0.5 mm) is typically rated 1/16 W (62.5 mW). Put 3.3 V across 100 Ω and it must
  burn 3.3² / 100 = 0.11 W: almost twice its rating. It will get very hot and drift or fail. Every part has a power
  limit, and checking it is part of a design review.

**The big example: making 3.3 V from 5 V.** A chip needs 0.5 A at 3.3 V (1.65 W of useful power).
- A **linear regulator** works like a tap that's partly closed: it drops the extra 1.7 V across itself and burns it.
  Loss: 1.7 V × 0.5 A = 0.85 W of heat in a small package. Hot, and on a battery that energy is simply wasted.
- A **switching regulator** (a buck converter) chops the input on and off very fast and smooths it with an inductor
  and capacitors (chapter 2). Typically about 90 % efficient: it draws about 1.83 W and loses only about 0.18 W.

One-Air-Max uses switching regulators: U2 (a TPS62902) makes the board's 3.3 V through a 1 µH inductor, L3, right
next to it. Switchers are efficient but noisy, which is why their placement matters so much (chapters 9 and 11).

## 6. Series, parallel, and the voltage divider

- **Series** (one after another): the same current through each; resistances add. 1 kΩ + 2 kΩ = 3 kΩ.
- **Parallel** (side by side): the same voltage across each; currents add, and the total resistance is smaller than
  the smallest one. Two 1 kΩ in parallel make 500 Ω. Two identical tracks side by side carry twice the current.

The most useful circuit in electronics is two resistors in series, the **voltage divider**:

```
   Vin ──[ R1 ]──┬──[ R2 ]── GND
                 │
                Vout = Vin × R2 / (R1 + R2)
```

Engineers use it everywhere:
- **Reading a battery.** A lithium cell goes up to 4.2 V, but a chip's analog input may only accept up to about 3 V.
  Two 100 kΩ resistors halve it: 4.2 V becomes 2.1 V, safe to measure.
- **Setting a regulator's output.** Most adjustable regulators compare a fraction of their output, taken from a
  divider, with an internal reference (often around 0.6–0.8 V) and adjust until they match. The two resistor values
  set the output voltage.

The hidden cost: a divider always conducts. The battery divider above draws 4.2 V / 200 kΩ = 21 µA, day and night.
Over a year that's about 184 mAh, a good fraction of a small battery. On a battery product, every always-on current
gets a budget. That's the kind of trade-off engineers make all day.

## 7. Kirchhoff's two rules

Two rules hold in every circuit ever built. They're just "charge isn't created or lost" and "height is height".

1. **The current rule (junctions):** at any junction (a **node**), the current flowing in equals the current flowing
   out. Pipes joining: water in = water out. If 300 mA enters a node and 100 mA leaves through one branch, 200 mA
   leaves through the others. No exceptions.
2. **The voltage rule (loops):** go around any closed loop adding up the voltage rises and drops, and you get zero.
   Walk around a hilly trail and come back to the start: you're at the same height you began at.

These two rules plus Ohm's law solve any circuit made of resistors. Circuit simulators (SPICE) are at heart these
rules written out for every node and solved together.

On a board, a **net** is a node: one connected piece of copper, one voltage (ignoring the copper's own small
resistance). Every pad and track on the net `+3V3` is the same node. That's why the netlist, the list of nets, is
the real content of a schematic.

## 8. Signals: when a voltage carries information

So far voltages powered things. Most nets on a board **carry information** instead: the voltage changes over time,
and the pattern is the message.

- **DC** (direct current): steady, like a battery. **AC** (alternating current): goes up and down, like mains power
  (50 or 60 times a second) or audio (20 to 20,000 times a second).
- **Digital signals** switch between two levels. With 3.3 V logic, a typical input reads anything below about 1 V as
  "0" and anything above about 2.3 V as "1". In between is a no-man's-land the signal must cross quickly. Those
  margins are why a little noise doesn't matter, and why too much does.
- **Analog signals** use every level: a microphone, a temperature sensor, the tube amplifier on ecc83. Every bit of
  noise lands in the result, which is why analog circuits want quiet grounds (chapter 3).

**How often vs how fast.** A clock may tick 1 million times a second, but each switch from 0 to 1 might take only
1 nanosecond. As chapter 0 said, the board sees the speed of each switch (about 350 MHz for a 1 ns edge), not the
tick rate. That's where the next chapter starts.

## 9. Where the energy comes from

| Source | Voltage | How much | Notes |
|---|---|---|---|
| USB (classic) | 5 V | 0.5–0.9 A | what every port gives without asking |
| USB-C | 5 V | 1.5 A or 3 A | the cable's CC pins tell the device how much it may draw |
| USB-C Power Delivery | 5–20 V (up to 48 V) | up to 5 A | negotiated by a protocol chip |
| Lithium-ion cell (e.g. 18650) | 4.2 V full, about 3.6–3.7 V typical, cut off near 3.0 V | 2,500–3,500 mAh | about 11 Wh |
| Coin cell (CR2032) | 3 V | about 220 mAh | a few mA at most |
| Solar panel (small) | varies with light | tens to hundreds of mA | needs a charger that tracks the best operating point |

**mAh vs Wh.** A battery's capacity in mAh says how many milliamps it can deliver for an hour. Multiply by its
voltage to get energy in watt-hours: 3,000 mAh × 3.7 V ≈ 11 Wh. To estimate battery life, add up the average current
of everything on the board and divide: 3,000 mAh at an average 30 mA lasts about 100 hours. Battery products are
designed by squeezing that average down, mostly by keeping things off.

**One-Air-Max's power tree** (from the board's own parts and nets):

```mermaid
flowchart LR
  SOLAR[solar panel] --> CHG["charger U5<br/>(buck-boost, inductor L1)"]
  CHG <--> BAT["battery: three 18650 cells<br/>in series, about 11 V"]
  BAT --> V5["5 V converter U6<br/>(steps the battery down)"]
  USB[USB-C 5 V] --> MUX["power switch U7<br/>picks USB or battery"]
  V5 --> MUX
  MUX --> REG["3.3 V converter U2<br/>(inductor L3)"]
  REG --> WIFI["Wi-Fi module U1<br/>and the logic"]
  REG --> LS["six load switches<br/>U13–U18"] --> SENS[sensors, powered<br/>only when needed]
```

Read it like a water system: sources, a storage tank (the battery), pumps that change pressure (the converters),
valves (the power switch and the load switches). The battery holder (BAT1) takes three cells in series, so the pack
gives about 11 V (12.6 V full); a protection chip (U4) watches each cell, and U6 steps the pack down to 5 V. The six load switches let the Wi-Fi chip turn each sensor's power
on only while it's measuring: exactly the "keep things off" strategy from above. A tiny timer chip (U3) wakes the
system up on a schedule.

## 10. Measuring

- A **multimeter** measures voltage **across** something (one probe on each side; it barely disturbs the circuit),
  current **through** something (you must break the loop and put the meter in it, like a water meter in a pipe), and
  resistance (with the power off).
- An **oscilloscope** draws voltage against time, so you can see a signal's shape: its edges, its ringing, its
  noise. Chapter 2 onwards is mostly about things you can only see on a scope.
- Measuring small currents on battery products needs special tools (current probes, "power profilers"), because a
  device that sleeps at 5 µA and bursts to 300 mA spans a range of 60,000 to 1.

---

## 11. Where this lives in perfboard

- **Nets are nodes.** perfboard's board model keeps every net with the pads on it (`model::Board`'s compressed net
  lists). Each net is one voltage, as in section 7.
- **What a net is for.** The analysis library (`src/perfboard/analysis/`, D1-T9) works out each net's role from the
  parts on it: ground, power, or signal. That's how perfboard finds which capacitor decouples which chip.
- **Copper resistance and heat** (sections 4 and 5) aren't modelled yet. Voltage drop along power copper ("IR drop")
  and heat are planned for M5, so an AI can ask "will this track carry 2 A?" and get a number, not a guess.
- **Power budgets** (section 9) belong to the harness, the AI's front end (M8a): it adds up each part's current from
  its datasheet before the board exists.

## 12. Check yourself

Answers in [answers.md](answers.md#chapter-1).

1. A pin "is at 5 V". 5 V relative to what? Why does it matter which?
2. You cut the ground wire to a lamp but leave the + wire connected. What happens, and why?
3. A red LED drops 2.0 V. You drive it from 3.3 V and want 5 mA. What resistor do you need?
4. A 0.3 mm wide, 30 mm long track of standard copper carries 2 A. Roughly how much voltage does it lose, and how much
   power turns into heat?
5. A board needs 3.3 V at 0.3 A from a 12 V supply. Compare the heat from a linear regulator and from a switcher that
   is 90 % efficient.
6. 500 mA flows into a node. Two branches leave it; one carries 120 mA. What does the other carry?
7. A divider of 300 kΩ (top) and 100 kΩ (bottom) is connected to 12 V. What's the output, and how much current does
   it waste?
8. A 3.3 V logic input sees 1.6 V. Is that a 0 or a 1?
9. A device sleeps at 20 µA for 59 minutes and runs at 200 mA for 1 minute every hour. What's its average current, and
   roughly how long does a 2,000 mAh battery last?
10. Why does One-Air-Max put six load switches in front of its sensors?

**Hands-on (10 minutes):** open `third_party/kicad/demos/openair-max/One-Air-Max.kicad_pcb` in a text editor and
search for `"R71"`. In that footprint's pads, find the two net names (`/LED` and `Net-(LED2-A)`). Then search for
`/LED` and see where else it goes (pad 11 of U1, the Wi-Fi module). You've just traced a circuit from a board file:
chip pin → resistor → LED → ground. Work out the LED current again with a different LED voltage (2.8 V) and see how
much it changes.

---

**Next:** [Chapter 2, Parts that hate sudden change](02-parts-that-care-about-time.md): capacitors, inductors,
impedance, and why fast edges change everything.
