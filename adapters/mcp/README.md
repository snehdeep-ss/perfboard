# perfboard MCP adapter (D1-T16)

Lets an AI agent that speaks MCP (Claude Code, Claude Desktop, ...) drive perfboard: open a KiCad board, look at
it, move parts, place them by search, route (perfboard's in-house router, by default; Freerouting by name),
check the rules, estimate what KiCad's rules don't check (`check_physics`, M5-T19: power loops, return path, tracks
too thin, each answer saying it is an estimate and what it can't know), see pictures, save the result (L1-T2) and
pack a bug report for the user to share if they choose (L1-T7); and run the engine's calculators (SK-T8: crystal caps,
regulator heat, average current, power budget, battery life, track width), every number with its source; and read
the layout playbook (SK-T9), rules with their sources. The tools and examples are in
[docs/design/mcp-tools.md](../../docs/design/mcp-tools.md).

It is a small Python program **outside the GPL engine** (ADR-0002, ADR-0017): it only talks to
`perfboard-engine serve` over gRPC, with code generated from `proto/`. **License: Apache-2.0** (`LICENSE` in this
folder), like `proto/`; the engine is GPL-3.0-or-later. Which part has which licence: the root `NOTICE`.

## Set up (no sudo)
```bash
scripts/build.sh             # the engine, if not built yet
scripts/get-freerouting.sh   # Freerouting, for route_board's router freerouting and the tests (scripts/test.sh also fetches it)
scripts/mcp-setup.sh         # the venv (packages pinned in uv.lock) and the code made from proto/
```
`scripts/mcp-setup.sh` needs [uv](https://docs.astral.sh/uv/) (`curl -LsSf https://astral.sh/uv/install.sh | sh`).

## Check that it works: `doctor`
One command says, line by line, whether perfboard works on this machine. It needs no network, no Claude, and sends
nothing.
```bash
adapters/mcp/run.sh doctor --board-root /path/to/your/project     # from source (the folder is optional: default the current one)
podman run --rm --init --network none -v "$PWD":/boards IMAGE doctor   # the image (`docker` the same way)
```
It checks, in this order: the engine starts; the demo board (KiCad's small `ecc83` demo) opens; the versions (the
engine's own facts, `SessionInfo.engine_facts` since L1-T10: perfboard's version, the engine's commit, its KiCad by
name and commit, and the newest board file version it reads; an engine older than the adapter has none, and fails
with "build the engine again"; the facts must equal the adapter's own table, which the open's refusal and
`save_board` read before a session exists, or the check fails with "build the engine and set up the adapter from
the same commit"; another version label is a note; a commit the build did not have reads "unknown"); the demo board routes completely with perfboard's in-house router (20 of 20
connections: anything left is a failure); the board files `save_board` writes (the newest format, and a copy for
each older KiCad the engine names, 9.0 and 10.0 today; each file must hold the version the engine said: the engine
makes them in a scratch folder of its own, nothing is saved in your folder); the project folder is readable and holds a board (the count stops at 1,000 files or 5
seconds and says "at least N"; sub-folders it can't read are a note, not a failure); `perfboard-out/` in it can be
written; the engine stops again. Each line says `[ok]`, or what is wrong and `Fix:` what to do; a check that cannot
run because an earlier one failed says `[skip]` and why. The exit code is 0 only when every check is ok, so a
script can use it. After the checks one `[info]` line says whether the schematic part is here (0.2.0,
`schematicpart.py`: the worker `perfboard-schematic` beside the engine, started with no words, must answer with its
usage); not there is fine, but a worker that is there and does not start fails the versions check.

What it writes, and takes away again before it ends: a copy of the demo board in the temp folder (`/tmp`), and, to
test your folder, `perfboard-out/` (only if it is not there yet) with one new folder and one small file in it, the
way `save_board` makes a save. It removes only what this run made. A normal end and Ctrl-C leave nothing behind; a
kill (SIGKILL, a power cut) can leave `perfboard-out/.doctor-<hex>/probe`, and the next run removes it. It never opens
or changes your own boards. If `perfboard-out/` already holds your saves, they stay as they are (and a `perfboard-out/`
that a save fills while doctor runs is left alone). It fails, with the fix, if `perfboard-out` is a file or a broken
link, or if a file made there would belong to root while the folder does not (BACKLOG B485). Options: `--board-root
FOLDER` (the project folder; default the current one), `--engine-binary FILE`, `--demo BOARD`, `--container` (the
image's entry point sets it: the fixes are then said in the container's words). A line that quotes the engine names no
home folder, host or user of this machine: they are replaced by `~`, `<home>`, `<host>` and `<user>`.

## Its version: `--version` (L1-T10)
```bash
adapters/mcp/run.sh --version [--engine-binary FILE]
```
Prints the adapter's version (`perfboard-mcp 0.2.0 (the MCP adapter)`, from `perfboard_mcp.__version__`, the same as
`pyproject.toml` and the engine's `PERFBOARD_VERSION`: `tests/test_version.py`), then asks the engine it would start
(`perfboard-engine --version`: no KiCad starts, no board opens) and prints its lines as they come: its version and
commit, its KiCad by name and commit, the board file versions it reads and writes, and the source address. With no
engine, or one that does not answer, a plain line says so, with the fix, and the exit code is 1; a note says when
the engine's version is not the adapter's. The engine is named as typed (`--engine-binary`, or the path
`PERFBOARD_ENGINE` gives), or in plain words for the repo's build: no longer path of this machine. The last line
says whether the schematic part is here, and how to turn its tools on (`schematicpart.py`).

## Get the demo board: `demo` (B686)
The 10-minute demo (the public page `demo.md`) needs KiCad's multichannel board. One command copies it into a new
folder, `perfboard-demo/`, inside your project folder:
```bash
adapters/mcp/run.sh demo --board-root /path/to/a/folder     # from source (the folder is optional: default the current one)
podman run --rm --init --network none -v "$PWD":/boards IMAGE demo   # the image (`docker` the same way)
```
It needs no network, no engine and no Claude. It copies the routed board, its project, its `fp-lib-table` and its
`multichannel_mixer.pretty` library, byte for byte, as KiCad's pinned commit has them (it checks each file's sha256 as
it writes it); it leaves out the schematics and the unrouted board, which nothing here reads. Then it prints what it
wrote and what to say to Claude: `Open perfboard-demo/multichannel_mixer.kicad_pcb and tell me what you see.`
It never writes over anything: if `perfboard-demo` is already there (a folder, a file or a link), it says so in one
line, exits 1 and changes nothing (if an earlier run was stopped by a kill or a power loss, the line says to remove
the half copy and run again). A full disk gets its own fix, "free some disk space, then run it again." A missing folder, a read-only one, or one inside `third_party/` is refused with a
line and its fix (the folder's name is as you typed it, no path of this machine). A copy that fails, or is stopped with
Ctrl-C, removes what it made. Option `--source FOLDER` names another demo folder to copy from (the tests use it); `--container`
(the image's entry point sets it) says the fixes in the container's words. Why these files, and the image's check:
`packaging/README.md`, "Get the demo board".

## Report a problem: `bug_report` (L1-T7)
Say to Claude: "make a bug report". The tool `bug_report` packs the session into **one zip on your own disk**,
`perfboard-out/report-<n>.zip` in your project folder (a new number each time; a file is never written over). **It
sends nothing, anywhere.** You decide whether to share it, for example as an attachment to an issue on the
project's GitHub page, where a form (`.github/ISSUE_TEMPLATE/bug_report.yml`) asks what you did, what you
expected, the output of `doctor`, and the zip or why there is none.

What is in the zip (every file is listed in the answer, with its size), all under one folder `report-<n>/`:
- `README.txt`: what the zip is, what is in it, and how to replay it;
- `versions.txt`: the engine's and KiCad's commits, the adapter's and Python's versions, your board file's version,
  the file versions perfboard reads and writes, the tool set and flags it ran with, how many journal entries there are;
- `journal.jsonl`: every entry of the session (moves, routes, refills and undos), which `perfboard-engine replay`
  reads (the parts moved, where, and the reason Claude gave for each);
- `board/board.kicad_pcb`, `board/board.kicad_pro`, `board/board.kicad_dru`: **your board** as the session opened
  it (before any change), its project (net classes and rule settings) and its custom rules file, if you have them.
  A replay needs them: the router and the checks read the project and the rules. The files are renamed `board.*`,
  **but the project file and the board still hold your project's name** (KiCad writes it inside them); perfboard
  does not change your files, and the answer and the zip's README say so.

**Your board is your design.** The zip holds your board file. If you attach it to a public issue, everyone can
read your design. Open the zip with any zip tool and read every file first. If you don't want the design shared,
say "make a bug report without my board": `include_board` false leaves the three board files out, and the zip holds
only the README, the versions and the journal. That loses the replay: the authors can see which changes were made
and which versions ran, but can't rebuild the board, so it helps less. (The journal still names the parts that were
changed and where they went.)

Not in the zip, ever: anything outside the board folder, your other boards, your footprint library table and
libraries, 3D models, KiCad's view settings (`.kicad_prl`), environment variables, the chat. perfboard writes its own
two files (`README.txt`, `versions.txt`) with no user name, home folder or computer name (`privacy.py`: they become
`<user>`, `~`, `<home>`, `<host>`). Your own files are copied exactly as they are, because a replay needs them
exactly; they can hold such a name (a 3D model's path, say). perfboard counts those and the answer says which file
holds one (never the name), so you can choose the report with no board. In the container perfboard may not know your
real login name, so there only home-folder paths are found. A file that is a link leading out of the board folder is
not followed, and the answer says so. "As opened" has a limit: a file changed on disk after the session opened it is
packed as it is now and listed so; one that was not there at the open is left out (the engine never read it), one
that is gone is noted, and all are said in the answer and the README.

**Claude never sends the file.** The answer's second line and the tool's description say: "Never upload, attach or
send this file yourself, by any tool; only the user shares it." The answer says "the user can attach it", never "share
it", because a tool such as `gh` or `curl` could upload your design if Claude took it as an order.

Where and how: only in `perfboard-out/` of the board folder; the same refusals as `save_board` (the board folder is
inside the repo's `third_party/`; `perfboard-out` is a link out of the folder, or a file; the folder can't be
written). The number is one past the highest `report-<n>.zip`; the file is made create-only, and a write that fails
removes what it made. The zip is the same bytes for the same inputs (fixed order, one fixed file time of 1980, one
set of permissions, relative names only, no links) and at most 25 MB (the size of an attachment GitHub takes: BACKLOG
B675 checks it); a board of 81 MB that packs to a tenth is fine, a bigger zip is refused with the way out (the report
with no board). A session with no change yet is reported too (a problem at open needs only the board and the
versions). A step that was refused or failed changed nothing, so it is not in the journal: the answer says the user
should describe it in the issue (BACKLOG B674). The journal's own entries are counted (an undo is one). The tool is in the full tool sets, with `save_board`, and not in
`--tools plain` or with `--no-save`. Output and the real answer text: `docs/design/mcp-tools.md`.

## Add it to Claude Code
```bash
claude mcp add perfboard -- /home/<you>/perfboard/adapters/mcp/run.sh
```
Options after `run.sh`:
- `--board-root <folder>`: the only folder the AI may open boards from (default: the repo's
  `third_party/kicad/demos`). `open_board` with no name lists the boards in it. `save_board` writes into
  `perfboard-out/` in it (and nowhere else), so give a folder the adapter may write to; it refuses to save when the
  folder is inside the repo's `third_party/`, as the default is.
- `--no-save`: leave `save_board` and `bug_report` out, the two tools that write into `perfboard-out/` (the
  head-to-head's runs use it, so their tools stay as measured).
- `--no-freerouting`: offer perfboard's in-house router only (the container image, which has no Freerouting, starts the
  adapter so: `packaging/`). `route_board` then has no `router` choice and no `rip_up`, and a route that names
  Freerouting gets a plain "not in this build" answer instead of the build tree's hint (BACKLOG B494).
- `--tools plain`: 10 tools, without the placement search, the refill (M5-T10), the router, pictures, saving, the
  physics estimates (`check_physics`, M5-T19), the calculators and the playbook (the head-to-head's plain arm). `--tools full-no-playbook`: all but the playbook (SK-T10's other arm).
- `--engine unix:/path/to/socket`: use a `perfboard-engine serve` you started; by default the adapter starts its
  own on a private socket and stops it when Claude disconnects.
- `--engine-binary <path>`: the engine to start. The default is the repo's `build/Release/bin/perfboard-engine`.
  The environment variable `PERFBOARD_ENGINE` names another one. Long runs (a count sheet, a route bar) use a
  kept copy under `build/Release/kept/<label>/` this way, so a build beside them can't swap the program under
  them. The variable reaches every tool of the adapter, and the tests too: unset it when the run is over.
- `--schematic` (off by default, so the launch's tool sets stay as measured; in the image since 0.2.0 as
  `IMAGE mcp --schematic`): adds the eight schematic tools to a full set (`save_schematic` only without
  `--no-save`) and, in `full`, the schematic playbook. See "Schematics" below.
- `--journal-out <file>`: write the open board's journal there at open and after every change (D1-T17, B165):
  `perfboard-engine replay <board> <file> --save-copy <new.kicad_pcb>` then rebuilds the board the session made.

**Long tools.** `route_board` takes minutes on a big board (One-Air-Max about 6 minutes; its default limit is
10 minutes, `time_limit_s` up to 30). Claude Code stops waiting for a tool after its own time-out; raise it when
you start Claude Code, in milliseconds:
```bash
MCP_TOOL_TIMEOUT=1800000 claude
```

## Add it to Claude Desktop (Windows, the engine in WSL)
In Claude Desktop's `claude_desktop_config.json` (Settings, Developer, Edit Config):
```json
{
  "mcpServers": {
    "perfboard": {
      "command": "wsl.exe",
      "args": ["-e", "/home/<you>/perfboard/adapters/mcp/run.sh"]
    }
  }
}
```
Add `"-d", "<distro>"` before `"-e"` if the engine is not in your default WSL distro. Restart Claude Desktop;
perfboard's tools then appear in a chat's tools menu.

## Schematics (M8b-T9, `--schematic`)
The engine draws a schematic from ops by meaning and proves every change (`src/perfboard/schematic/README.md`);
these tools drive it. Each is one engine call; a refusal is a tool error with the engine's codes and hints, and
nothing changed. The engine holds one session at a time, so one design is open at a time: `open_schematic`
closes the open board, and `open_board` closes the schematic. A design with changes not saved is closed only
with `discard` true (both tools take it beside the schematic tools); otherwise the open is refused
(`UNSAVED_DESIGN`), since a schematic's work can't be brought back (B536). The answer names what it closed.
- `open_schematic`: `name` starts a new, empty project (its saved files get the name); `project` opens a KiCad
  project inside the board folder read only (ERC, sheets, pictures and saving work; changes answer
  `READ_ONLY_PROJECT`); with neither, it lists the projects.
- `apply_schematic`: a list of ops by meaning (`add_sheet`, `add_symbol` with the symbol's KiCad text or a
  `library_name` given earlier, `set_fields`, `connect` pins to a net by name, `disconnect`, `name_net`,
  `mark_no_connect`, `remove_symbol`), each with an `id`, `rationale` and `sources`; `@<id>` names a part added
  in the same call. All or nothing. The answer: the revision, that the proof passed, each reference given, each
  op's notes, the nets left with one pin, the `PWR_FLAG`s added and why. A refusal lists every refused op with
  its code and hint, and the proof's findings when the drawing was refused (`PROOF_FAILED`). A `connect` with an
  empty `net` makes a net with no name (2 or more pins on one sheet, no power pin; the note gives the engine's
  `N$` name, `name_net` names it later; `NAME_NEEDED` says when a name is needed). Each change places only its
  own new parts and draws wires step by step; it never moves an old part.
- `layout_schematic` (M8b2-T8): the named sheets (`/` the root page; none: every page) laid out again at once by
  the tidy rules, one revision of its own that `undo_schematic` takes back. Every part on those sheets may move;
  the design does not change; other sheets stay as they are. Its words tell the AI to call it once the design is
  in and before a person looks, not after every change. The answer: the engine's note (the sheets, their parts),
  that the proof passed, each page that grew or shrank. A step-by-step `SHEET_FULL`'s hint names it for one
  sheet; the playbook says it rarely cures that refusal (measured, the plan's "M8b2-T8 notes").
- `run_erc`: KiCad's ERC; errors and warnings apart, each type's count, the checks it could NOT run with why
  (never left out), the checks the project turns off, its exclusions apart, then the first findings (errors
  first) with their pins, labels and sheets, `max_findings` of them.
- `schematic_sheet`: one sheet's parts, nets, labels and power symbols, no-connect pins and the sheet list
  (the engine's `sheet` query), cut to fit 4 KB with a note.
- `render_sheet`: one whole sheet by KiCad's plotter, PNG (width as `picture`'s) or SVG (not every client
  shows an SVG).
- `undo_schematic`: back to an earlier revision's design and drawing, as a new revision.
- `save_schematic`: the sheets and project file into `perfboard-out/<folder>/` with a folder name the user
  gives; a name that is taken is refused, nothing is ever written over, and a failed save removes what it
  wrote. Since M8b3-T6 the files are for the user's KiCad, made by KiCad's own downgrade in the engine as
  `save_board`'s are: for an opened project, the oldest release that reads its root sheet; for a new
  schematic, KiCad 10.0. Files newer than every release stay in the newest format, and so does a copy KiCad
  would cut down, unless `accept_loss` (after the user agreed to the losses the answer named). The answer
  says which KiCad the files were saved for and which KiCad opens them; that `.kicad_prl` (KiCad's view
  settings) is not copied (B528); and, for an opened project, that the copy is what KiCad's loading made of
  the user's files (an older sheet may differ in more than its version, B516).
- `schematic_playbook` (full set; also an MCP prompt): `playbook/schematic.md`, the order of work and the rules
  (symbols from the datasheet, references, nets by name, power nets and flags, the proof, laying sheets out
  again, ERC, what part 1 can't do), each with why, its check and its source. `tests/test_schematic.py` checks that every code it
  names is a string in the engine's code and every tool it names exists.

Code: `schematic.py` (the ops' shapes, the transaction made from them, the answers), the `Workbench`'s
schematic methods in `tools.py`, `saving.save_named`. Tests: `tests/test_schematic.py` (a fake engine), `tests/test_layout_schematic.py` (the re-layout, the same fake);
`tests/live_schematic.py` draws the beacon-like design through the tools on a running engine (the M8b plan's T9
note has its results).

## How it works
- `version.py`: the `--version` sub-command (L1-T10); `engine.chosen_engine_binary` is the engine it and `doctor`
  name. `schematicpart.py`: whether the schematic worker beside that engine is here and starts (both say it).
- `demo.py`: the `demo` sub-command (B686): copies KiCad's multichannel demo into `perfboard-demo/`, never over
  anything. It reuses `doctor.py`'s check of the `third_party/` folder; `__main__.py` hands it its own words.
- `reporting.py` and `privacy.py`: `bug_report`'s zip (L1-T7) and the one place that names what of this machine and
  user must not reach a shared text (`doctor` uses it too).
- `src/perfboard_mcp/server.py`: the MCP tools (`mcp` package, stdio). `tools.py`: what each tool does, on one
  `Workbench` (the engine, the open board, its undo history). `calculators.py`: the calculators' arguments, their
  engine requests and their answers (SK-T8). `playbook/`: the layout playbook (`layout.md`) and its reader (SK-T9).
  `kicadnames.py` (B837): every answer, error and progress line passes it in `server.py`, so a name reads as
  KiCad shows it (`{slash}` as `/`); B848: but a net whose name reads like another's (the open board's
  `OpenFacts.read_alike_nets`) stays in KiCad's form (its readable form in brackets, dropped when they would take
  an answer past 4 KB), and a naming fault leaves the answer as it was. `answers.py`: units (mm, degrees), layer names,
  limits and the text answers (each at most 4 KB; `physics_answer`: check_physics' answer, M5-T19). `engine.py`: the `serve` process and the async gRPC client.
- **Placement is experimental (L1-P3).** The launch is "route and check the board you placed". `place_parts`'s description starts with "EXPERIMENTAL". Since L1-P1, before it commits, KiCad's clearance, short and hole-clearance checks judge the parts it moved on a private copy of the board: a try with a new finding is not committed (it takes the next best clean try by cost, or refuses "not legal: copper" with the parts named); pours, the old tracks and the other DRC types are not judged then, so always check the result with `check_drc` with no parts. On a board packed tighter than our rule allows (roughly: no two parts' courtyards may meet) it may refuse, or leave parts further apart than a designer would. Since L1-P2 a refusal by the search's own rules names each part still breaking one, the rule (overlap, the gap, off the board, a placement area, a keepout, an edge rule) and the other part or area, and says how many of the parts it moves already broke a rule before the job (measured on the session's board when the job started, which after an earlier `place_parts` or `move_parts` is perfboard's own placement); then it says "packed tighter than our rule allows" when parts were too close, offers no more seeds, and offers keeping the board as placed (telling the user it was not placed), trying fewer parts (it may still be refused), or telling the user. It never says which parts have room: it does not know. More seeds (twice the job's) are offered only when the parts kept the rules before the job. On a board that is already placed, route and check it as placed first; place parts only when the user asks (a task that asks for placement counts as asking). The open answer's "Next:" line lists `route_board` before `place_parts`, and the playbook's order of work says the same. `move_parts` is not experimental. The plain tool set (`--tools plain`) has neither the search nor these words, as it was measured.
- **The physics estimates (M5-T19).** `check_physics` asks the engine's `Analyze` for power loops, the return path
  and tracks too thin (the last only when the AI gives each net's current with its source; a net with none reads
  "not checked"). Its answer gives every check asked: its summary, its findings worst first (the room shared between
  the checks, the rest counted), and one line "an estimate, not a measurement: ..." with the engine's brief sentence
  of what it can't know. With `details` true, the full list of what it can't know (never cut), its rules of thumb
  and sources; a check whose full list doesn't fit beside the others is named with how to ask for it alone. Stale pour fills are said first. It is in both
  full sets and the image's, not in the plain one. Rules and examples: `docs/design/mcp-tools.md`, "The physics
  answer".
- One board at a time (the engine's rule): `open_board` closes the board that was open. Every change is one
  revision; `undo` steps back through the changes made in this session.
- `open_board` runs one full DRC (BACKLOG B609, M5-T11), so the first `move_parts` already says what its change
  made new or fixed (an edit's quick check compares with the last full DRC); the open answer gives its counts
  ("full DRC at open: N errors, M warnings"). If that DRC fails, the board still opens with no base, as with no
  DRC at open, and the answer says the first move can't say what it made new and why. It costs one full DRC at open:
  0.48 s on One-Air-Max, 1.1 s on tinytapeout, 7.7 s on vme-wren and 14.7 s on Jetson (M5-T11's run `t11h-proof`, the
  cloud machine, not a quiet time).
- **Warnings at open (L1-T4):** the open answer is the board (copper layers, parts, metrics), then one plain warning
  line for each thing the launch doesn't claim (6 or more copper layers; the board's own pair or length rules;
  BGA-class parts; no closed outline; a rules file KiCad's DRC couldn't read; pours whose fill order perfboard chose,
  B613), then the DRC line. Each says what it means for the user. The facts are the engine's
  (`SessionInfo.open_facts`). A board file newer than our KiCad (`answers.NEWEST_FILE_VERSION`, the pin's own
  version, checked against the pin by a test) is refused before the engine sees it, with both versions
  (`BOARD_TOO_NEW`), and the open board stays open. That table and `answers.KICAD_RELEASES` stay in the adapter because
  they are read before a session exists (the engine's facts come with a session, B667): `tests/test_engine_facts_engine.py`
  checks both against the built engine's facts. The rules and texts: docs/design/mcp-tools.md, "Warnings at
  open".
- **Shared IDs (L1-F3, B612):** a board whose parts, tracks or vias don't all have an ID of their own (two items
  with one ID, or the all-zero ID KiCad reads as "no item") gets a warning at open that names them, and
  `move_parts`, `refill_zones`, `place_parts` and `route_board` refuse on it with one line (`SHARED_ITEM_IDS`)
  before the engine is asked: the engine finds items by their ID to change, undo, check and record an edit, so
  an edit could land on another item. The engine refuses such a change by itself too. The views, `check_drc`,
  `picture` and `bug_report` go on. The fix is the user's, in KiCad: open the board in the PCB editor and save it
  there (KiCad gives repeated IDs new ones when it opens a board, as its Tools > Repair Board does); an item left
  with the all-zero ID needs a new one: cut a part and paste it back in the same place, or delete a track or via
  and draw it again. A board where two parts share one ID doesn't open at all (the
  engine's model keeps parts by ID): `open_board` answers `SHARED_ITEM_IDS` with the same fix. The texts:
  docs/design/mcp-tools.md, "Warnings at open", item 8.
- `route_board` with `existing_tracks: auto` (the default) starts from an empty board if any part moved since the
  board's tracks were made (when it was opened, or by the last route), and keeps them otherwise (BACKLOG B155).
  The router is perfboard's in-house router by default (`router: in-house`; M7b-T16, the user's Q26 a);
  `router: freerouting` still works, and only Freerouting does `rip_up` (the in-house router refuses it). Its
  known shortcomings: more vias than Freerouting on denser boards (B402), and a big board not finished
  (kit-dev-coldfire, 538 connections: 7 to 10 % left, B430); see docs/design/mcp-tools.md. The old value
  `router: loom` is still accepted (scripts and saved runs use it) and means the same router, but the tool no
  longer names it (B687: "Loom" is the internal name, and no text a user reads holds it; a test checks that).
- **The route answer (L1-R1):** what the route joined (with kept tracks also what this route joined); the
  revision line; then `left: N connections (KiCad's count after the route, its pours refilled)`, the only number
  in the answer that reads as "left"; then each open connection by net and end to end (`- +3.3V: U102.68 to
  U102.81 (6.649 mm)`), power and ground first, then the longest: power, ground and other nets with a pour get "if
  this net has its own pour on another layer, add a via from the pin to that pour in KiCad (never to another
  net's pour); if not, draw the track by hand; a fine-pitch pin may need a thinner track than its net class asks
  for", signal gets "draw these by hand in KiCad". Up to 20 are named (fewer if the answer would pass 4 KB), then
  `K more not named here: <nets>` and "show_unrouted lists them, the longest first, as many as fit in one answer;
  show_net NET lists one net's open connections"; then `what is wrong: run check_drc with no parts (KiCad's full
  DRC of the whole board); before you order, run DRC in KiCad too`. The router's own-count line says `its plan did
  not draw N (KiCad's count above is what is left)` (B419). A route not taken starts with `nothing changed: ...` and `the
  route that was not taken would have left N (KiCad's count)`. The list is the unrouted view (`show_unrouted`'s),
  the kinds the engine's net roles (the decoupling view); if reading them fails after the route, the answer says
  so and keeps the counts and the revision. It can't yet say where a net's pours are (B660) or which power pins
  leave their pad thinner than their class (B661). Every text and when it shows: docs/design/mcp-tools.md, "The
  route answer". Its engine test on kit-dev-coldfire (a 3-minute route) runs only with `PERFBOARD_LONG_ROUTE=1`
  (marker `long_route`, B663).
- `save_board` (L1-T2, `saving.py`): the board as it is now, from the engine's `Export`, as a new KiCad project in
  `<board root>/perfboard-out/<board>-<n>/` with the session's journal and the project's footprint library table
  (its `${KIPRJMOD}` libraries pointed back to the board's own folder). Each save is a new folder, every file is
  made new (never over anything), and a save that fails part way removes what it wrote. Since L1-T3 the board,
  its project and rules file are saved for the KiCad release of the file the user gave (its `(version N)`, read
  at `open_board`: 9.0 or 10.0, through `Export`'s `kicad_target`, KiCad's own downgrade in the engine), the one
  board file in the folder; a nightly's file, or a board KiCad would have to cut down, is saved in the newest
  format, and the answer names the losses; `accept_loss: true` (only after the user said yes) then writes the
  copy for their KiCad with them (B489). The answer says which KiCad opens the
  board, from the saved file's own version. `libtable.py`: the library table's reader, which changes only
  `(uri ...)` values.
- Two checks around saving (L1-T3), run from scripts: `src/d1demo/roundtrip.py` (`scripts/roundtrip-check.sh`:
  what an untouched board's round trip through the engine changes, kind by kind) and `src/d1demo/opencheck.py`
  (`scripts/kicad-open-check.sh`: L1's exit check 7, boards saved by `save_board` opened in KiCad 9.0's and
  10.0's own container images, each board routed with its tracks cleared and with the engineer's tracks kept).
- A change the engine refuses is a tool error, with nothing changed. The adapter stops its engine on exit, and
  at once on SIGTERM.
- `src/headtohead/`: the head-to-head runner (D1-T17, `scripts/head-to-head.sh`): the same Claude model with
  every tool and with `--tools plain`, each run's board rebuilt from its saved journal and judged by the runner
  (`settings.py`: the model, boards, limits and prompt; `runs.py`: one run and its judgement; `table.py`: the
  table from the saved files alone; `engine_cli.py`: the engine's `run`, `replay --score` and `hello`). Its runs
  start the adapter with `--no-save`, so the arms keep the tools they were measured with (L1-T2).
- `src/d1demo/`: D1's demo (D1-T18, `scripts/d1-cycle.sh`, `scripts/d1-demo.sh`): one cycle over gRPC with every
  step timed (`cycle.py`), the three-row tables, the timed runs and the saved boards (`demo.py`), KiCad's own
  `kicad-cli` DRC on them (`kicad_check.py`), and the self-contained page `docs/demo/d1/index.html` (`page.py`).
  D1c's route bar (`routebar.py`, `scripts/route-bar.sh`, D1c-T2, T2c): our placement against the engineer's under
  the same Freerouting, several runs at a time (`--jobs`), with the medians and the verdict (`bartable.py`,
  `docs/build.md`); `--router loom` (M7-T6) routes both with Loom (the internal name of perfboard's in-house router, B687).
  M7b's count sheet (`countsheet.py`, `scripts/loom-count.sh`, M7b-T3): Loom routes each chosen placement twice
  and one table shows the counts (left, vias, copper findings, the track list's hash; the two hashes must be
  equal and not empty, or the sheet is VOID) beside Freerouting's saved rows and an earlier sheet. A saved row
  is shown only if it is Freerouting's and the same placement; the sheet says which files it came from and
  with which commits. It refuses the held-out seeds. `--engine` names a kept copy of the engine, which must be
  under `build/Release/`. `--fallback on|off` (M7b-T8) sets Loom's fallback in every route job (left out: the
  engine's default, off); the sheet's "Router:" line says which, and with `off` a run whose fallback still tried
  something (an engine from before the switch) goes into the "Check:" line. Output:
  `build/loom-count/<label>/` (`runs.jsonl`, `made.json`, `sheet.md`). The MCP tool `route_board` doesn't take
  the switch yet.
  M7b's time ratio (`loomab.py`, `scripts/loom-ab.sh`, M7b-T13): kept engines (`--base`, `--engines`) route the
  same placements in turns, one route at a time, by `perfboard-engine run` (so Loom 1.0 works too); the
  engine order turns by one each round, so warming up favours none. The table shows ratios to the base of
  the same round, their median and spread, never seconds (seconds on the console say "(not a result)"). It
  refuses to start when the 1-minute load is 1.0 or more, or other heavy work runs (another perfboard
  engine, ninja, cc1plus, ctest, clang-tidy, java, a loom-count or count sheet run; one look at `/proc`)
  (`--busy-ok`: not a result). The placement's HPWL stands in for a digest of the placement. Output:
  `build/loom-ab/<label>/`.
  M7b's one tuning round (`loomtune.py`, `scripts/loom-tune.sh`, M7b-T14): the plan's 16 price settings (read
  from its table), each once on the six tuning placements, by `perfboard-engine run` with
  `--loom-via-prices` and `--loom-pass-prices`, several at a time (counts do not depend on the load); the
  table of left / vias beside Freerouting's saved rows, and the pick by the frame's order (the plan's "T14
  rule"). No pick if the round is partial, void (a clock limit, the fallback on, other placements) or a
  Freerouting row can't stand. Output: `build/loom-tune/<label>/`.
  M7c's via sheet (`viasheet.py`, `viacount.py`, `boardfile.py`, `scripts/loom-vias.sh`, M7c-T3): where Loom's
  vias come from, placement by placement (the M7c plan's "The count's items" 1 to 7), and gate GA's shares. Two
  halves, kept apart: `make` (heavy, for the build machine) routes each placement by `perfboard-engine run`
  (the trace exists only there): Loom three times, twice with `--loom-trace` and `--save-copy` and once plain
  (one track list hash, or the sheet is VOID), and Freerouting once by name with `--save-copy`, then our pinned
  `kicad-cli`'s DRC of its copy, zones refilled (`--no-freerouting` skips it; `--freerouting-file
  <board>-<placement>=PATH` or `--freerouting-from DIR` take saved run outputs and replay them for the copy).
  Before any route it checks that Freerouting is where the engine looks for it and that kicad-cli has
  `_pcbnew.kiface`. The request files are made at run time in the run folder. It refuses the
  held-out rows (`boards.HELD_OUT_SEEDS`: One-Air-Max's seeds 4 and 5, Q32 a; the count sheet uses the same
  list). `--add` routes into an existing folder only the runs it lacks; `--expect-sheet` records a count
  sheet's hashes to compare with (one that differs makes the sheet VOID). `read` (light, no engine) writes
  `sheet.md` and `sheet.json` from the folder alone: it reads the trace, both journals (Loom's track list,
  Freerouting's session), the saved copies (a small s-expression reader, `boardfile.py`), the DRC report and
  the shipped board. Which vias a connection carries comes from the final copper (each via goes to the first
  connection, in drawing order, whose path between its pads uses it; vias on no path are "unassigned"): the
  trace counts only the path each try drew (`viacount.py`'s header). The trace gives the stage only where the
  drawing surely stands; the rest is "stage not known", a bucket of its own in gate GA. A trace from an
  engine with BACKLOG B438's new lines (`new_vias` on each try, `final_via` and `final` lines at the end,
  `planned_vias`) names the line that drew every via and each connection's chain as the engine walked it:
  then each via gets its own stage (one connection's vias can split over causes), the paths are the engine's
  chains, and a self-check of those lines voids a placement they don't fit; an older trace reads as before.
  No time is shown. Output: `build/loom-vias/<label>/`.

## Checks
- `scripts/lint.sh`: ruff and `mypy --strict` (when the venv exists).
- `scripts/test.sh`: the unit tests (`pytest -m "not engine"`).
  `tests/test_issue_form.py` parses the GitHub issue form with PyYAML, a **dev** dependency in `pyproject.toml` (not
  the image's). Until `uv lock` has been run with network (so `uv.lock` has it) and `scripts/mcp-setup.sh` has synced the
  venv, the module is missing and those tests skip (BACKLOG B676).
- `scripts/smoke.sh`: the scripted MCP sessions on multichannel (`pytest -m "engine and not kicad_cli"`, D1
  exit check 18) and the head-to-head's judgement of a run from its journal; then (step 9b) `save_board`'s
  saved board in kicad-cli built from our pinned KiCad, with the same DRC counts (`pytest -m kicad_cli`, L1-T2).
