# perfboard

perfboard lets Claude work on your KiCad board. Claude opens the board, routes it as you placed it, checks it
with KiCad's own design rule check (DRC), and saves the result as a new copy that your KiCad opens. It runs on
your own computer in a container, and Claude talks to it through MCP (the way Claude talks to a tool on your
computer).

A container is a sealed box that holds a program and all it needs. Docker and Podman are free programs that run
one. The image is the file you download.

This is a **free public beta**, with no accounts.

> **Claude routes and checks the KiCad board you placed, as far as it can, and tells you exactly what is left and
> what is wrong. It also checks what KiCad doesn't: power loops, return paths, tracks too thin. KiCad's own DRC has
> the last word. For 2- and 4-layer boards. Placing parts is experimental.**

The checks KiCad doesn't do are first estimates: power loops, return paths, and tracks too thin for a current you
give. They are worked out from the board's shapes, not measured, and each answer says what it can't know: see the
[limits page](docs/limits.md).

**What is left and what is wrong: you always get the list.** After a route, Claude gets KiCad's own count of the
connections still open, and the first 20 of them by name; Claude can ask for the rest. Then KiCad's full DRC says
what is wrong.

**New in 0.2.0, and experimental: schematics.** With one switch added to the line that starts perfboard, Claude
can also start a new KiCad schematic or open yours (read only), change a new one by meaning, check every change
against KiCad's own netlist, run KiCad's electrical rule check (ERC), lay the sheets out so they read, and save a
copy. It does not make a board from a schematic. The copy is saved for KiCad 10 (or 9) by KiCad's own
downgrade. All of it, with the measured results and the limits: [Schematics (experimental)](docs/schematic.md).

## The limits, in five lines
- For 2- and 4-layer boards. A board with more layers opens with a warning.
- Pairs (USB, Ethernet, CAN) are routed as plain tracks: not side by side, and with no length matching.
- No fan-out under BGA parts: connections to their inner pins may be left open.
- Placing parts is experimental: it checks courtyards, not copper.
- Check the result in your own KiCad before you order boards.

The full list, with the measured results on 11 real boards: [What is checked and what is not](docs/limits.md).

## What you need
- Linux with Docker or Podman, or Windows with WSL2 (Windows' built-in Linux) or Docker Desktop. macOS may work;
  it is not tested.
- Claude Code (Anthropic's command-line Claude) or the Claude Desktop app. Claude in a web browser can't reach a
  tool on your computer.

## Start
From your project folder (the folder that holds your `.kicad_pcb` file), get the image and let it check itself:
```bash
docker pull ghcr.io/snehdeep-ss/perfboard
docker run --rm --init --network none -v "$PWD":/boards ghcr.io/snehdeep-ss/perfboard doctor
```
`doctor` prints one line per check and ends with `RESULT: all 8 checks ok` when all is well. Then connect Claude
Code, from the same folder:
```bash
claude mcp add perfboard -- docker run -i --rm --init --network none -v "$PWD":/boards ghcr.io/snehdeep-ss/perfboard
```
Tested: Podman on Linux, and Docker inside WSL2 on Windows (the pull, `doctor`, and a whole session from Claude
Desktop). The `claude mcp add` line itself is run with Podman only so far. With Podman, use `podman` in place of
`docker` in each line.

Start Claude Code from this folder with a longer tool time-out, because a route can take minutes:
`MCP_TOOL_TIMEOUT=1800000 claude`. Then say: "Open my board and route it as it is placed." For another project,
run the `claude mcp add` line in that project's folder.

Claude Desktop, Windows and the other settings: [Install and connect](docs/install.md).

## Where the rest is
- [Install and connect](docs/install.md): Linux, Windows, Claude Code and Claude Desktop, and building from source.
- [The first five minutes](docs/first-five-minutes.md): what you do, and what Claude sees at each step.
- [What is checked and what is not](docs/limits.md): the limits page, with the measured table.
- [Safety and trust](docs/safety.md): what perfboard writes, what perfboard sends (nothing), what Claude reads,
  the licence, and what "beta" means.
- [A 10-minute demo](docs/demo.md) on KiCad's own multichannel board, with the numbers to expect.
- [Schematics (experimental)](docs/schematic.md): how to switch them on, what they do and what they do not.
- [Known problems](docs/known-problems.md), each with what to do.

Report a problem: <https://github.com/snehdeep-ss/perfboard/issues>. Say "make a bug report" to Claude first: it
packs one zip on your own disk and sends nothing ([Safety and trust](docs/safety.md)).

## Source and licence
The engine, and everything not named below, is under GPL-3.0-or-later (the file `LICENSE`), because it is built on
KiCad's code. The API definition (`proto/`) and the MCP adapter (`adapters/mcp/`) are under the Apache License 2.0
(the `LICENSE` file in each). Some pictures and files in the docs and some test files are others' work and keep
their own licences. `NOTICE` says which part has which licence, names those files and gives the credits;
`THIRD-PARTY.md` lists what the image carries that others made. The source is at
<https://github.com/snehdeep-ss/perfboard>.
There is no warranty: see the licences.

## How it is made
perfboard is built by its author with AI coding tools; every change reviewed by the author.

Ids in code comments and notes (`B123`, `L1-T5`, `Q49 a`, and paths under `docs/plan/`) point to the project's own
backlog, tasks, decisions and plans, which are kept private; "the user" there means the project's owner.
