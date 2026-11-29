# ADR-0030: The schematic lives in its own worker program, on KiCad's schematic code with no screen
- Status: **accepted (2026-11-20, M8b-1's close: every exit check passed on the combined tree)**; proposed 2026-11-18 at M8b's gate G1
- Date: 2026-11-18

## Context
Launch C is "describe a product, get a checked board". For it the engine must hold a real KiCad schematic
(`.kicad_sch`), change it by meaning, draw it, and prove after every change that the drawing's netlist (the list of
which pins join which) equals the intended design (ROADMAP, "How M8b works"; the user's answers Q60 to Q70 in
`docs/plan/milestones/M8b-schematic-engine.md`). Until now the engine was board only, and `CLAUDE.md` said to ignore
KiCad's schematic code (`eeschema/`).

A spike measured the ground first, by lines written before any run (`docs/research/schematic-headless-spike.md`; KiCad
`137344c0`, 17 demo folders, 36 projects, the build machine):
- **KiCad's schematic side runs with no screen in our build, with no KiCad patch.** Load, netlist, ERC (KiCad's
  electrical rule check), save, one edit through KiCad's own commit, and a picture all work with no window. The
  netlist and the ERC counts equal `kicad-cli`'s on every folder, apart from the footprint checks, which the spike
  program lists as not run.
- **A file our KiCad wrote saves to the same bytes again: 17 of 17.** The first save of an older file does not, on 3
  of 17, by KiCad's own loading of old files; one cause drops a hidden text of a library symbol. The user accepted
  this miss (Q70 a): no patch.
- **The board half and the schematic half cannot be one program.** A link try of both gave 40 duplicate symbols, and
  likely more that a linker does not report (inline code and tables of classes that share a name). And a process has one `Kiface()` (the hook through which KiCad's code finds its
  settings): schematic code reads it as the schematic's, board code as the board's.

Three shapes were weighed:

| Shape | What it is | Verdict |
|---|---|---|
| (a) one program | link KiCad's board and schematic code into `perfboard-engine` | No. It needs KiCad patches to rename the clashing code, carried on every KiCad move, and it changes launch B's engine |
| (b) a second program | a schematic worker with its own KiCad link; the engine starts it and passes it the schematic calls | **Yes** |
| (c) KiCad's module | the engine loads `_eeschema.kiface` as `kicad-cli` does | No. The module lets a caller run jobs (files in, files out) and KiCad's own API messages. Our own code cannot reach KiCad's objects through it, so the netlist proof, the journal and the drawing could not run inside |

## Decision
1. **A worker program, `perfboard-schematic`.** It links KiCad's schematic code (`eeschema_kiface_objects`) with its
   own program object and its own `Kiface()`, which registers the schematic's settings as KiCad's own start-up does.
   It never links KiCad's board code. `perfboard-engine` never links KiCad's schematic code. This is ADR-0004's
   pattern (one design session per worker process) and KiCad's own split.
2. **The engine starts the worker as a child process** when a session opens a schematic, and talks to it over a
   pipe. One worker holds one schematic project. The protocol between the two is private to the engine (it is not
   the public API, and the worker opens no network port); T7 or T8 designs it, whichever needs it first. The public API stays one gRPC service.
3. **Two new libraries, and the layer rule grows by one name.**
   - `src/perfboard/schematic/` (`perfboard::schematic`, no KiCad): the intended design (parts, pins, nets, sheets,
     fields), the planner for the schematic ops, the netlist compare that is the proof, a digest, and the plain
     drawing as geometry. Tested with no KiCad.
   - `src/perfboard/kicad_sch/` (`perfboard::kicad_sch`): the only code that includes KiCad's schematic headers. It is
     compiled as KiCad's schematic code is (`EESCHEMA` defined).
   - `docs/STRUCTURE.md`'s rule becomes: only `kicad/` and `kicad_sch/` include KiCad, and the two never meet in one
     program. A program that uses `kicad_sch` is made only with its own CMake helper, as board programs are.
4. **Edits go through KiCad's own commit** (`SCH_COMMIT` with a bare tool manager and no frame), never by changing
   items directly. This is the board side's rule (ADR-0011). The coding standard's rule S-14 (no GUI symbols) has
   one exception today, the bare `TOOL_MANAGER` inside `kicad::BoardEditor`; this ADR adds a second, the same bare
   tool manager inside `kicad_sch`'s editor, with no view, frame or tools. T3 writes it into the standard.
5. **The journal is the truth, and undo is a replay** (the user's Q63 a). KiCad keeps no undo with no screen. Each
   journal entry holds the ops and what the drawing step chose (places, labels). Undo to revision N loads the start
   and replays to N. The drawing is a function of the journal, not of the design alone: a new part never moves an old
   one.
6. **The proof runs after every transaction.** KiCad's own netlist exporter reads the drawing; our compare sets it
   beside the intended design, pin for pin. A difference refuses the transaction and names the nets. One exception:
   a replay of the journal (undo, or a new worker after a crash) applies steps that were each proven when first made.
   It checks each step's digest against the journal and runs the proof once, at the end. The exporter
   runs with no footprint service, so every pin is kept; KiCad's dropping of pins that are not pads of their
   footprint comes with the footprint libraries (M8b-3, B513).
7. **ERC runs as `kicad-cli` runs it** (symbol libraries loaded first). What cannot run yet is named in the answer,
   never just missing: `footprint_link_issues`, `pin_map_bad_pad`, `pin_map_unmapped_pin` (they need the footprint
   service).
8. **Saving.** A save writes the sheets and the project file (bus names live there), into a new folder, never over a
   user's file. The promise is the measured one: a file the engine wrote saves to the same bytes again. A schematic
   someone else drew is opened read only (Q64 a); a saved copy of one says what KiCad's loading changed (B516).
9. **The same bytes every time.** KiCad's ID generator is seeded before every load and edit, as the board loader
   does it. Two processes that do the same steps write the same file.
10. **Units.** Inside KiCad a schematic's unit is 100 nm. Our own types hold integer nanometres, as everywhere else;
    `kicad_sch` converts at its edge and refuses a value that is not a whole number of KiCad's units.
11. **`CLAUDE.md` changes with this ADR:** KiCad's `eeschema/` now matters to the engine, without its screen code
    (`eeschema/dialogs/`, frames, widgets).

## Consequences
- Launch B's engine does not change. Measured: the same 2,012 build steps and the same 77,171,184 bytes with and
  without the schematic targets in the build.
- A second link of KiCad: one more program to build, ship and keep in step at every KiCad move. Measured in the
  spike (build machine, 16 jobs, machine alone, 2026-11-18): the schematic program adds 381 s to a clean engine build
  of 858 s, and is 67.9 MB (the engine: 77.2 MB). The upgrade routine gains the schematic's checks (B514).
- A board session and a schematic session are apart. What passes between them goes as data: the netlist to the
  board in M8b-3, through the engine.
- A crash in KiCad's schematic code ends the worker, not the engine. The journal lets the engine start a new worker
  and replay.
- Every call pays one trip over a pipe, and a session's first call pays the worker's start. Measured in the spike
  on beacon-sized demos: 0.21 to 0.24 s from start to first answer (the project loaded), and under 0.3 ms for a
  small request's round trip.
- No KiCad patch is carried for the schematic side today. The two findings on old files go to KiCad as reports
  (B516, B517).
- We do not use KiCad's own schematic API messages (shape c). If KiCad's API grows to cover what we need, this can be
  looked at again.
