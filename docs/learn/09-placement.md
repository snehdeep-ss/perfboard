# Chapter 9: Placement, or seating the guests

Placement means deciding where each part sits on the board and which way it faces. No wires yet, only seats.

Think of a wedding. Before anyone eats, someone draws the seating plan. Friends who talk all night sit together.
Grandma sits near the door. The loud uncle sits far from the sleeping baby. If the plan is bad, no waiter can fix
the evening. The same is true of a board: once parts are in bad seats, no amount of clever wiring saves it.

**Contents:** 1. Rubber bands · 2. Why the seats decide so much · 3. What a good seat means · 4. Why a computer can't
try everything · 5. Shake the jar · 6. Rules and wishes · 7. The exam problem: three true stories · 8. How an engineer
does it · 9. An AI and a search, working together · 10. Where this lives in perfboard · 11. Where you could help ·
12. Check yourself

You can run everything in sections 4 and 5 yourself, in about 25 seconds, with nothing to install:

```bash
python3 docs/learn/examples/tiny_placer.py
```

---

## 1. Rubber bands

Before there are any wires, a design tool shows each missing connection as a straight line, like a rubber band between
two pins. People call this the **ratsnest**, because that's what it looks like.

Here is a tiny made-up board: 25 parts, 40 connections. We seat the parts at random on the left. On the right, our
tiny program has spent 3,000 tries moving them around.

![Rubber bands before and after a search](images/ch9-rubber-bands.png)

*The numbers are the total length of rubber band. We built this puzzle from a perfect answer, so we know the best
possible is 40. After 3,000 tries the program got to 62: much better than 122, and still not perfect.*

**The one idea:** shorter rubber bands usually mean an easier board and a better circuit. It's not the only thing that
matters (section 7 shows how it fools us), but it's the first thing everyone looks at.

## 2. Why the seats decide so much

**The water tank by the tap.** A chip gulps current in tiny bursts. So we put a small capacitor right next to its power
pin: a little water tank beside the tap, for when the chip suddenly drinks (chapter 2). A tank across the room is
useless, because the water can't get there in time.

Chapter 2 worked it out: 10 mm of thin wire between the tank and the chip, with no ground close by, can dip the supply by
up to about 1 volt, on a chip that runs on 3.3 V. No routing can remove that distance, because it was decided when you chose
the seat.

**A real number.** On One-Air-Max, an air quality board in our examples, we start with the parts in a heap off the
board. Added together, the 2 capacitor pairs our score measures are 128 mm from their pins. After placement they're about 8 mm
together, so about 4 mm each.

## 3. What a good seat means

An engineer has a list of wishes in their head. Here it is in everyday words, with what our software can see today.

| The wish | The everyday picture | On a real board | Does our score see it? |
|---|---|---|---|
| Fixed things stay | The front door is where it is | A USB socket must meet the hole in the case | Yes: fixed parts don't move |
| Talkers sit together | Friends at one table | A chip and the parts it talks to | Yes: the wire estimate |
| Tank by the tap | Water beside the tap | A decoupling capacitor by a chip's pin | Yes: its distance |
| Room for roads | Lanes in a car park | Space between parts for tracks | Partly: one gap for every part |
| Noisy away from quiet | No steel mill beside a hospital | A power converter away from a sensor | No: only hand-drawn areas |
| Kitchen triangle | Stove, sink and fridge close together | A charger, its inductor and its capacitors | No: planned for later |
| Singer by the window | A voice needs open air | An antenna at the edge, no copper under it | Only as a no-go area |
| Hot things apart | Don't stack the ovens | A regulator that runs warm | No: planned for later |

Notice how many of the most important wishes the score can't see. Remember this for section 7.

## 4. Why a computer can't try everything

Computers are fast, so why not try every seating plan and keep the best?

Because the number of plans is beyond anything. Our tiny board has only 25 parts and 25 seats:

```
Trying every layout of 5 x 5: 1.55e+25 of them.
At a million tries a second that takes 4.9e+11 years.
```

That's 490 billion years. The universe is about 14 billion years old.

One-Air-Max places 191 parts. Just the ways to put 191 parts in 191 seats, without even turning them, is a number with
**355 digits**. Picture a padlock with 355 dials.

So nobody can try everything. Every placement tool is really a way of searching cleverly through a tiny corner of the
possibilities.

## 5. Shake the jar

Fill a jar with rice. It settles with gaps. Shake it and the grains drop into the gaps. Shake it gently at the end and
it settles tighter still. Nobody tells each grain where to go.

The search works the same way. It's called **simulated annealing**, after how a blacksmith heats metal and lets it cool
slowly. Here is the whole method:

1. Start with any seating.
2. Swap two parts.
3. Did the score get better? Keep the swap.
4. Did it get worse? **Sometimes keep it anyway.** Often at first, rarely later.
5. Go to 2, many thousands of times.

These are the first ten tries of a real run. The score is the rubber band length, so lower is better:

```
try  1: swap A and U, score 122 -> 132  worse, undo
try  2: swap M and V, score 122 -> 114  better, keep
try  3: swap G and N, score 114 -> 120  worse, undo
try  4: swap Q and H, score 114 -> 116  worse, undo
try  5: swap P and R, score 114 -> 117  worse, undo
try  6: swap H and V, score 114 -> 123  worse, undo
try  7: swap O and J, score 114 -> 116  worse, undo
try  8: swap N and R, score 114 -> 112  better, keep
try  9: swap U and D, score 112 -> 122  worse, undo
try 10: swap X and J, score 112 -> 102  better, keep
```

**Why ever keep a worse layout?** Think of a hiker in fog who only ever walks downhill. They stop in the first dip they
reach, even if the real valley is one small hill away. Sometimes you have to climb a little to get lower later.

Here is a real run on a bigger board. The blue line never accepts a worse layout. The red one shakes first, then
settles. Watch red go up and down, then pass blue. This run shows one of the widest gaps of 20 starts. The average gap is the
one in the table below. This run shows one of the widest gaps of 20 starts. The average gap is the
one in the table below.

![Score over time, with and without shaking](images/ch9-score-over-time.png)

**Does shaking always win? No, and it's worth seeing that.** We ran each method from 20 different starts:

| Board | Tries | Best possible | Never accept worse (average) | Shake, then settle (average) |
|---|---|---|---|---|
| 3 × 3 | 300 | 12 | 13.2 | 13.7 |
| 5 × 5 | 3,000 | 40 | 56.0 | 56.0 |
| 5 × 5 | 20,000 | 40 | 54.2 | 47.5 |
| 7 × 7 | 20,000 | 84 | 141.3 | 122.5 |

Three lessons:
- **On a small puzzle, shaking doesn't help.** There's nothing much to get stuck on.
- **Shaking needs enough tries.** With too few, it uses them up wandering, and has too few left to settle.
- **Neither reaches the best on the 7 × 7.** A search gives you a good answer, not the perfect one.

**The real thing.** perfboard's search uses the same idea, moving one part at a time (shift it, turn it, or switch its side),
with a much richer score, at close to a million tries a second on one processor core (0.965 million on One-Air-Max). It runs 8 searches at once from different random starts
and keeps the best. On One-Air-Max that takes about 12 seconds. Give it the same starting number (the "seed") and you
get the same placement, byte for byte.

## 6. Rules and wishes

Think of a car. A seat belt is a **rule**: you don't trade it away for anything. A nice view is a **wish**: you'd like
it, and you'll give it up for a shorter drive.

- **Rules:** no two parts overlap, everything stays on the board, fixed parts don't move. The search never breaks these.
  A hand move can, and it shows up in the counts.
- **Wishes** get points in the score, and can be traded: short wires, capacitors close to their pins. Each has a weight
  you can turn up or down.

## 7. The exam problem: three true stories

Set an exam that only tests spelling, and students will write short, correctly spelled, boring essays. **A search
gives you exactly what you score, and nothing else.** This is the biggest idea in this chapter, and it's where most of
our real work has gone.

### The wrapping paper

Our score can't afford to work out real wires a million times a second. So it uses a quick estimate. Imagine wrapping
the pins of one connection in the smallest possible box, and adding the box's width and height. That's the estimate. Its
long name is **HPWL**, half-perimeter wire length.

![The estimate and the real wire](images/ch9-wrapping-paper.png)

It's cheap, and it's usually close enough. But it has no idea whether two wires must cross, or whether there's room for
them. Hold that thought.

### Story 1: pins go through the floor

The search once put small parts on the bottom of the board, right on top of the metal legs of big knobs mounted on the
top. Why? It had learned that a top part and a bottom part can't collide. That's true for their bodies, but a metal leg
goes all the way through the board.

Our founder spotted this by looking at a picture and asking why the copper seemed to overlap. KiCad's checker then
confirmed dozens of errors, 8 of them shorts. The fix: a drilled hole now blocks both sides.

**The lesson:** the score didn't know about legs, so it happily broke them. A human eye found what the number missed.

### Story 2: the car park

Our search packed parts as tightly as it could, for short wires. Then Freerouting, the program that draws the wires,
left more connections unfinished, and we think it ran out of room.

Picture a car park. Our search parks every car as close to the door as possible. An engineer leaves lanes.

![A packed car park and one with lanes](images/ch9-car-park.png)

Here's what happened on One-Air-Max, all drawn by the same Freerouting:

| Placement | Wire estimate | Not connected | Vias | Real track |
|---|---|---|---|---|
| The engineer's | 3,306 mm | 9 of 492 | 130 | 4,435 mm |
| Our first search, packed tight (3 runs) | 2,314–2,429 mm | 5, 11, 20 (middle: 11) | 174–189 | 3,847–4,073 mm |
| Our search, 1 mm between parts (3 runs) | 3,316–3,413 mm | 2, 8, 15 (middle: 8) | 227–247 | 5,161–5,527 mm |

A **via** is a little bridge between copper layers (chapter 10). Fewer is usually better.

Read the table slowly, because it holds a puzzle:

- **Packing won the estimate, and didn't win the board.** Its middle run connected 2 fewer wires than the engineer's seating,
  though one run connected 4 more.
- **Lanes may have helped a little.** With 1 mm of room the middle run connects 1 more wire (8 against 9 left over). That passed
  our bar by the least it could. The runs spread from 2 to 15, and a 0.5 mm gap did worse than none, so it could be luck.
- **The puzzle:** in the last row, the wire estimate is about the same as the engineer's. Yet we need nearly twice the
  vias. Same rubber band length, so why so many more bridges?

**Our best explanation, not yet measured:** the engineer turns and orders parts so that wires don't have to cross. Two
seatings can have the same rubber band length, where one is a neat comb and the other is a tangle. Our score can't tell
them apart. Teaching it to see this is planned work (milestone M6: a rough map of where roads get crowded).

### Story 3: the bare strips

This one is from this week. We wrote a playbook of engineering rules for the AI, and tested it: 3 runs with it and 3
without, on One-Air-Max. It lost on the rule we'd set before the runs: 50 errors against 26.

So we looked at every error. All of the difference came from one small spot. The engineer drew two bare strips on
the board's top, where the green coating (the **solder mask**) is left off. They run along two thick tracks between the
charger chip U5 and its inductor L1. Bare copper of two different wires under one opening can get shorted by solder, so
the checker flags every such pair.

![The engineer's copper against the router's, around the strips](images/ch9-strips.png)

*Pink is a gap in the coating. Red is top copper, blue is bottom copper. On the left, the engineer's two thick tracks run
neatly under the strips, and nothing else goes there. On the right, thin wires and vias cross them. The router can't see
the pink at all.*

Now the twist. The errors go with the charger sitting near its inductor, usually though not always. And near is where
the engineer put it. The two wires between them are among the noisiest on the board, so you want them short:

| Where the charger ended up | Errors from the mask | The noisy wires' length |
|---|---|---|
| Near its inductor (4 runs) | 22 to 46 | 19 to 36 mm |
| Far away (2 runs) | 12 | 53 to 59 mm |
| The engineer's board | 11 (none on the strips) | 27 mm, and much wider |

So the two runs that seated the charger far away got the better checker score, with those noisy wires about twice as long as
the engineer's. We think that's worse for noise, but nothing has measured it, and these are track lengths only. **The checker
counts errors and can't see noise, so it may be rewarding the wrong thing.**

Seating near doesn't excuse it, though. One run without the playbook also sat near, connected everything, and got down to 22 by
moving small parts off the strips. Two playbook runs said they didn't try or couldn't clear them. We still count that test as
a miss: two of the three playbook runs left connections unfinished, and they took longer and cost more. A good explanation
isn't a pass.

## 8. How an engineer does it

The search makes a million blind tries. An engineer makes perhaps fifty, each with a reason. Roughly, in order:

1. **Fixed things first.** Connectors, buttons, mounting holes, the antenna. The case decides these.
2. **Draw rooms.** A power corner here, the radio by this edge, sensors over there. City planning before any buildings.
3. **Keep families together.** Each chip with its helpers: capacitors, its inductor, its crystal.
4. **Turn parts so pins face their friends.** Now wires run side by side without crossing. This is the comb from story 2.
5. **Leave roads.** Think about where the wires will run, and keep those channels open.
6. **Try it, and go back.** Sketch the hard wires, see what doesn't fit, move parts, repeat.

Here's that thinking on a real board, from chapter 0:

![One-Air-Max's parts, by function](images/one-air-max-parts-map.png)

*The brain is on the left, the charger and its coil are together at the top right, and the sensors' power switches sit
together at the bottom left. Each family has its room.*

| | The search | The engineer |
|---|---|---|
| Tries | Millions | Dozens |
| Knows why | No, only the score | Yes, the reason for each part |
| Tires or forgets | No | Yes |
| Sees what wasn't counted | No | Often |
| Repeatable | Exactly | No |

Neither is enough alone. That's why perfboard's idea isn't "a smarter search" or "a smarter AI", but the two together.

## 9. An AI and a search, working together

We tested this. We gave the same AI (Claude) a board, once with only simple tools (look, move a part, check), and once
with our search and router as well. Three runs each, the middle result shown:

| One-Air-Max | AI with simple tools | AI with our engine |
|---|---|---|
| Wire estimate | 3,413 mm | **2,375 mm** |
| Connected by the same router | 93.1 % | **97.4 %** |
| Vias | 243 | **139** |
| Rule errors | 79 | **39** |
| Cost | $2.33 | **$0.23** |

A clear win on the middle numbers, with limits. One simple-tools run did reach 100 % connected, with 247 vias, and the same
router gave 95.5 to 98.8 % on almost the same placement. On the mixer it was mixed: shorter wires and cheaper, but 106 vias
against 96, and 1 error against 0.

Then we added the playbook, and tested with and without it, all with the full tools:

| | The mixer, after one revision | One-Air-Max |
|---|---|---|
| Our rule, set before the runs | Passed | **Missed** |
| Connected | 100 % / 100 % | 99.8 % / 100 % |
| Rule errors | 0 / 0 | 50 / 26 |
| Vias | 75 / 84 | 180 / 176 |

*With the playbook / without it, the middle of 3 runs each.*

Three runs is few, and the mixer's pass came from a revision written after that same board's runs. We chose to keep the playbook
anyway, knowing it's one pass and one miss. We plan to measure it again once a score can see those noisy wires.

---

## 10. Where this lives in perfboard

- **The search:** `src/perfboard/solvers/` (the annealer, and the legaliser that clears any overlaps at the end).
- **The score:** `src/perfboard/model/`: the wire estimate, overlaps, what's outside the board.
- **What the board means:** `src/perfboard/analysis/` works out which capacitor serves which chip.
- **The playbook:** `adapters/mcp/src/perfboard_mcp/playbook/layout.md`: each rule with its reason and source.
- **The plan's words:** M5, M6 and M7 are the next stages of our plan.
- **The plan's words:** M5, M6 and M7 are the next stages of our plan.
- **Coming:** M5 adds checks for noise loops. M6 adds "can this be routed?" to the score, and keep-together groups.

## 11. Where you could help

You don't need to write engine code. Story 1 was found by someone looking at a picture and asking a question.

**With your eyes:**
- Open a run's picture beside the engineer's. What looks wrong? Write it down in plain words. Each answer is a thing our
  score doesn't count yet.
- Sort a board's parts into families and rooms, by hand. Compare with what the search did.

**With small experiments:** `tiny_placer.py` is about 115 lines. Try these:
- Add a penalty for rubber bands that cross, and see whether layouts get neater.
- Find the best SHAKE for a 7 × 7 board. We tried 0 to 4, and 2 came out best. Is that true for 9 × 9?

**A real research question:** can we find a quick number, worked out before routing, that predicts how many vias a
placement will need? Today we can't explain why two seatings with the same estimate need 130 and 240 vias. Whoever
explains that improves everything downstream.

## 12. Check yourself

Answers in [answers.md](answers.md#chapter-9).

1. In your own words, why can't good wiring rescue a bad seating?
2. Our search's first placement beat the engineer's on the wire estimate and still connected fewer wires. Why?
3. Why does the search sometimes keep a change that made things worse?
4. In the table in section 5, why did shaking make no difference on the 5 × 5 board at 3,000 tries?
5. A search scores only wire length. Name two bad things it might happily do.
6. What's the difference between a rule and a wish? Give one example of each.
7. In story 3, why isn't it enough to say "the runs with fewer errors are the better boards"?
8. Two placements have the same wire estimate, but one needs twice the vias. What might be different about them?

**Hands-on (15 minutes):** run `tiny_placer.py`, then open it and change `SHAKE = 2.0` to `SHAKE = 0`. Run it again.
Then set `SIZE = 3` and `TRIES = 30`, and look at the layout it prints. Can you beat it by hand? Next, change one wire in `make_puzzle`
so the puzzle has no perfect answer, and see what the search does.

---

**Next:** [Chapter 10, Routing](10-routing.md): now that the guests are seated, we paint the roads.
