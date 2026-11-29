# Answers to "Check yourself"

## Chapter 0

1. **Geography.** The schematic says which pins connect, but not where the parts sit, how long the connections are,
   which layer they use, how close they run to each other, or what's underneath them. All of that is decided in the
   layout, and much of the board's electrical behaviour (noise, heat, signal quality) comes from exactly those
   things.
2. **A short, wide way home for every current.** Every signal and every supply current has to return to where it
   came from. A solid ground layer gives each one a return path right under its track, which keeps the loops small
   (less noise sent and picked up) and the ground voltage the same everywhere. It also makes routing easier: any
   ground pin is one via away from ground.
3. **Placement (step 7)** decided it. What suffers: when the chip suddenly needs current, it must pull it through
   20 mm of track instead of 1 mm. That track acts like a small inductor (it resists fast changes in current), so the
   chip's supply voltage dips and wobbles during each burst. That can cause errors, noise on other signals, and
   radio emissions that show up in EMC testing (step 15). Routing can't fix it afterwards.
4. Any three of: **Gerber files** (one image per layer: copper, mask, silkscreen, outline), the **drill file** (every
   hole: where and how big), the **BOM** (which parts to buy, how many, exact part numbers), the **CPL /
   pick-and-place file** (where each part goes, rotation, which side).
5. **Less design work and less certification.** The module already contains the radio chip, its crystal, its
   matching parts and a tuned antenna, and it's already certified for radio use. Doing it yourself means designing
   and tuning an antenna and paying for radio certification. Modules cost more per unit, so very high volumes
   sometimes go the other way.
6. **About 350 MHz.** What matters is how fast the signal changes, not how often. Bandwidth ≈ 0.35 ÷ rise time =
   0.35 ÷ 1 ns ≈ 350 MHz. At each edge the board has to carry those high-frequency components cleanly, so tracks,
   return paths and decoupling must be designed for hundreds of MHz even though the signal "only" runs at 1 MHz.
7. **Because the via only touches the layers where the design wants it to.** On every other layer the copper is cut
   back to leave a ring of bare insulator around the hole (the anti-pad), so the copper tube passes through without
   touching. A ground via touches the ground layer and is cut clear of the power layer; a power via is the other
   way round. DRC checks those clearance rings.
8. **Crossings.** Two tracks on one layer can't cross without touching, and almost every real circuit needs
   crossings (the three-houses puzzle). A second layer plus vias lets a track pass under another. Other reasons
   (any two): whole layers for ground and power, so every part is one via away from them; escaping the inner pins of
   dense chips (fan-out); parts on both sides; carrying heat away through thermal vias; and keeping a solid ground
   right under fast signals.
9. **The type, and a counting number.** C14 is a capacitor, U3 a chip (or module), J2 a connector. The number only
   tells parts of the same type apart; it says nothing about value, size, importance or position. For the value
   ("100 nF") or the exact part, look at the schematic or the BOM.
10. **A rule is never broken; a goal is traded off.** Rules: no two parts overlap, everything stays on the board, fixed
    parts don't move, parts stay in their placement area, nothing in a keep-out, edge rules hold. Goals: short
    connections, decoupling capacitors close to their pins (each with a weight). A result that breaks a rule is
    refused and nothing on the board changes.


## Chapter 1

1. **Relative to ground,** almost always: "5 V" means 5 V above the board's 0 V. It matters because voltage is a
   difference: if two parts' grounds differ by 0.3 V, they disagree by 0.3 V about every signal between them.
2. **The lamp goes out.** The loop is broken: current can't leave the battery if it can't come back. The return wire is
   half the circuit.
3. **About 260 Ω.** The resistor gets 3.3 − 2.0 = 1.3 V; R = 1.3 V / 5 mA = 260 Ω. The nearest common value, 270 Ω,
   gives 4.8 mA.
4. **About 0.1 V and 0.2 W.** The track is 30 / 0.3 = 100 squares × 0.5 mΩ = 0.05 Ω. V = 2 A × 0.05 Ω = 0.1 V;
   P = 2² × 0.05 = 0.2 W.
5. **2.6 W against about 0.1 W.** The linear regulator burns (12 − 3.3) V × 0.3 A = 2.61 W. The switcher delivers
   3.3 × 0.3 = 0.99 W and draws 0.99 / 0.9 = 1.1 W, so it loses about 0.11 W.
6. **380 mA.** What goes in comes out: 500 − 120.
7. **3 V, wasting 30 µA.** Vout = 12 × 100 / (300 + 100) = 3 V; I = 12 V / 400 kΩ = 30 µA, always.
8. **Neither.** 1.6 V is between the "0" limit (about 1 V) and the "1" limit (about 2.3 V). The input may read either,
   or flicker. A valid signal must never sit there.
9. **About 3.4 mA, so about 25 days.** Average = (59 min × 0.02 mA + 1 min × 200 mA) / 60 min = 3.35 mA.
   2,000 mAh / 3.35 mA ≈ 600 hours. The one minute of activity dominates: that's where to save.
10. **To switch each sensor's power off when it isn't measuring.** Sensors draw current even when idle, and on a
    solar and battery product every always-on milliamp costs battery life. It also lets the board reset a sensor that
    hangs, by turning its power off and on.

## Chapter 2

1. Changing a capacitor's voltage means moving charge into it, like filling a tank: an instant change would need
   infinite current. Changing an inductor's current means changing its magnetic field, like speeding up a flywheel: an
   instant change would need infinite voltage.
2. **τ = 4.7 ms; about 14 ms to reach 95 %** (three τ).
3. **About 1.6 kHz:** 1 / (2π × 10 kΩ × 10 nF).
4. **10 mV.** Charge = 200 mA × 5 ns = 1 nC; ΔV = 1 nC / 100 nF.
5. **Probably not broken: that's DC-bias loss.** Ceramic X5R/X7R capacitors lose much of their value at a DC voltage
   near their rating. Use a higher voltage rating, a bigger package, or more capacitors, and check the datasheet's
   DC-bias graph.
6. **Roughly 0.2–0.4 V.** 15 mm at 0.5–1 nH/mm is 7.5–15 nH; V = L × 50 mA / 2 ns = L × 25 million A/s.
7. **About 159 Ω at 1 MHz and 1.6 Ω at 100 MHz:** 1 / (2π × f × 1 nF).
8. **About 13 MHz, which is worse.** Total inductance 1.5 nH: f = 1 / (2π × √(1.5 nH × 100 nF)). The capacitor stops
   helping at a lower frequency, and above it its impedance is three times higher than with 0.5 nH.
9. **Because switching off a coil's current makes a large voltage spike** (V = L × dI/dt with a very fast dI/dt). The
   diode lets the current keep flowing and die away gently, so the spike never reaches the transistor.
10. **The edges are fast, not the clock.** Ringing comes from each edge exciting the track's inductance and the input's
    capacitance. Fixes: a small series resistor at the driver (22–33 Ω), shorter tracks (better placement), a solid
    return path under the signal, or a weaker (slower) driver setting.

## Chapter 3

1. **In the plane directly under the track,** following its bends, mostly within a few track-heights of its line,
   because that path has the least inductance.
2. **Spread widely across the plane,** roughly along the straight line between the two ends, by the path of least
   resistance. At DC the track's route doesn't matter to the return.
3. **Because a loop radiates and picks up in proportion to its area.** Half the area: about half the emission and half
   the pickup, at the same current and frequency, and less inductance.
4. **It detours around the slot's end,** so the loop encloses the whole slot: a much bigger antenna. Fixes: route the
   signal so it doesn't cross the slot; shorten or move whatever made the slot; or give the return a bridge (on
   another layer, or a capacitor across the gap if the two sides are different nets).
5. **A ground via right next to it,** so the return current can move between the two ground planes at the same spot as
   the signal moves between layers. Otherwise it wanders off to find a way, and the loop grows.
6. **The reading jumps by about 10 steps.** 2 A × 5 mΩ = 10 mV of ground shift, and each step is 1 mV. It also gets
   noisier as the motor's current changes.
7. **A solid plane gives every signal an unbroken return path right under it.** A split cuts the return of every
   signal that crosses it, making big loops, and its bridge becomes a bottleneck. Placing noisy and quiet circuits in
   different areas of one plane keeps their currents apart without cutting anything.
8. **The board's supply return on battery,** Wi-Fi bursts included: is it within FB1's current rating, and how far does
   GND move against PGND? **The two control wires, SCL and SDA, between the charger and the Wi-Fi chip:** where do their return currents
   go, and do the signals keep their margin with that ground difference?
9. **A power plane carries high-frequency return current just as well,** as long as decoupling capacitors join it to
   ground close to where each signal's current enters and leaves (its vias and its chips), so the return can hop to
   ground there. Without them, the return finds a longer way and the loop grows.
10. **Signal ground** is the circuit's 0 V and its return net. **Chassis ground** is the metal case or shield, joined
    to the board at chosen points to keep outside noise out. **Earth** is the mains plug's protective conductor, for
    safety.

## Chapter 9

1. **Some things are decided by distance, and only the seat sets the distance.** A capacitor 10 mm from its chip has 10 mm of
   copper in the way, however it's drawn. Routing can only connect what placement has already arranged.
2. **Probably because it packed parts so tightly that there was little room for roads.** The wire estimate rewards closeness and
   knows nothing about space for tracks and vias. The runs spread widely, though, so this is our best reading and not a proof.
3. **So it doesn't get stuck in the first dip.** Sometimes the way to a much better layout goes through a slightly worse one, like
   climbing a small hill to reach a deeper valley.
4. **With only 3,000 tries it had no time to use the shaking.** It used them up wandering, with too few left to settle. At 20,000
   tries, on the same board, shaking wins (47.5 against 54.2).
5. **Examples:** pack parts with no room for roads; seat a noisy part next to a sensor; put a part under an antenna; move a capacitor
   far from its chip if that shortens other wires. Anything it isn't told about is free to break.
6. **A rule is never broken; a wish is traded.** Rule: no two parts overlap. Wish: short wires.
7. **Because the error count can't see everything.** The runs with fewer errors had the charger far from its inductor, with the noisy
   wires 53 to 59 mm long against 19 to 36 mm. No score counts that, so "fewer errors" and "better board" aren't the same thing. It
   doesn't turn the miss into a pass either: it only tells you to look further.
8. **Probably how much the wires must cross.** Parts turned so their pins face each other let wires run side by side, like a comb. The
   same rubber band length can be a neat comb or a tangle, and only the tangle needs many vias. That's our best explanation, and it
   hasn't been measured yet.

## Chapter 10

1. **One wire has a solved method (pour water). Each new wire becomes a wall for the next,** so the order matters, and there are far too
   many orders to try.
2. **A took the straight road from edge to edge,** so it cut the board in two, with B's pins on opposite sides, and on one layer B can't
   cross.
3. **A small plated hole joining copper layers: a bridge, or a lift.** It takes space on every layer it passes through, it costs money
   to drill, and it adds a little inductance.
4. **Removing what's blocking a stuck wire, then drawing both again.** The price rises so that wires can rearrange freely early on and
   then have to settle, instead of pushing each other off forever.
5. **Not necessarily.** 208 of the engineer's vias are ground vias, and the engineer also uses the inner layers, which Freerouting isn't
   allowed to here. Freerouting also left 9 connections unfinished. Counting vias can't tell you why they're there.
6. **You can say every connection exists and no checked rule is broken.** You can't say the circuit works: widths may be too thin for the
   current, loops may be big, and returns may be cut, and the check doesn't look at any of that.
7. **Nobody tells it the current.** The job sheet has pins and rules, not what each wire carries, so it uses the width it's given.
8. **Early choices steer everything after them.** A tiny change shifts one track, which changes where the next can go, and so on. By the
   end it's a very different board. It can make things better or worse, so one run proves little.
9. **Any two:** plans the whole board first; routes the most important wires first; works out widths from the current; thinks about
   where the return current goes; moves a part when a road won't fit; looks at the result and asks whether it makes sense.

## Chapter 10b

1. **So that no wire gets the best road just for going first.** Sharing shows which roads everyone wants. Raising the tolls there then
   sends the wires with other good choices elsewhere, round after round.
2. **Fancy isn't automatically better.** Test new ideas against a good simple method, in the open, with rules set beforehand.
3. **It's the company's own showcase, on a board it chose.** Nobody independent has compared it with people's boards. It may well be
   true, and it still needs that test. "98 % automated" also doesn't say how good the board is.
4. **Because real boards are full of exceptions:** odd pads, filled copper, different rules for different wires, pairs of fast wires. Each
   one is small, and there are very many, and you need no errors at all, every time.
5. **An autorouter solves "connect these pins"; a professional solves "make this circuit work".**
6. **There's no single right answer.** A good one names a small first step you could test. For example, for "learns from experience":
   gather 20 open boards, and ask what number separates the ones people admire from the rest.

## Chapter 10c
1. Pour water finds the best road for **one** wire on the board as it is. But every road painted becomes a wall for the
   next one, so the order and the shape of each road decide whether the later ones fit. Trying every order is
   impossible (200 trips: a 375-digit number of orders), so a router uses habits and an effort limit, and what isn't
   done when the limit comes stays unrouted.
2. Painting is slow and every painted road blocks the next. On the rough map the planner can see the whole city at once
   in milliseconds: which streets will be crowded, which trips should take the other floor. Then the painter starts
   each trip already heading the right way, instead of the first trips grabbing the best streets by luck.
3. With a direction per floor, east-west roads gather on one floor and north-south roads on the other, so they cross at
   lifts instead of blocking each other. Without it, nearly every trip chose the same floor and the other stayed empty.
4. No. Two floors give 4 lanes through that gap, and 6 roads need it: no recipe can route that, the problem has no
   answer as placed. Seat the parts further apart or let some roads go round (placement), or add floors (more copper
   layers), so the roads have the lanes they need.
