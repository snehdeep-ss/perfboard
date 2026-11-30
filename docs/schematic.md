# Schematics (experimental)

New in 0.2.0. Claude can start a new KiCad schematic and work on it with perfboard, or open one of yours to check
it. This part is **experimental**, and it is off unless you switch it on. It is younger than the board part, and
less of it has been tried: read this page before you trust a result.

**Open every saved schematic in your own KiCad and check it, with its ERC, before you build anything from it.** No
session with Claude itself has been measured yet.

A schematic is the drawing of a circuit: its parts, and which pins join which. A netlist is the list of those
joins, part by part and pin by pin.

## What it does
- **Start a new schematic, or open yours.** A new one starts empty. A KiCad project you already have opens
  **read only**: Claude can check it, list it, draw pictures of it and save a copy, but not change it.
- **Change a new schematic by meaning.** Claude says what it wants: sheets (pages), parts, their fields (value,
  footprint, datasheet, your own fields such as a part number), and which pins join which net. Claude never gives
  places on the page. perfboard numbers the parts (`C` becomes `C1`), draws the wires, the labels and the power
  symbols, and adds a `PWR_FLAG` where a rail is fed from a connector or a battery. Each change is all or nothing.
- **The proof after every change.** After each change, perfboard asks KiCad's own code for the netlist of the
  drawing and checks that it equals the design Claude asked for, pin for pin. If it does not, the change is refused,
  the answer names the nets, and nothing changes. An answer that went through says "the proof passed".
- **KiCad's electrical rule check (ERC).** `run_erc` runs KiCad's own ERC, as `kicad-cli sch erc` runs it. The
  answer gives the errors and warnings by type, and names each check it could not run, with why.
- **A tidy drawing.** Each change draws only its own new parts and never moves an old one, so a sheet drawn change
  by change gets loose. `layout_schematic` lays the sheets out again at once, so that they read better. It moves
  every part of the sheets it is given; the design stays the same, and the proof runs again.
- **Look at it.** `render_sheet` gives a picture of one whole sheet, drawn by KiCad's own plotter, and
  `schematic_sheet` lists a sheet's parts, nets and labels.
- **Undo.** `undo_schematic` goes back to any earlier revision.
- **Save a copy.** `save_schematic` writes the sheets and the project file into a new folder you name, in
  `perfboard-out/`. It never writes over a file, and your own files are never changed.

## What it does not do
- **It does not decide what the circuit should be,** and it does not pick parts or values. That is Claude's work
  and yours. perfboard checks that the drawing is what Claude asked for, and KiCad's ERC checks the rules it knows.
  Neither knows whether the circuit does what you want.
- **It does not make a board from the schematic** (KiCad's "Update PCB from Schematic"), and it does not compare a
  board with its schematic.
- **It does not change a schematic you drew.** A project you open stays read only.
- **One design is open at a time**, a schematic or a board. Opening one closes the other. A design with changes
  not saved is not closed unless Claude is told to drop them, and Claude is told to ask you first.
- **No symbol library.** Claude gives each new symbol as KiCad's own library text. Tell it where it may take the
  symbols from (for example a `.kicad_sym` library file of your KiCad), and check every symbol's pins against the
  datasheet: perfboard checks that a pin exists, not that it is the right pin. The project has no symbol library,
  so KiCad's ERC lists `lib_symbol_issues` warnings (a symbol not found in a library). They are expected.
- **The footprint field is not checked** against a footprint library, and three of KiCad's ERC checks need the
  footprint libraries, so they are not run: `footprint_link_issues`, `pin_map_bad_pad`, `pin_map_unmapped_pin`.
  The ERC answer names them as "NOT checked" every time.
- **Not drawn yet:** buses, sheets inside sheets (one level under the top page only), test points, and simulation.
  Some symbols are refused: a symbol with two pins of one number, a hidden power pin, a pin end off KiCad's 1.27 mm
  grid, or more than 2,000 pins. Each refusal says why.

## The saved copy is for KiCad 10 (or 9)
perfboard's own KiCad is newer than 10.0 (KiCad 10.99, a nightly build, commit `137344c0`), so `save_schematic`
writes the copy through KiCad's own downgrade, the same code as `kicad-cli sch downgrade`:
- A new schematic is saved for **KiCad 10.0**.
- A project you opened is saved for the oldest release that reads its files: 9.0 or 10.0.
- A project whose files are newer than KiCad 10.0 (a nightly's) stays in the newest format.
- If KiCad's downgrade says the copy would lose something, perfboard saves the newest format instead (it needs a
  KiCad nightly) and names each loss. Claude can then save for your KiCad with those losses, if you say they are
  fine.
The answer says which release the copy is for, and which KiCad opens it.

What we checked: the command-line tools of KiCad 10.0.8 and 9.0.9, in KiCad's own container images, read our
copies and wrote their netlists. 12 copies of our three test designs (saved with and without a name) and all 35
demo projects, for both releases:
every one was read, and every netlist equals ours, part for part and net for net. KiCad's downgrade named no loss
on any of them. **Opening a copy in KiCad's schematic editor (the window) was not tested.**

The ERC of KiCad 10 and of KiCad 9 can say different things about the same copy. On our three test designs,
KiCad 10 listed 1 to 7 errors and KiCad 9 listed 10 to 35. On one design, 20 of KiCad 9's 27 errors say a label
joins nothing (`label_dangling`); KiCad 10 lists none of those, and both give the same netlist. We do not know why
yet. The copy also carries no
symbol library yet, and KiCad warns about each symbol whose library it can't find. Many of the 121 to 154
warnings KiCad 10 listed on those designs are of that kind; we have not counted them by kind.

The copy holds the sheets and the project file. It does not hold KiCad's view settings (`.kicad_prl`), the
libraries, their tables or a board. A copy of a project you opened is what KiCad's loading made of your files, so
a sheet an older KiCad wrote may differ from yours in more than its version line; the save answer says so.

## Switch it on
The schematic tools appear only when you add one switch to the line that starts perfboard. With Claude Code, from
your project folder:
```bash
claude mcp add perfboard -- docker run -i --rm --init --network none -v "$PWD":/boards \
  ghcr.io/snehdeep-ss/perfboard mcp --schematic
```
With Podman, use `podman` in place of `docker`. If perfboard is already added, remove it first
(`claude mcp remove perfboard`). Without the switch, perfboard has the same tools as before.
Everything else (the image, `doctor`, the time-out) is as in [Install and connect](install.md). `doctor` now also
says whether the schematic part is in your image. In Claude Desktop's settings file, the two words go at the end of
the list, after the image's name: `..., "ghcr.io/snehdeep-ss/perfboard", "mcp", "--schematic"]` (not tested).

Keep `--network none` in the line, as every line on these pages has it. With a network, a project whose symbol
library table names a web (HTTP) library could make KiCad's code call that address. We have not checked or blocked
that yet.

## A walk-through
What to say to Claude, and what to expect. The answers' words below are the tools' own. The numbers come from a
29-part test design that is in perfboard's source (`tests/schematics/beacon-like/`: a cut of the RoyalBlue54L
Feather, a Bluetooth board among KiCad's demo projects). A script sent its 11 changes through the same tools
Claude uses, on our 16-core Linux build machine, from a source build. Claude itself did not draw it.

**"Start a new schematic called beacon."** Expect: a new, empty project, saved later as `beacon.kicad_sch` and
`beacon.kicad_pro`. If a board was open, the answer says it was closed.

**"Read the schematic playbook first. Then draw ..."** (say what the circuit is, and where the symbols come from).
Claude sends its changes with `apply_schematic`, about one call per block: the test design took 11 calls for 29
parts on 2 sheets. Each answer begins like this (the numbers are an example):
```
revision 3: 4 ops applied (...); the proof passed: KiCad's netlist of the drawing equals the design
```
and then names the parts it added (`C3`, `R1`), its notes, and each `PWR_FLAG` it added and why. On the test design
the proof passed after all 11 calls. One change with the proof took about 0.11 s (the middle value), and 0.25 to
0.26 s for the slowest 1 in 100, on our build machine with nothing else running.

A change can also be refused, and then nothing changes. The answer gives a code and a hint for each refused part
of it. One refusal to know: `SHEET_FULL`, when a new part or a longer name finds no free room, since old parts never
move. In a test of random changes on the test design, 22 of 222 changes were refused this way. The hint says what
to do: a shorter name, another sheet, or leave the change out.

**"Run ERC."** Expect the errors and warnings by type, the three "NOT checked" lines, and the first findings with
their pins and sheets. The test design has 7 errors, each with a cause we know: some come from the parts the cut
left out, some are in KiCad's own demo design, and some come from perfboard. Two limits of perfboard show up as
ERC errors: the `PWR_FLAG` it draws on `GND` counts as a power output, and a rail fed through a jumper or a fuse
keeps "power pin not driven". Read every error, and mend the design where the error is the design's.

**"Lay the sheets out tidy, then show me each sheet."** `layout_schematic` lays every page out again, and
`render_sheet` gives the pictures. On the test design, laying both sheets out took 0.20 to 0.23 s. A page can
grow to A2 or A1 paper.

**"Save it into a folder named beacon-1."** Expect a new folder `perfboard-out/beacon-1/` with the sheets and the
project file, each with its size, and "a new folder; nothing was written over". The answer also says "Saved for KiCad
10.0 by KiCad's own downgrade" and "Opens in: KiCad 10.0 or newer".

**With a project of yours:** "Open my schematic project and run ERC." It opens read only. On KiCad's demos,
perfboard's ERC counts equal those of `kicad-cli sch erc --severity-all` from the same KiCad, apart from the three
checks it does not run (below). A request to change the project is refused (`READ_ONLY_PROJECT`).

## What is checked against KiCad itself
On 16 of KiCad's own demo folders (35 schematic projects), against `kicad-cli` built from perfboard's own KiCad
commit, on our build machine; last run on 2026-11-29:
- **The netlist:** perfboard's netlist of each opened schematic equals `kicad-cli sch export netlist`'s, net by
  net and pin by pin: 16 of 16. Both sides were run with no footprint libraries. With them, KiCad leaves out a pin
  that is not a pad of its footprint, and perfboard does not yet.
- **The save:** a file perfboard wrote saves again to the same bytes, and the copy's netlist equals the original's:
  16 of 16. The first save of a file an older KiCad wrote can differ from the second, by KiCad's own loading of old
  files: in 3 of the demo folders, a hidden text of an old library symbol is lost, or one path line changes. Your
  original files were not changed (checked by their hashes), and no lock file was left.
- **ERC:** perfboard's counts by type and severity equal `kicad-cli sch erc`'s: 16 of 16, apart from the
  footprint checks above, which perfboard does not run and names as not run.

Also measured on the build machine:
- **The proof catches mistakes:** mistakes put into the drawing on purpose, to test it, were all refused, with the
  nets named.
- **The same bytes every time:** the same changes in two programs, and the journal replayed in a third, gave the
  same files; every undo gave back exactly that revision.

## How well it draws, measured
We count what makes a sheet hard to read, on five numbers: labels per net (fewer is better: a wire reads better
than two labels), wire crossings per net, how far wires go round (their length against the shortest way), the share
of small parts drawn next to the chip they belong to, and the share of pins joined by wire, not by label. The bar
comes from 20 sheets of about this size that engineers drew: each number within a quarter of the engineers' middle
value (for the share of small parts, within 10 points), or no worse than the engineer's own sheet of the same
design.

**12 of 15 met: the bar is 15 of 15, and it was missed.** That is three designs from KiCad's demo projects, five
numbers each, each sheet laid out with `layout_schematic`: the 29-part test design above, the USB recovery sheet of
the Jetson AGX Thor baseboard, and the RP2040 sheet of the Tiny Tapeout demo. The three misses:
- the test design: 26 of 70 pins joined by wire, where the engineer's sheet has 35 of 75;
- the USB recovery sheet: 74 labels on 46 nets (1.61 a net; the bar is 1.30), and 9 of 43 small parts next to their
  chip, where the engineer's sheet has 20 of 43.

On 10 more demo designs, 39 of their 50 numbers met the same bar (78 %).

We also looked at our drawing of the three designs beside the engineers' own sheets, and judged all three OK. We
release it with the three misses above known. On the USB recovery sheet, ours is correct and clean but reads less
well than the engineer's: more nets on labels where the engineer draws wires, parts spread over a page twice the
size, and the power switch drawn apart from the rest. Measured on 2026-11-29.

## Speed, measured
On the 29-part test design, our 16-core build machine with nothing else running, three runs (2026-11-29):
- one change with the proof: about 0.11 s in the middle; the slowest 1 in 100, 0.25 to 0.26 s. **Our target was
  0.15 s: missed.**
- one undo after 200 changes: 3.0 to 3.15 s. **Our target was 3 s: missed.** An undo replays the changes before it.
- laying out both sheets again: 0.20 to 0.23 s (target 2 s: met).

Why it is slower than the targets is not known yet. We release it with both misses known. Bigger designs were
not timed.

## Not tested yet
- **A session with Claude.** The numbers on this page come from scripts that send the same tool calls Claude
  would. How well Claude itself draws a circuit with these tools has not been measured.
- **In the image, only a script, with Podman on Linux.** A scripted session (no Claude) ran the schematic part
  inside the image with rootless Podman and no network: it opened a demo schematic, ran the ERC, made a picture,
  then made a new design, changed it, laid it out and saved it. The numbers on this page are from a source build.
- The schematic tools with Docker, from Claude Desktop, on Windows and on macOS: nothing of the schematic part was
  run there.
- Opening a saved copy in KiCad's schematic editor (the window). Only KiCad's command-line tools read our copies.
- Projects other than KiCad's demos.

If something goes wrong, we want to know: <https://github.com/snehdeep-ss/perfboard/issues>. `bug_report` works on
a board session only: with a schematic open, describe the steps in the issue.
