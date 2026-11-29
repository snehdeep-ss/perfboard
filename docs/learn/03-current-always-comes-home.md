# Chapter 3: Current always comes home

Most mystery problems on boards ("it's noisy", "it fails the radio test", "it works on the bench but not in the box") have the same
cause: some current came home by a road nobody planned. This chapter is about planning that road. If you keep one idea from the whole
course, keep this one.

**Contents:** 1. Every trip is a round trip · 2. Where the way home runs · 3. Why loops matter · 4. The ground plane · 5. What breaks the
way home · 6. Sharing the way home · 7. Three ways to build a ground · 8. A real board: One-Air-Max's two grounds · 9. Other kinds of
ground · 10. Where this lives in perfboard · 11. Check yourself

---

## 1. Every trip is a round trip

> **Every current flows in a loop, and comes back to where it started.**

Think of a bus route. A bus that leaves the depot has to get back to the depot. When a chip sends a signal down a track to another chip,
the same current has to come back. When a converter sends 1 amp to the Wi-Fi module, 1 amp comes back to the converter.

**"Ground" is simply the name of the road home.** Beginners picture it as a drain where current disappears. It isn't. Engineers think of
it as **half of every circuit on the board, shared by all of them**. Everything below follows from that.

## 2. Where the way home runs

Here's the surprise: **the way home isn't the shortest path. It's the easiest one, and "easiest" depends on how fast the current is
changing.**

**Slow current** (steady, or up to tens of kHz) is like a crowd crossing a wide park. People spread out and take many paths between the
two gates. Slow current does the same: it takes every path, and more of it goes where the copper resists least.

**Fast current** (from roughly 100 kHz up, which covers every digital edge) is different. Chapter 2 said copper acts like a flywheel, and
flywheels hate fast change. The easiest road for fast current is the one that makes **the smallest possible loop** with the outgoing
wire. That road runs **directly underneath the wire**, following every bend, like a shadow following a person.

![The return current under a track](images/ch3-return-spread.png)

*How the return current spreads, seen in the ground layer across from the track. With ground 0.1 mm below (One-Air-Max's bottom layer),
half of it stays within 0.1 mm of the track's line. With ground 0.84 mm away it spreads about eight times wider, and the loop gets bigger.*

So your loop has a size you can control: the track's length times its height above the ground layer. Thin boards with ground right next to
the signals make tiny loops. That's why layer order is chosen with care (chapter 8).

## 3. Why loops matter

**A loop of current is a little radio station.** It's an antenna and an ear at once.

- **It shouts.** A loop carrying fast current sends out radio waves. A bigger loop shouts louder: double the area, double the noise. Faster current shouts much louder too. The
  legal tests for radio noise (chapter 13) measure exactly this, and most boards fail because of a few big loops.
- **It listens.** A loop picks up nearby noise (a phone, a motor, a power converter) in proportion to its area. A big loop around a
  sensitive input turns all of that into false readings.
- **It's a flywheel.** A bigger loop has more inductance, and fast current through it makes voltage spikes (chapter 2).

So the whole art of grounding is one rule: **keep every loop small**, especially loops with fast or large currents, and loops around
sensitive inputs.

## 4. The ground plane

A **ground plane** is a whole copper layer connected to ground. It's the most useful single thing in board design. Picture a floor of solid
concrete under the whole town: wherever a road goes on the floor above, there's a way home right below it. Nobody has to plan each one. The
current finds its own shadow.

Without one, ground is only a track, and every signal's way home has to follow that one track wherever it goes. Loops get as big as the board.
Old two-layer boards with ground tracks are where "mysterious noise" lives.

Here's One-Air-Max's layer order. F.Cu is KiCad's name for the front copper, B.Cu the back, and In1 and In2 the inner layers. The core is
the thick middle sheet.

```
F.Cu    top signals (18 parts)      ─┐ 0.1 mm to the 3.3 V layer
In1.Cu  3.3 V and 5 V copper        ─┘
        core 0.84 mm
In2.Cu  ground (GND and PGND)       ─┐ 0.1 mm to the bottom
B.Cu    bottom signals (192 parts)  ─┘
```

- **The bottom layer**, with almost all the parts, sits 0.1 mm above ground. Tiny loops. Good.
- **The top layer** sits 0.1 mm above the **3.3 V** layer, not ground. That's fine for fast signals, as long as capacitors join that layer to
  ground near where the signal's current enters and leaves. The return flows in the 3.3 V copper, then hops to ground through the nearest
  capacitor. The two inner layers also act as a tank, but a tiny one, about 300 times smaller than one 100 nF capacitor, so the capacitors do the real work.

## 5. What breaks the way home

A plane only helps where it's unbroken under the track.

**A slot is a closed bridge.** Tracks running inside a ground layer leave gaps around them. To a signal on the next layer, that gap is a cut.
The return can't jump it, so it detours around the end, like traffic when a bridge is closed:

![A return current forced around a slot](images/ch3-slot-detour.png)

*The loop now encloses the whole slot. One careless track across a long slot can be the biggest antenna on the board.*

So: never route a fast signal across a gap in the layer below it. Keep tracks inside a ground layer short. Watch for rows of vias whose
clearance rings join up into one long slot.

**Changing floors.** When a signal goes through a via to another layer, it now runs over a different plane, so its return has to change floors
as well, at the same spot. If both planes are ground, a **ground via right beside the signal via** is the stairway. If one is a power plane, a
capacitor nearby does the job. With neither, the return wanders off to find a way, and the loop grows. That's one reason 208 of One-Air-Max's 410
vias are ground vias.

**Connectors.** Twenty signals and one ground pin means twenty returns squeezing through one door: one big shared loop. Good connectors put a
ground next to every fast signal.

## 6. Sharing the way home

Think of a house with old plumbing. Someone runs a bath, and the kitchen tap drops. They share a pipe, so one's flow changes the other's pressure.

Ground copper is the same. A current through it makes a small voltage across it, so **anyone else using that copper as their "0 volts" sees it
move**. There are two versions.

**The slow version.** A motor draws 1 A, and its return flows through 10 mΩ of copper that a sensor also uses as ground. That's 10 mV of shift. A converter turns the sensor's voltage into a number. With 4,096 steps (that's what 12-bit means) across 3.3 V, each step is 0.8 mV, so the reading jumps by about 12 steps whenever the motor runs. The sensor is fine. Its idea of zero
moved.

**The fast version, called ground bounce.** A chip's ground pin and via have about 2 nH. When 100 mA returns within 1 ns, the chip's own ground
jumps by 2 nH × 100 mA / 1 ns = 0.2 V. Every output that should sit at 0 is at 0.2 V for a moment. With many outputs switching together, you get
false bits.

**The fix isn't to separate the grounds. It's to control where currents flow, and that means placement.** Put the converter, the motor driver, the
power input and their capacitors together in one corner, with tight loops among themselves. Keep the sensitive parts and the radio somewhere else.
Their returns then stay in their own part of one shared plane. Seating does the separation that cutting copper only pretends to do.

## 7. Three ways to build a ground

1. **Star: every house has its own pipe,** all meeting at one point. Nobody shares, so it's good for slow circuits like audio. But the long wires act
   as flywheels and antennas at high speed, so it falls apart there. You'll still see it in amplifiers. Our small ecc83 tube amplifier does what many
   simple two-layer boards do instead: one big ground area on its bottom layer.
2. **One solid plane, with noisy and quiet parts seated apart.** The modern default for almost every digital and mixed board. Simple, and hard to get
   badly wrong.
3. **Split planes,** with "analog ground" and "digital ground" (or "power ground" and "signal ground") joined at one point. Sometimes needed, for very
   sensitive measurements or for safety. Often harmful: every signal that crosses the split has its way home cut (section 5), and the joining point
   becomes a bottleneck. Most experienced engineers say: don't split unless you can name exactly which current you're keeping out.

## 8. A real board: One-Air-Max's two grounds

One-Air-Max uses the third way, and that's useful, because you can see the choice and question it. It has **GND** (77 parts) and **PGND**, "power ground"
(42 parts). They share the inner ground layer, with a gap between them, and meet at exactly one part: **FB1**, a ferrite bead (chapter 2).

![One-Air-Max's ground layer: GND, PGND and the bridge](images/ch3-two-grounds.png)

*PGND takes the upper-right corner, with the charger U5 and the 5 V converter U6, and a strip down the right edge. The rectangle at the bottom right is the
battery's negative side. Everything else is GND. FB1 sits on the border, like a toll gate.*

**What the designer wants.** The charger and the 5 V converter switch hard and fast. Their noisy currents stay in the PGND corner, and the bead stops fast
noise from spreading to GND, where the Wi-Fi radio and sensors live. That's sensible.

**What it costs. Follow the current, as section 1 says:**
- **On battery,** the 5 V converter (on PGND) feeds the parts on GND. So the whole board's supply current, Wi-Fi bursts included, has to come home **through
  FB1**. During a burst, GND and PGND aren't quite the same voltage.
- **Signals cross the gap.** The charger (PGND) is controlled by the Wi-Fi chip (GND) over two wires, SCL and SDA. Each edge's return current must get across
  too, and FB1 is the only way. The two chips also disagree about "0 volts" by whatever is across FB1 at that moment.
- **On USB,** the socket's ground is on GND, so that current stays on GND. A different power source is a different way home, and each has to be checked.

**The questions a reviewer would ask:**
- How much current crosses FB1 at the worst moment? Is that within its rating?
- How far does GND move against PGND? Do the SCL and SDA signals still work with that shift?
- Would one solid plane, with the power parts in their corner, do the same job with fewer risks?

None of these has a one-word answer, and experts disagree about split grounds. Learning to ask them is exactly the skill.

## 9. Other kinds of ground

The word means several things. Keep them apart:
- **Signal ground (GND):** the board's 0 volts and the road home. This chapter's subject.
- **Chassis ground, or shield:** a metal case or connector shell, joined to the board at chosen points, often near connectors, to keep outside noise out.
- **Earth:** the third pin of a mains plug, for safety. Only on mains-powered products.
- **Isolated grounds:** two circuits with no copper between them, linked by a transformer or a light-based coupler, for safety or to break unwanted loops.

---

## 10. Where this lives in perfboard

- **Finding the grounds.** The analysis library gives each net a role from the parts and pins on it (`analysis/NetRoles.*`), so perfboard knows which nets are
  grounds and which are power.
- **Seating.** "Keep noisy parts together, away from quiet ones" is what placement areas and the decoupling score push towards. A score for "keep the power loop
  tight and away from the radio" is planned (M6).
- **Checking the way home** is planned for M5: signals crossing a gap, loop areas, voltage drops. KiCad's checker measures distances, not ways home. So "this
  signal's return is cut by a slot" is something perfboard can offer that today's tools mostly leave to human reviewers.

## 11. Check yourself

Answers in [answers.md](answers.md#chapter-3).

1. A track carries a 50 MHz clock across a solid ground plane, with a few bends. Where does its return current flow?
2. Same track, but carrying a steady 10 mA (DC). Where does the return flow now?
3. Why does halving a loop's area matter for EMC (radio noise)?
4. A fast signal's track crosses a 20 mm long slot in the plane below. What happens to its return current, and what are two fixes?
5. A signal goes from the top layer to the bottom layer on a board whose two inner planes are both ground. What should sit next to its via, and why?
6. A motor draws 2 A through 5 mΩ of ground copper that a temperature sensor also uses. The sensor's converter has 1 mV steps. What happens to the reading when the
   motor starts?
7. Why do many experts prefer one solid ground plane over split analog and digital grounds?
8. On One-Air-Max, name two things that must cross FB1, and one question you'd ask about each.
9. One-Air-Max's top-layer signals run over the 3.3 V plane, not ground. Why can that still work, and what does it depend on?
10. What's the difference between signal ground, chassis ground and earth?

**Hands-on (10 minutes):** look at the labelled picture in section 8. Then open chapter 0's four layer pictures and find the corner where the charger sits. On which
layers do you see the noisy switching copper (the solar `SW1` and `SW2` pours, on the top and bottom)? Now imagine the Wi-Fi chip's two control wires leaving that corner
to the left. Trace, in your head, where their return current has to go. You've just done a return-path review.

---

**Next:** Chapter 4, Current in copper (planned). Or jump ahead to [Chapter 9, Placement](09-placement.md).
