# Chapter 10: Routing, or painting the roads

The guests are seated (chapter 9). Now every rubber band must become a real copper wire, called a **track**. That's
routing.

Think of a road crew in a finished town. Every house is already built and can't move. The crew must connect every pair
of houses that need a road, on a few floors, without any two roads touching. Some roads are lanes, some must be
motorways. When two roads have to cross, somebody builds a bridge.

**Contents:** 1. The rules of the road · 2. Why bridges exist · 3. One wire is easy: pour water · 4. Many wires:
whoever goes first · 5. "Please move your car" · 6. Bridge or detour? · 7. Meet Freerouting · 8. The crew doesn't know
what the road is for · 9. Why our results can look worse than Freerouting's · 10. A spell checker isn't an editor ·
11. How a professional routes · 12. Where this lives in perfboard · 13. Where you could help · 14. Check yourself

You can run sections 3 to 6 yourself, in a second, with nothing to install:

```bash
python3 docs/learn/examples/tiny_router.py
```

---

## 1. The rules of the road

There are only three things to know, and all three cost space.

- **Width.** A wider track carries more current, like a wider pipe. Too thin and it heats up.
- **Gap.** Copper of two different wires must not touch, and the factory needs a safe distance between them.
- **Via.** A small plated hole that takes a wire from one copper layer to another: a bridge, or a lift between floors of
  a car park. It costs space on every floor it passes through.

Here are One-Air-Max's real rules, drawn to scale: tracks 0.25 mm wide, gaps 0.1 mm, vias 0.8 mm across. In a 1 mm lane
between two parts, this is everything that fits:

![What fits in a 1 mm lane](images/ch10-road-room.png)

Two tracks, or one via. That's all. Now you can feel why seating matters: leave no lane, and there's no road.

## 2. Why bridges exist

There's an old puzzle: connect three houses to water, power and gas, with no pipes crossing, on a flat sheet of paper.
Try it. It can't be done. You can draw eight of the nine pipes, and the last one always has to cross.

Circuits are like that. Many connections simply can't be drawn on one flat layer, however clever you are. So boards have
two or more layers, and vias to move between them.

## 3. One wire is easy: pour water

How does a computer find one road around obstacles? It pretends to pour water at the start. The water spreads one square
at a time, and it can't pass a wall. Write down how far it has come in each square:

```
 1  2  3  #  9 10 11
 0  1  2  #  8  9 10
 1  2  3  #  7  8  9
 2  3  4  5  6  7  8
```

`0` is the start. `#` is a wall. To get the road, start at the finish and walk back along falling numbers:

```
 .  .  .  #  .  .  .
 S  .  .  #  *  *  G
 *  .  .  #  *  .  .
 *  *  *  *  *  .  .
```

That's it. C. Y. Lee published this in **1961**, and it finds a shortest road whenever one exists. Connecting one wire is
a solved problem.

## 4. Many wires: whoever goes first

Now route two wires, on one layer. A runs from left to right. B runs from top to bottom. Same board, same wires. The only
thing that changes is who goes first.

**A goes first.** It takes the straight road, edge to edge. B has nowhere to go:

```
A: routed, 6 squares.
B: no way through. It stays unrouted.

 .  .  .  .  .  .  .
 .  .  .  B  .  .  .
 A  a  a  a  a  a  A
 .  .  .  B  .  .  .
 .  .  .  .  .  .  .
```

**B goes first.** It's short, and A simply goes around it. Everyone is connected:

```
B: routed, 2 squares.
A: routed, 10 squares.

 a  a  a  a  a  .  .
 a  .  .  B  a  .  .
 A  .  .  b  a  a  A
 .  .  .  B  .  .  .
 .  .  .  .  .  .  .
```

**This is the whole difficulty of routing.** Each wire is easy. But every wire you draw becomes a wall for the next, and
the order changes everything. It's like the first car in a car park parking across two spaces: nothing looks wrong until
car 400 can't get in.

One-Air-Max has 492 connections. The number of possible orders has **1,113 digits**. Nobody is ever going to try them all.
Scientists have even proved that a simplified version of it belongs to a famous family of hard problems (Szymanski, 1985).
Nobody knows a quick way to solve those perfectly. So every router is a mix of good habits and hope.

## 5. "Please move your car"

The obvious trick: when a wire is stuck, remove whatever is blocking it, draw the stuck wire, then draw the removed one
again somewhere else. This is called **rip-up and retry**.

The danger is two wires fighting forever, each pushing the other off. So routers put a price on it. Freerouting works in
rounds, called **passes**. Ripping up someone else's track costs 100 in round 1, 200 in round 2, 300 in round 3, and so on
(that's literally its code: starting price × pass number). Early on it's cheap to rearrange. Later, it has to settle down.
It keeps going until things stop improving, or until it reaches a limit we set.

## 6. Bridge or detour?

A router picks between roads by price. A step of track costs a little. A via costs more. So going around or going under
is simply whichever is cheaper. Same board, two prices:

**A via costs 1.** B goes under A, with 2 vias and 2 squares of wire:

```
Top layer
.  .  .  .  .  .  .
.  .  .  B  .  .  .
.  a  a  a  a  a  .
.  .  .  B  .  .  .
.  .  .  .  .  .  .

Bottom layer
.  .  .  .  .  .  .
.  .  .  V  .  .  .
.  .  .  b  .  .  .
.  .  .  V  .  .  .
.  .  .  .  .  .  .
```

**A via costs 5.** Now going around is cheaper, with 0 vias and 8 squares of wire:

```
Top layer
.  .  .  .  .  .  .
b  b  b  B  .  .  .
b  a  a  a  a  a  .
b  b  b  B  .  .  .
.  .  .  .  .  .  .
```

*`V` is a via, `a` and `b` are the two wires.*

Notice what isn't in this choice: whether B carries a fragile signal or a big current. The router only knows prices.

## 7. Meet Freerouting

**Freerouting** is the road crew we hire. It's free and open source. One person, Alfons Wirtz, started it in 2004, and
published the code in 2014. A team has kept it going since. Its source today is 591 Java files, about 5 MB, with
roots going back more than 20 years.

**How we use it.** We hand it a job sheet (a **DSN** file): the parts, the pins, the wires wanted, the rules. It comes back
with a list of roads (a **session** file), and we add those to the board. It runs in a box with no network, so it can't
send a board anywhere.

**A story about stopwatches.** We noticed the same job sheet gave different results: on a busy machine, anywhere from 5
to 17 wires left unconnected. Some of its steps stop after one second by the clock, so a slow moment changed everything
that came after. That's a disaster for us: we can't measure an improvement if the ruler moves. So we changed our copy to
count work instead of seconds. Now the same job sheet gives the same roads, busy or quiet (tested on one laptop).

**An important thing to hold on to:** when this chapter was written, **perfboard had no router of its own.** Every track
on every board in our tests was drawn by Freerouting. Since milestone M7 it has one, Loom: chapter
[10c](10c-how-loom-works.md) walks through it.

## 8. The crew doesn't know what the road is for

Here's the same mixer board, seated the same way, routed by a person and by Freerouting. This is only its bottom layer.
Blue is copper, and black is where copper was removed.

![The engineer's routing against Freerouting's](images/ch10-engineer-vs-router.png)

*Left, each channel is one planned shape. Right, the wires hop off this layer and back through vias (the little rings).*

| Same seating | Who routed | Not connected | Vias | Track |
|---|---|---|---|---|
| The mixer | The engineer | 0 | 29 | 1,959 mm |
| | Freerouting | 5 of 200 | 69 | 2,461 mm |
| One-Air-Max | The engineer | 0 | 410 | 3,704 mm |
| | Freerouting | 9 of 492 | 130 | 4,435 mm |

Look at One-Air-Max's vias. The engineer has *more*. That isn't sloppiness. 208 of them are ground vias, joining ground pins
and copper areas to the ground layer (chapter 3), and the engineer also runs wires on the inner layers, which Freerouting
isn't allowed to use here. So "fewer vias" isn't always better. The number can't tell you why a via is there.

The clearest example is what Freerouting does with a thick road. Between the charger and its inductor on One-Air-Max, the
charger's current switches on and off, fast. The engineer made those two tracks **1 mm** wide. In all six of our recent runs,
Freerouting made them mostly **0.25 mm**.

![The engineer's thick tracks against the router's thin ones](images/ch9-strips.png)

Why? Because the job sheet doesn't tell it. It knows pins and rules, not what the wire carries. It doesn't know about:
- how much current flows, so it can't choose a width;
- which wires are noisy or fragile, so it can't keep them apart;
- where the return current will go (chapter 3);
- which wires matter most, so it can't route those first.

An ambulance route and a garden path are the same thing to it.

## 9. Why our results can look worse than Freerouting's

If you've seen Freerouting do better than our results, there are real reasons. It's the same crew each time. What changes
is what we hand it.

**Reason 1: we give it stricter rules.** A truly untouched run isn't the answer. On the mixer it didn't finish in 10 minutes.
With the copper fills emptied, it left 6 wires unconnected and 538 errors. So we tuned what we hand it, and then kept
tightening. On the mixer, with the engineer's seating:

| What we gave Freerouting | Not connected | Other errors | Vias | Track |
|---|---|---|---|---|
| Our first settings: the board's minimum sizes, no copper fills, no thin necks, no tidy-up | 0 | 0 | 52 | 2,828 mm |
| Also a road area 0.2 mm smaller at the board's edge | 1 | 1 | 65 | 2,695 mm |
| Also 5 µm more on every gap (7 µm in all) | 5 | 1 | 69 | 2,461 mm |

So our own earlier, looser settings connected everything on this board, and the stricter ones didn't. We kept them because
of other boards: an early run of ours on One-Air-Max left 2 shorts and tracks too close to the edge. An unfinished wire shows
up honestly, and you can act on it. A clearance error was silent.

On One-Air-Max we also close the two inner layers to wires, because the engineer marked them as power layers. Open, Freerouting
connected 99.4 % on the engineer's seats. Closed, it was 96.7 % at that time. That's the biggest single cost we've measured on
that board, and the choice is still open (B158). We also stop it narrowing tracks near pins, because that broke the width rule.

**Reason 2: routes are chaotic.** That last row adds 5 µm, less than a tenth of a human hair. On the mixer it cost 4 connections.
On One-Air-Max the same change *helped*, from 96.7 % to 98.2 %, and it also took the count of solder mask errors (chapter 9, story 3)
from 12 to 46. The crew's early choices steer everything after them, so a tiny change gives a very different town. Never trust
one run.

**Reason 3: we leave out its tidy-up.** Freerouting has a clean-up step, the optimizer. It's on by default, and we keep it off. On the
mixer it saved 7 of 52 vias, for 91 more seconds. It also skips any board that isn't fully connected, so it wouldn't change those
results.

**Reason 4: our seating makes the job harder.** This isn't Freerouting at all. Chapter 9's car park table shows it: about 240 vias
against 130, and up to a quarter more track.

**So, in plain words.** On the hard board, with the same Freerouting, our seating leaves 8 wires unconnected and the engineer's seating
9. That's 1 wire, on 3 runs that range from 2 to 15, so it may be luck. The engineer's own board leaves 0. In tidiness we're well behind.
On the mixer our seating connects everything against 97.5 %, with about the same vias (63 to 72 against 69). Under our first, looser
settings the engineer's seating also connected everything, with 52 vias.

## 10. A spell checker isn't an editor

After routing we run the **design rule check (DRC)**. It looks at every gap, width and hole, and lists what breaks a rule.
It's essential. But it's a spell checker. A perfectly spelled essay can still be nonsense.

The mixer's 12 V supply is the classic case. The engineer built most of it 1.5 mm wide. After our placement and Freerouting,
it's 0.27 mm. The report: 100 % connected, 0 errors. Thinner copper is a rule-legal choice, so the checker says nothing.

So a clean report means "no rule broken", not "this circuit works". Today we can only measure the first. Measuring more
is what milestone M5 is for.

## 11. How a professional routes

A person doesn't start at wire 1 and keep going. Roughly:

1. **Plan on paper first.** Which way should each layer run? Where are the highways? Top layer left to right, bottom layer up
   and down means wires cross cleanly, instead of tangling.
2. **Most important wires first.** Fast pairs, clocks, the noisy power loop. They get the best roads, and the right width.
3. **Power and ground.** Planes, thick tracks, vias that give returns a way home.
4. **Get out of the crowded chips.** Plan how wires leave a dense chip, because that's where you run out of room.
5. **The rest.** Slow wires go wherever is left. This is the part an autorouter does well.
6. **Tidy and look.** Remove odd jogs. Then look at the whole picture and ask: does this make sense?
7. **If it doesn't fit, move a part.** Placement and routing are one job. A router on its own can't do this.

| | An autorouter | A professional |
|---|---|---|
| Thinks about | One wire at a time | The whole board first |
| Order | Whatever its habit is | Most important first |
| Width | Whatever it was told | Worked out from the current |
| When stuck | Rips up, tries again | Asks why, and may move a part |
| Knows the physics | No | Yes |
| Speed | Minutes | Days to weeks |
| Tires, forgets, varies | No | Yes |

Some experienced designers route the critical wires by hand and let an autorouter finish the easy rest. Many others don't use
an autorouter at all. That's a fair picture of how far people trust them today.

---

## 12. Where this lives in perfboard

- **The hand-over:** `src/perfboard/kicad/` writes the job sheet with all the rules we can pass (`DsnBoard.cpp`, `DsnText.cpp`),
  runs Freerouting in its box, and reads the roads back as one exactly undoable step.
- **Our copy of Freerouting:** `patches/freerouting/`, the small changes that make it repeatable.
- **The plan's words:** M5, M6 and M7 are the next stages of our plan. A number like B158 is a line in our to-do list.
- **Coming in M6:** a rough first pass: which areas of the board get crowded. The search can then use it to leave room.
- **Coming in M7:** our own router on KiCad's push-and-shove engine. Freerouting stays as the ruler we measure it against.

## 13. Where you could help

**With your eyes:** compare a run with the engineer's board in KiCad. Mark five places where the router did something
a person wouldn't. Say why it matters. Each one is a rule or a score we don't have yet.

**With small experiments:** `tiny_router.py` is about 120 lines. Try these:
- Add a third wire. Which order works best? How many orders are there?
- Give each wire a width of 2 squares. How much harder does it get?
- Write the rip-up step from section 5, and see whether it solves scene 2 by itself.

**A real research question:** what number tells good routing from bad? DRC doesn't. Vias don't, as you saw. If you can
look at two boards and say which is better, try to write down why, as something a computer could count. Nobody has fully
solved this, and chapter 10b explains why it matters so much.

## 14. Check yourself

Answers in [answers.md](answers.md#chapter-10).

1. Why is routing one wire easy, and routing 500 hard?
2. In section 4, why did A going first stop B?
3. What's a via, and why isn't it free?
4. What does "rip-up and retry" mean? Why does Freerouting's price for it rise each round?
5. The engineer's One-Air-Max has 410 vias, and Freerouting's has 130. Is Freerouting's better? Why or why not?
6. A board has 100 % connected and 0 DRC errors. What can you say about it, and what can't you say?
7. Why doesn't Freerouting make a high-current track wide on its own?
8. Why does a 5 µm change make such a big difference to a route?
9. Name two things a professional does that an autorouter doesn't.

**Hands-on (15 minutes):** run `tiny_router.py`. Open it, and in `scene_one` move the wall by changing `wall`. Predict the
numbers before you run it. Then, in `scene_three`, find the via price where B changes its mind between going under and going
around.

---

**Next:** [Chapter 10b, The research](10b-the-research.md): who has tried to automate all this, what they learned, and how
hard our own router really is.
