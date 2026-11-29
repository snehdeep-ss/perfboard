# Changelog

All notable changes to perfboard are written here. The form loosely follows
[Keep a Changelog](https://keepachangelog.com/en/1.1.0/), and the version numbers follow
[Semantic Versioning](https://semver.org/).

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
