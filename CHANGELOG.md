# Changelog

All notable changes to perfboard are written here. The form loosely follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the version numbers follow
[Semantic Versioning](https://semver.org/).

## [0.2.0] - 2026-11-30

Schematics, as an experimental part that is off unless you switch it on.

### New: schematics (experimental)
- **Off unless you switch it on.** The schematic tools appear only when you add one switch to the line that starts
  perfboard. Without it, perfboard has the same tools as in 0.1.0.
- **Claude starts a new KiCad schematic, or opens yours read only**, and changes a new one by meaning: sheets,
  parts, their fields, and which pins join which net. perfboard numbers the parts and draws the wires, labels and
  power symbols itself.
- **The proof after every change:** KiCad's own netlist of the drawing must equal the design Claude asked for, pin
  for pin, or the change is refused and nothing changes.
- **KiCad's electrical rule check (ERC)** (`run_erc`), with every check it could not run named.
- **A tidy drawing** (`layout_schematic`), pictures of a sheet (`render_sheet`), undo to any earlier revision, and
  a saved copy in a new folder in `perfboard-out/` (`save_schematic`), never over a file.
- **Checked against KiCad itself** on 16 of KiCad's demo folders: the netlist and the ERC counts (apart from
  the checks it does not run) equal `kicad-cli`'s, and a saved file saves again to the same bytes.

### Known limits of the schematic part
- It does not make a board from a schematic, and it does not pick parts or decide the circuit.
- A schematic you open is read only. One design is open at a time, a schematic or a board.
- The saved copy is for KiCad 10 (or 9), by KiCad's own downgrade. The command-line tools of KiCad 10.0.8 and
  9.0.9 read our copies with the same netlist; opening one in KiCad's schematic editor is not tested yet. The copy
  carries no symbol library yet, so KiCad's ERC warns about each symbol.
- The drawing met 12 of its 15 readability numbers on our three test designs (the bar is 15 of 15). The slowest 1
  in 100 changes took about 0.26 s, where our target was 0.15 s, and an undo after 200 changes took a little over
  our 3 s target.
- Not tested yet: a session with Claude itself, Docker, Claude Desktop, Windows and macOS. In the image, the
  schematic part was run by a script with Podman on Linux.

The full page, with every measured number: [Schematics (experimental)](docs/schematic.md).

## [0.1.0] - 2026-11-30

The first public beta: free, with no accounts.

### What you get
- **Claude works on your KiCad board.** Claude opens the board, routes it as you placed it with perfboard's
  in-house router, checks it with KiCad's own design rule check (DRC), and saves the result as a new copy that your
  KiCad opens. For 2- and 4-layer boards.
- **What is left and what is wrong, always as a list.** After a route, Claude gets KiCad's own count of the
  connections still open, and the first 20 of them by name; `show_unrouted` lists more. KiCad's full DRC
  (`check_drc`) then says what is wrong, with your board's own rules.
- **A quick check after each move** of the parts Claude moved, and the full DRC whenever it is asked for.
  `refill_zones` refills the copper pours.
- **First estimates of what KiCad's checks don't look at** (`check_physics`): power loops, return paths, and
  tracks too thin for a current you give. They are estimates from the board's shapes, not measurements, and each
  answer says what it can't know.
- **Placing parts (experimental):** `place_parts` searches for new places for your parts. Before it commits a
  placement, KiCad's clearance, short and hole-clearance checks judge the parts it moved; pours, the old tracks
  and KiCad's other checks are not judged then, so run the full DRC after it.
- **Your board file is never changed.** New files go only into `perfboard-out/` in your project folder, and never
  over a file.
- **Bug reports stay on your disk:** `bug_report` packs one zip in `perfboard-out/`. It sends nothing.
- **It runs on your own computer, in a container**, and perfboard sends nothing: every container line in the
  docs starts it with `--network none`. What Claude reads (the tool answers) goes to Anthropic as part of your chat.
- **`doctor`** checks that perfboard works on your machine, in one command, with no network. **`demo`** copies
  KiCad's own multichannel demo board into a new folder in yours, for [a 10-minute demo](docs/demo.md).
- **The engine's `--version`** prints its version, its commit, the KiCad it is built on, the board file versions
  it reads and writes, and the source address.

### Known limits
- For 2- and 4-layer boards. A board with more layers opens with a warning.
- Pairs (USB, Ethernet, CAN) are routed as plain tracks: not side by side, and with no length matching.
- No fan-out under BGA parts: connections to their inner pins may be left open.
- Placing parts is experimental: its copper check covers only the parts it moved, not pours or old tracks.
- Check the result in your own KiCad before you order boards.

The full list, with the measured results on 11 real boards: [What is checked and what is not](docs/limits.md).
