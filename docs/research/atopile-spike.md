# Spike: can atopile hold and check a motherboard-level schematic? (2026-10-15)

**Question (user, 2026-10-15):** to design a whole motherboard-level schematic well and accurately, should
the design live as code (atopile-style), and is atopile itself a good base? This spike measures atopile on a
real motherboard-class board instead of guessing.

**Board used:** Antmicro's Jetson AGX Thor baseboard (`third_party/kicad/demos/jetson-agx-thor-baseboard`,
Apache-2.0): 17 schematic sheets, 1,125 parts (1,120 with pads), 883 nets with two or more pins, 4,220
pins on them, and one 699-pin SoM connector. Its board file is the known-good reference netlist.

**Tool:** atopile 0.15.9 (the newest command-line version on PyPI, needs Python 3.14), on this session's
4-core cloud machine.

## Answer in short
- **Code is a fine way to hold a motherboard netlist.** atopile held the whole board and wrote it back
  **exactly**: 1,120 of 1,120 parts, **883 of 883 nets and 4,220 of 4,220 pins identical**. The whole board as
  code is 7,474 lines.
- **atopile itself is not a good base for us**:
  - it is moving away from an open tool;
  - its checks caught **1 of 7** planted mistakes;
  - it is slow and memory-hungry at this size (about 2 minutes and 4.1 GB for the netlist, 9 minutes with its
    reports);
  - it crashes on common real footprints.
- **Accuracy at motherboard scale has to come from checks we build**: pin data from vendor files, design-guide
  rules, electrical checks. No code language gives those for free.

## 1. Availability (what you can actually use)
| Fact | Detail |
|---|---|
| PyPI's default install (0.12.6) | refuses to run: "atopile 0.12 is retired ... Move to app.atopile.io (0.16+)" |
| Newest command-line version | 0.15.9 (needs Python 3.14). From 0.16 on, atopile is the hosted app `app.atopile.io` |
| Automatic part picking | **needs a sign-in to atopile's cloud**: "Part picking on atopile 0.15.8 requires sign-in". Not tried (no account made for the user) |
| Network | each build tries to reach `telemetry.atopileapi.com` and `legacy.atopileapi.com` (blocked in this session; builds still worked) |
| `ato validate` | broken in 0.15.9: `ImportError: cannot import name 'front_end' from 'atopile.compiler'` |

So everything below uses parts declared by hand (exact footprint and part number, `is_atomic_part`),
which needs no cloud. A real motherboard names every exact part anyway.

## 2. Capacity and fidelity: the whole board, round trip
Method:
1. `refnet.py` reads the reference netlist from the board file: parts, footprints, MPNs, pad to net.
2. `gen_ato.py` writes it as an atopile project: one part type per footprint and MPN (112 types), the real
   footprints taken from the board, a generated symbol, every net as a signal, the real designators.
3. `ato build` compiles it into a new KiCad board.
4. `cmpnet.py` compares the two netlists by connectivity: each net is the set of `REF.pad` it joins.

This is a mechanical translation (flat, no modules), so it tests capacity and fidelity, not authoring.

| Scope | Build time | Result |
|---|---|---|
| each of the 15 sheets with parts, alone | 4.8 – 29.0 s (`som_io`, the 699-pin connector: 29.0 s) | every sheet: all nets and pins identical |
| whole board, one project | **530 s**: compile 86 s, instantiate 10 s, load / nets / update board 37 s, then reports, of which the "pinout" report alone took 405 s | **883 / 883 nets, 4,220 / 4,220 pins, 1,120 / 1,120 parts identical** |
| peak memory, whole board | **4.1 GB** | |

**Bug found:** atopile crashes (`min() iterable argument is empty`, in its silkscreen bounding box,
`faebryk/exporters/pcb/kicad/transformer.py:541`) on footprints whose silkscreen has arcs, circles or
polygons. These are common in vendor footprints (here: the SFP cage, the USB hub QFN, parts on the SoM power
sheet). Worked around by leaving silkscreen arcs, circles and polygons out of the generated footprints. They
are cosmetic, so the netlist is not affected.

## 3. Checks: planted mistakes
A small design, a 3.3 V chip on I2C with an open-drain interrupt, written the atopile way:
- power rails as `ElectricPower` with `assert ... voltage within ...`;
- I2C at 400 kHz;
- 2.2 kΩ pull-ups;
- the chip's own rule: `assert power.voltage within 3.0V to 3.6V`.

The clean design builds. Then one mistake per variant (`faults/`):

| # | Planted mistake | Caught? |
|---|---|---|
| f1 | 3.3 V rail shorted to ground | ✅ build fails: "Shorted interfaces connected" |
| f2 | the 3.3 V chip powered from the 5 V rail (its assert says 3.0–3.6 V) | ❌ builds, no warning |
| f3 | I2C with no pull-ups | ❌ builds (only "No nets found", since no part has a footprint) |
| f4 | I2C pull-ups of 100 kΩ at 400 kHz | ❌ builds, no warning |
| f5 | open-drain interrupt with no pull-up | ❌ builds, no warning |
| f6 | the chip's power left unconnected | ❌ builds, no warning |
| f7 | SCL wired to SDA | ❌ builds, no warning |
| f8 | one rail asserted to be both 3.3 V ±5 % and 10–12 V | ❌ builds, no warning |

Each variant's full warning list was compared with the clean build's: nothing new, apart from f3's.
Setting `FBRK_FULL_SOLVER=1` (atopile's full symbolic solver) changed nothing for f2, f3, f4 and f8.

**Fair caveats:**
- **Cloud picking skipped:** atopile solves its assertions mainly while picking parts, and that is cloud-only now.
  Here it never ran. With a sign-in, f2 and f8 might be caught. Not verified.
- **Chips without parts:** the test chips are modules with no real part behind them. A real part might make more
  checks run.

The fair conclusion is "not shown to work offline", not "doesn't work". Its built-in electrical checks
(`faebryk/libs/app/erc.py`) cover:
- shorts;
- power sources shorted together;
- incompatible interface types;
- power with no voltage.

Its "no connection" check is commented out.

## 4. What this means for perfboard
> **Update, same day (user decision):** point 1 below became "the **KiCad schematic inside the engine** is the
> source of truth; the AI edits it by meaning and the engine draws it automatically". The netlist round trip
> (point 4) is the proof that the drawing is right. See `docs/plan/ROADMAP.md` (How M8b works) and BACKLOG B73.
> Points 2–4 stand.

1. **Keep the design as code or structured data**, with a readable KiCad schematic generated for people
   (motherboard-scale reviews happen on drawings). The round trip shows the netlist side is easy and exact.
2. **Don't depend on atopile.** It is moving to a hosted product, picking is behind a cloud login, the open
   checks caught 1 of 7 mistakes, and it is slow at this size (C++ in our engine would do the same netlist in
   well under a second). Importing atopile projects can still be a feature later (MIT licence).
3. **The accuracy work is ours, whatever the input language:**
   - **(a) Pin data:** from vendor files (pin lists, IBIS / BSDL), not an LLM reading a PDF.
   - **(b) Design-guide rules as checks:** straps, power-up order, pull-ups, termination.
   - **(c) Electrical checks beyond KiCad's ERC:** voltage domains, missing pull-ups, decoupling. Every row
     f2–f8 above is a check we should catch.
4. **Reuse the round-trip harness** (`refnet.py` / `cmpnet.py`) as the accuracy test for AI-made schematics:
   compare against known-good netlists (Jetson, vme-wren).

Follow-up recorded as BACKLOG B73 (re-scope M8b; user decision).

## Files
`docs/research/atopile-spike/`, spike code, not maintained:
- `refnet.py`: reference netlist from a `.kicad_pcb`.
- `gen_ato.py`: board to atopile project.
- `cmpnet.py`: netlist compare.
- `faults/`: the planted-mistake project. Its resistor footprint (`faults/parts/R0402/R0402.kicad_mod`) is taken
  from the Jetson board, Antmicro's (Copyright (c) 2025-2026 Antmicro), and stays under the Apache License 2.0 (the
  same text as `proto/LICENSE` in this repo).

To re-run: `uv tool install --python 3.14 atopile==0.15.9`, then follow section 2 (the commands are in each
script's header and usage).
