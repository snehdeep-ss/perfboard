# Chapter 10b: The research, or who tried what

People have tried to automate board and chip layout for more than 60 years. This chapter is that story, told simply, with
what each idea taught us. Then it answers the question you'll care about most: how hard is it to build our own router, and
one that works like a professional?

**Contents:** 1. Six ideas that matter · 2. The AI wave · 3. What's still unsolved · 4. How hard is our own router? ·
5. What "like a professional" would really take · 6. Where you come in · 7. Sources · 8. Check yourself

---

## 1. Six ideas that matter

### 1961: pour water (Lee)
**The idea:** let a wave spread from the start until it reaches the goal, then walk back (chapter 10, section 3).
**The lesson:** one wire is solved. It's also slow on big boards, so later routers mostly find ways to look at less.

### 1983: shake the jar (Kirkpatrick, Gelatt and Vecchi)
**The idea:** search like cooling metal: accept some worse moves early, fewer later (chapter 9, section 5). They tried it on
circuit layout in the same work.
**The lesson:** a simple method with a good score goes a long way. It's still what our placement search uses, and section
2 shows why that isn't old-fashioned.

### 1985: there's no shortcut (Szymanski)
**The idea:** a proof that a simplified version of routing is NP-complete. In plain words: nobody knows a fast way to always
find the perfect answer, and most experts doubt one exists.
**The lesson:** stop looking for the perfect algorithm. Look for good habits that work on real boards.

### 1995: raise the tolls (PathFinder, McMurchie and Ebeling)
**The idea:** think of commuters choosing roads. Let everyone take their favourite road, even if two wires share one. Then
raise the toll on crowded roads, and let everyone choose again. Roads that stay crowded get pricier still. Round after round,
wires negotiate until nobody shares.
**The lesson:** don't let the first wire grab the best road for good. This solves chapter 10's "whoever goes first" problem
far more fairly. It came from a kind of chip called an FPGA. Our M6 plan uses the same idea for its first rough map of a
board, and this is the part of our router we'd build first.

### 2004: a router anyone can use (Freerouting, Alfons Wirtz)
**The idea:** one wire at a time, with rip-up, on real shapes rather than a coarse grid, for free.
**The lesson:** one person's careful work can last 20 years. It's still the free standard, and it's our ruler.

### 2013: push the neighbours (KiCad's push-and-shove router, Tomasz Włostowski at CERN)
**The idea:** when a person drags a wire, it pushes the wires in its way aside, and they push their neighbours. It's like
sliding a chair along a crowded row: everyone shuffles over.
**The lesson:** this is the hard geometry of real copper, already written and free inside KiCad. Its author said in 2015 that
there's "no literature on the subject available", so the code itself is the textbook. It's about 44,000 lines. Our M7 plan
stands on it, and that's a huge head start.

## 2. The AI wave

### Google's chip placement, and the fight that followed
In 2021, Google published in *Nature* that an AI, trained by trial and error, could place parts of chips as well as experts.
It was huge news. Then other researchers tested it. On older test chips, **well-tuned simulated annealing almost always beat it** on wire length.
On newer ones the results were mixed: annealing had better wire length in 5 of 6 cases, and Google's method better timing in 4 of
6. One review also found it slower. Google's authors answered that the older tests measured only wire length, that the new tests
didn't use networks trained on other chips, and that the method is used in production. The argument isn't settled.

**The lesson for us:** fancy isn't automatically better. A simple search with a good score is a hard baseline to beat. Test
everything against it, in the open. That's why we run head-to-heads with rules written before the runs, even when we lose.

### DeepPCB (InstaDeep)
AI trained by trial and error, for placing and routing real boards, in the cloud. You upload a file and choose placement,
routing or both. An early version was limited to 150 pairs on two layers, and it has grown since. Its speed claims
come from the company.

### Quilter
It sells complete physics-driven layout: it makes several candidate boards, and gives each a scorecard of what was checked. In
January 2026 it announced a two-board Linux computer: 843 components on 8 layers, with **98 % of the placement, routing and
checks done by the machine in 27 hours**, and one engineer going from schematic to files ready for the factory in under a week.

That's impressive, and we should take it seriously. It's also the company's own showcase, and the report itself says some parts
still needed a person. I found no independent test against human boards.

### Inside the big tools
Cadence, one of the big companies in this field, has AI placement and routing inside its Allegro X tool, for its own customers.

### What designers say
On forums and in trade magazines, experienced designers keep saying the same things about autorouters: setting one up can take
as long as routing by hand; cleaning up after it takes longer than the routing; it doesn't know which wires carry current or
need to stay short; and many route the critical wires by hand first. These are opinions rather than measurements, but they
match what chapter 10 showed.

## 3. What's still unsolved

**1. Nobody agrees what "good" means, as a number.** This is the deepest problem. A chess program knows when it has won. A router
doesn't. Chapter 9's story of the bare strips showed a checker count that may prefer the worse board. The only final proof is an expensive
one: build the board and test it.

**2. Knowing what each wire is for.** A schematic says "these pins connect". It doesn't say "this wire carries 3 amps of fast
switching noise". Getting that from datasheets and into the router is a new kind of problem, and it's where AI can really
help.

**3. Placing and routing as one job.** A person moves a part when a road won't fit. Most tools do one and then the other.

**4. Learning from good boards.** Thousands of open boards exist, drawn by people. How do you learn from them when you can't
tell which ones actually work?

## 4. How hard is our own router?

First, the sizes, measured from the code:

| | Size | Time behind it |
|---|---|---|
| `tiny_router.py` (chapter 10) | About 120 lines | An evening |
| Our placement search and its score | About 5,500 lines | A few weeks |
| KiCad's push-and-shove router folder | About 44,000 lines | Since 2013 |
| Freerouting | 591 Java files, about 5 MB | Since 2004 |

Now picture a ladder. The estimates below are **my own guesses, not measurements**, and I've labelled them as such.

| Rung | What it can do | How hard (my guess) |
|---|---|---|
| 1 | One wire on an empty board | Hours. You've seen it. |
| 2 | All wires of a simple board, with rip-up. Looks messy, and often connects. | Days to weeks. A good student project. |
| 3 | Real boards, with **no rule errors, every time**: odd-shaped pads, filled copper, a different rule per wire class, pairs of fast wires. | Months. **Most of the effort is here.** Each board brings a new surprise. |
| 4 | Beats Freerouting on our boards: more connected, fewer vias, same or less time. | Some more months, and no guarantee. |
| 5 | Works like a professional. | Years for all boards. A useful version for ordinary 2- and 4-layer boards could come sooner. |

**Why rung 4 looks reachable.** We don't have to invent it all:
- KiCad's push-and-shove engine gives us rung 3's hardest part, for free.
- The tolls idea (1995) plans the whole board before drawing any wire. Freerouting's core is one wire at a time.
- Computers now have many cores. Freerouting's autorouter runs on one.
- We have a test bench ready: the route bar, repeatable runs, and a ruler (Freerouting) to measure against.

**Why it might still fail.** Freerouting has 20 years of small fixes for odd boards. Fixes like that don't show up in a design
document, and you only find you need them one board at a time. Also, chapter 10 showed that routes are chaotic, so a small
win is hard to tell from luck. We haven't started this work, so everything here is a plan and not a result.

## 5. What "like a professional" would really take

A fair question: isn't a professional's way also just an algorithm, if you write it down? Partly, yes. The real difference
isn't a machine against a mind. **An autorouter solves "connect these pins". A professional solves "make this circuit work".**

So the jump to rung 5 isn't mainly a better search. It's giving the router what a person knows. Here's the job, step by step,
with what we have:

*M5, M6 and M7 below are the next stages of our plan. A number like B240 is a line in our to-do list.*

*M5, M6 and M7 below are the next stages of our plan. A number like B240 is a line in our to-do list.*

| What a professional does | What we need | Do we have it? |
|---|---|---|
| Knows what each wire does | Wire roles, from the schematic and parts | Started: power and ground roles, decoupling pairs |
| Works out how wide | A current for each wire, then a calculation | Calculator built. **It can't reach the copper yet** (B240, M7). |
| Plans before drawing | A rough map of the whole board | Planned for M6 (B88) |
| Routes the important wires first | A ranking, from the roles | Not yet |
| Draws clean copper | A good detail router | Planned for M7 (B84), on push-and-shove |
| Checks the physics | Noise loops, return paths, voltage drop | Planned for M5 |
| Looks at the picture and questions it | An AI that sees, and a way to undo | **Yes:** pictures, an exact undo, an AI that uses them |
| Moves a part when stuck | Placement and routing in one loop | **Partly:** the AI does this today, slowly |
| Learns from experience | Good boards to learn from | Not yet (B170) |

This is why perfboard isn't only a router project. The engine gives speed and exact undo. The AI gives judgement. **A model
guiding a fast search** is the idea in our North Star, and chapter 9's table showed it working for placement, once.

An honest warning: nobody has shown this working in independent tests, and that includes us. It's why the problem is still
open, and why it's worth working on.

## 6. Where you come in

You're well placed for the part that isn't code. The hardest open problem is deciding what "good" means, and that takes
judgement and curiosity more than programming.

- **Become the judge.** Compare boards by eye, and write down what makes one better. This turns into scores.
- **Collect the wisdom.** Read one designer's guide on a topic (a switching regulator, say), and turn it into plain rules.
  That's how the playbook grows.
- **Attack the mysteries.** Why do two seatings with the same wire estimate need 130 and 240 vias? Try counting crossings.
- **Ask why.** The best bug in chapter 9 was found by someone asking why copper seemed to overlap.

## 7. Sources

These are what this chapter's outside facts come from. Company numbers are the companies' own. The numbers about our boards
come from our own runs (`docs/plan/milestones/`).

- **Lee's algorithm (1961):** [Wikipedia](https://en.wikipedia.org/wiki/Lee_algorithm)
- **Simulated annealing (1983):** Kirkpatrick, Gelatt and Vecchi, *Science* 220; on wiring: [Vecchi and Kirkpatrick, IBM](https://research.ibm.com/publications/global-wiring-by-simulated-annealing)
- **The NP-completeness proof (1985):** [Szymanski, "Dogleg Channel Routing is NP-Complete"](https://typeset.io/papers/dogleg-channel-routing-is-np-complete-f2s6275347)
- **PathFinder (1995):** [the paper's record](https://scilit.com/publications/90fd31cc604b0e74c10022ecc2033683), and [Penn's lecture on it](https://www.seas.upenn.edu/~ese5350/spring2013/lectures/day12_6up.pdf)
- **Freerouting:** [its repository](https://github.com/freerouting/freerouting/); the rip-up price is in `AutorouteConnectionRouter.java` at tag `v2.5.0`
- **KiCad's push-and-shove router:** [CERN's support for KiCad](https://groups.google.com/a/kicad.org/g/devlist/c/hzI0n6cJDgA/m/WCJhQB63AQAJ), and [the author's FOSDEM 2015 talk](https://archive.fosdem.org/2015/schedule/event/pcb_routing/)
- **Google's chip placement and the dispute:** [IEEE Spectrum](https://spectrum.ieee.org/chip-design-controversy), [Cheng, Kahng and others](https://ar5iv.labs.arxiv.org/html/2302.11014), [Markov, "The False Dawn"](https://arxiv.org/pdf/2306.09633v8.pdf)
- **DeepPCB:** [how it works](https://deeppcb.ai/bringing-ai-and-cloud-to-pcb-routing/), [DeepPCB Pro](https://instadeep.com/?p=3966), [the early limits](https://www.pcdandf.com/pcdesign/index.php/editorial/menu-new-indust-prod/17292-instadeep-releases-deeppcb-ai-pcb-routing-platform)
- **Quilter:** [All About Circuits on the Linux computer](https://www.allaboutcircuits.com/news/for-the-first-time-ai-designs-computerin-less-than-a-week/), [its press release](https://www.streetinsider.com/Business+Wire/Quilter+Unveils+World%E2%80%99s+First+Computer+Designed+by+AI/25721845.html), [its product page](https://quilter.ai/product). The first two block automated reading, so these numbers came through search summaries. The first two block automated reading, so these numbers came through search summaries
- **Cadence and the wider market:** our own notes, `docs/research/market-research.md`
- **What designers say:** [Altium's history of autorouting](https://resources.altium.com/pcb-design-blog/to-autoroute-or-not-to-autoroute-a-history-of-failed-design-automation), [The Shaughnessy Report](https://iconnect007.com/article/145666/the-shaughnessy-report-planning-your-best-route/145663/pcb), [a KiCad forum thread](https://forum.kicad.info/t/why-do-people-choose-to-not-use-the-auto-router/25849/53)

## 8. Check yourself

Answers in [answers.md](answers.md#chapter-10b).

1. In the "raise the tolls" idea, why let wires share a road at first?
2. What's the lesson of the fight over Google's chip placement, for a team like ours?
3. Why is a company's own "98 % automated" not yet proof?
4. On the ladder, why does most of the effort sit on rung 3?
5. What's the real difference between an autorouter and a professional, in one sentence?
6. Pick one row of the table in section 5 that says "not yet". What would you do first?

---

**Back to:** [the course](README.md).
