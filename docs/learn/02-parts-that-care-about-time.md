# Chapter 2: Parts that hate sudden change

A resistor doesn't care about time. Push on it and the same current flows, now or a moment from now.

Two other parts care a lot, and they're easy to picture:

| Part | Think of | What it hates |
|---|---|---|
| **Capacitor** | A small water tank on a side branch of the pipe | A sudden change in voltage (pressure) |
| **Inductor** | A heavy flywheel, or the water in a long pipe | A sudden change in current (flow) |

That's the whole chapter, really. Hold on to the tank and the flywheel, and everything below follows from them. Every number
here has a plain story beside it, so you can skip the sums the first time through.

**Contents:** 1. The capacitor: a small tank · 2. Filling takes time · 3. Real capacitors have flaws · 4. The tank by the tap ·
5. The inductor: a flywheel · 6. Every wire is a small flywheel · 7. How hard is it to wiggle? · 8. Fast edges · 9. Ringing ·
10. Where this lives in perfboard · 11. Check yourself

---

## 1. The capacitor: a small tank

A capacitor is two metal plates with a thin insulator between them. Nothing flows through it. Charge piles up on one side and
leaves the other.

Picture a tank connected to the side of a water pipe:
- When the pressure rises, the tank fills.
- When the pressure drops, the tank gives water back.
- So it **smooths the pressure**, and it can give a sudden burst faster than the pump far away.

Three facts come out of this picture:

- **Its voltage can't jump.** You can't fill a tank instantly. That's its whole job on a board: holding the voltage steady
  through short bumps.
- **Steady voltage, no current.** A full tank at steady pressure takes no more water. We say a capacitor "blocks DC".
- **Faster change, more current.** Slam the pressure up and water rushes in. Change it slowly and only a trickle flows.

**How big is the tank?** Capacitance is measured in farads, and real parts are tiny fractions of one. **pF** is a picofarad, a
millionth of a millionth. **nF** is a nanofarad, a thousand times bigger. **µF** is a microfarad, a thousand times bigger again. Think
of a cup, a bath and a swimming pool. 100 nF is the same as 0.1 µF, and you'll see it everywhere.

> **The numbers, if you want them:** the charge it holds is Q = C × V. The current is I = C × (how fast V changes). The energy
> is ½ × C × V². A 100 nF capacitor at 3.3 V holds about 0.5 µJ: tiny, but delivered within nanoseconds, right where it's needed.

## 2. Filling takes time

Fill a bath through a thin tap. At first water rushes in. As the bath fills, the pressure pushing water in falls, so it slows.
The resistor is the tap, and the capacitor is the bath. Together they make this curve, which you'll see everywhere:

![The charging curve](images/ch2-rc-charge.png)

The time it takes depends on both, multiplied. We call that the **time constant**, τ = R × C (τ is the Greek letter tau). After one τ it's 63 % of the way,
after three it's 95 %, and after five you can call it done.

**Example:** 10 kΩ with 100 nF gives 1 millisecond. So it's about 95 % charged after 3 ms.

**Where you'll meet it:**
- **A delayed start.** A resistor and capacitor on a chip's reset pin hold it in reset for a few milliseconds while the power
  settles.
- **A low-pass filter.** Slow changes get through. Fast wiggles get swallowed by the tank before they arrive. The speed where this
  starts is the **corner frequency**: f = 1 / (2π × R × C). 1 kΩ with 100 nF gives about 1.6 kHz.
- **Why signals aren't instant.** Every pin is a tiny tank, and every driver a thin tap (section 8).

## 3. Real capacitors have flaws

**The label can lie.** A ceramic capacitor marked 10 µF, 6.3 V, in a small package, can lose half its value or more at 3.3 V. It's like a suitcase
that shrinks as you fill it. That's normal, and it isn't a fault. Engineers read the datasheet's graph (the "DC bias
characteristic"), and pick a bigger package or a higher voltage rating.

**Different materials, different jobs:**
- **C0G (also called NP0):** rock steady, but only small values. Used for timing and filters.
- **X7R, X5R:** large values in tiny parts, but they shrink as above. Used for almost everything else.
- **Electrolytic, tantalum, polymer:** big values for storing lots of charge, with more losses.

**Don't run it near its limit.** One-Air-Max's capacitors on the battery side are marked 50 V or 25 V, because its three-cell
battery reaches 12.6 V. A part run close to its rating ages faster.

**Every tank has a narrow neck.** A real capacitor also has a little resistance (**ESR**), and a little of the flywheel effect from
section 5 (**ESL**, about 0.3–1 nH for small ceramic parts, and more with its pads and vias). The neck limits how fast water can leave. Section 7 shows
why that matters.

**A real board tells the story.** One-Air-Max has 73 capacitors. 32 are 100 nF, mostly right at the chips. 19 are 10 or 22 µF,
mostly near the power converters. 49 of the 73 are the tiny 0402 size (1.0 × 0.5 mm).

## 4. The tank by the tap

Imagine a house where everyone turns on the taps at the same second. A chip is like that. At every clock tick, thousands of tiny
switches flip at once, and it gulps current for a few billionths of a second.

The power supply can't help in time. It's centimetres away, behind copper that resists fast changes (section 6), and it reacts in
millionths of a second. That's far too slow. So we put a small tank right at the chip's power pin. It's called a **decoupling
capacitor**.

**How much does the voltage dip?** The chip pulls an extra 100 mA for 10 ns from a 100 nF tank. The charge is 100 mA × 10 ns =
1 nC, and the dip is 1 nC / 100 nF = **10 mV**. On a 3.3 V chip, that's nothing. With a tank ten times smaller it's 100 mV, and
with no tank nearby it's much worse.

**It's a relay.** The small tank answers first. Bigger 10–22 µF tanks refill the small ones over the next microseconds. The
regulator refills those. Smallest and closest first, biggest and furthest last, like buckets passed down a line to a fire. That's
why One-Air-Max has 100 nF beside every chip, and bigger ones near the converters.

## 5. The inductor: a flywheel

An inductor is a coil of wire. Current through it builds a magnetic field, and the field stores energy. How heavy the flywheel is, we
call its **inductance**. How heavy the flywheel is, we
call its **inductance**.

Picture a heavy flywheel. It's hard to start and hard to stop. Or the water in a long pipe: slam a tap shut and the moving water
bangs the pipe. That bang is called **water hammer**, and an inductor does the same thing with voltage.

- **Its current can't jump.** You can't stop a flywheel instantly.
- **Steady current, no voltage.** A flywheel at steady speed needs no push.
- **Faster change, bigger voltage.** Trying to stop it suddenly takes a huge force.

> **The numbers, if you want them:** V = L × (how fast I changes). L is in henries, and real parts are nH to mH. The energy is
> ½ × L × I².

**It can fill up.** A coil's core can only hold so much magnetism. Above its **saturation current**, the inductance collapses and
the current shoots up. Every power inductor has this limit, and a design must stay under it.

**Where you'll meet them:**
- **Switching regulators.** Think of pushing a child on a swing: short pushes, smooth motion. The converter switches its input on
  and off, and the inductor turns that into a smooth current. On One-Air-Max, the 3.3 V converter U2 uses L3 (1 µH), and the
  charger U5 uses L1 (1 µH).
- **Ferrite beads.** A rough patch of road that only fast things feel. Slow current passes easily, while fast noise turns into a
  little heat. One-Air-Max's FB1 (600 Ω at 100 MHz) joins its two grounds, and chapter 3 looks at why.
- **The kick.** Switch off a relay coil or a motor, and it tries to keep the current flowing, making a spike of hundreds of volts
  that kills the transistor. A diode across the coil (a **flyback diode**) gives the current a safe way to die away.

## 6. Every wire is a small flywheel

This is the idea that turns hobby boards into engineering. **Any piece of copper behaves a little like an inductor**, not just
coils. Think of a long, heavy hose: the water inside has to be pushed into motion before anything comes out of the far end.

A rule of thumb: a thin track has about 0.5–1 nH per millimetre. It's less when the track runs right over a ground layer, because the
return current underneath cancels part of its field (chapter 3). It's less when the track runs right over a ground layer, because the
return current underneath cancels part of its field (chapter 3).

Now the most useful sum on a board. A decoupling capacitor sits 10 mm from its chip, so there's about 10 nH of track between them.
The chip's gulp rises by 100 mA in 1 ns:

> V = 10 nH × (100 mA / 1 ns) = **1 volt**

Up to about one whole volt of dip, on a 3.3 V chip, from 10 mm of thin track with no ground close by. With ground right underneath it's
much less, though still real. The tank was big enough, but the hose was too long.

That's why the capacitor must be millimetres away, why its connections should be short and wide, and why its ground goes straight
down a via. And it's why **placement decides this**: no routing can remove distance that was chosen when the part got its seat.

## 7. How hard is it to wiggle?

Resistance is how hard it is to push a steady current. **Impedance** (Z, in ohms) asks the same question for a signal that wiggles
back and forth at some speed. The speed is its frequency, f.

Use the pictures:
- **A tank is easy to wiggle fast.** Quick little sloshes go in and out with no trouble. But push steadily and it fills up and
  stops. So: **fast is easy, slow is hard.**
- **A flywheel is hard to wiggle fast.** It won't reverse quickly, but once it's turning at a steady speed it needs no push at all. So:
  **fast is hard, slow is easy.**
- **A resistor doesn't care.**

| Part | Impedance | Slow signal | Fast signal |
|---|---|---|---|
| Resistor | R | R | R |
| Capacitor | 1 / (2π × f × C) | very high | very low |
| Inductor | 2π × f × L | very low | very high |

A 100 nF capacitor is about 1,600 Ω at 1 kHz, 1.6 Ω at 1 MHz and 0.016 Ω at 100 MHz. And 10 nH of track is 0.06 Ω at 1 MHz and
6.3 Ω at 100 MHz.

**Now the surprise.** Remember the tank's narrow neck? A real capacitor is a tank with a little flywheel in its neck. At slow
speeds the tank wins. At very fast speeds the neck wins, and your capacitor **stops acting like a capacitor**:

![A real capacitor against frequency](images/ch2-cap-impedance.png)

*Lower is better. A 100 nF ceramic with 0.5 nH of ESL (blue) is at its best near 22 MHz, and acts like a coil above that. A 10 µF
part (green) is at its best near 1.6 MHz. Together they stay low over a wide range. The dashed line is what a perfect 100 nF
would do. The best point is called the **self-resonant frequency**.*

**What this means in practice:**
- **Use more than one size.** Big tanks for slow gulps, small ones for fast gulps.
- **Your wiring is part of the neck.** Long tracks to a capacitor make it worse than its datasheet says.
- **Very fast chips need more:** the layers of the board itself act as a tank, and so do tiny capacitors inside the chip's package.

## 8. Fast edges

Here's a thing that surprises people. A board's clock might be slow, at 8 MHz. But what matters is how quickly each signal switches
from low to high: its **edge**. A 1 ns edge contains frequencies up to about 350 MHz, whatever the clock is.

Think of a door. You might open it once an hour, but if you slam it, the whole house shakes. It's the slam that matters, not how
often you do it.

At those speeds, things nobody drew in the schematic start to matter. Together they're called **parasitics**:

- **Every pin is a tiny tank**, of a few pF. Filling 10 pF up to 3.3 V in 1 ns takes 33 mA for that instant. Every edge on every pin
  is a small gulp, and the decoupling capacitors supply it.
- **Every track is a small flywheel** (section 6), so those gulps make voltage spikes along the copper.
- **Neighbouring tracks leak into each other,** like voices through a thin wall. A fast edge on one track puts a small copy on the
  next. It's called **crosstalk**. Space and a solid ground underneath keep it small (chapter 12).

So the rule of fast boards: **design for how fast the edge is, not how fast the clock is.**

## 9. Ringing

Flick a ruler held over the edge of a table. It wobbles for a while before it settles. That's a flywheel and a spring trading energy
back and forth. A coil and a tank do the same thing:

> f = 1 / (2π × √(L × C))

On a board, it's called **ringing**. A fast edge overshoots, swings back too low, and wobbles a few times before settling. A track
is a small flywheel, and the input it drives is a small tank, so any fast signal can ring.

**Why it matters:** an overshoot above a chip's limit can damage it. A wobble that crosses the on/off line twice looks like two
signals instead of one.

**The fixes:** shorter connections, a small resistor at the driver (22–33 Ω is typical) to act as a damper, or proper termination
(chapter 12). Power wiring can ring as well, which is why power designers look at the whole curve from section 7, not just "enough
capacitance".

---

## 10. Where this lives in perfboard

- **Finding the tanks.** Our analysis library works out which capacitor serves which chip pin (`analysis/Decoupling.*`). It looks for
  a small capacitor between a power net and ground, and pairs it with a chip on both nets. Each pair says why it was made, so an AI
  can correct a wrong guess.
- **Pulling them close.** The placement search adds each pair's distance to its score, so it keeps the tank by the tap: section 6
  turned into a number it can reduce.
- **Next:** distance is a stand-in. What really matters is the loop's area: chip to capacitor to ground and back. Measuring that from
  real copper is planned for M5.

## 11. Check yourself

Answers in [answers.md](answers.md#chapter-2).

1. Why is a capacitor's voltage hard to change quickly, and an inductor's current?
2. A 4.7 kΩ resistor charges a 1 µF capacitor. What's τ, and how long until it's at about 95 %?
3. What's the corner frequency of a low-pass filter with 10 kΩ and 10 nF?
4. A chip pulls an extra 200 mA for 5 ns from its 100 nF decoupling capacitor. How far does the supply dip?
5. Your 10 µF, 6.3 V ceramic capacitor measures only 4 µF on a 5 V rail. Is it broken? What would you change?
6. A decoupling capacitor connects to its chip through 15 mm of thin track. The chip's current rises by 50 mA in 2 ns. Roughly how big
   a voltage spike does the track produce?
7. What's the impedance of a 1 nF capacitor at 1 MHz and at 100 MHz (ignoring ESL)?
8. A 100 nF capacitor with 0.5 nH of ESL is mounted with another 1 nH of pads and vias. Where is its self-resonance now, and is that
   better or worse?
9. Why does a relay coil need a diode across it?
10. A board's clock is only 8 MHz but its signals ring and cause errors. What's the likely cause, and two fixes?

**Hands-on (10 minutes):** open One-Air-Max's board file in a text editor and find U2 (the 3.3 V converter). Note its position (`(at x
y)` just after the footprint's name). Then find L3 and a few capacitors on `+3V3` (search `"+3V3"`; the pads' footprints tell you which
parts). How far is L3 from U2? How far are the nearest capacitors? A designer placed those parts within millimetres on purpose.
[Chapter 9](09-placement.md) shows what happens when they aren't.

---

**Next:** [Chapter 3, Current always comes home](03-current-always-comes-home.md): every current is a round trip.
