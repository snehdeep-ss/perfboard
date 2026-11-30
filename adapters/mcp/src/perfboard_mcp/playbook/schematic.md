# Schematic playbook

How to draw a schematic with the perfboard tools (M8b part 1), by meaning: sheets, parts and named nets, never
places. Plain Markdown, for any model. Each rule has four parts: the rule; why; the check (a perfboard tool, a
refusal's code, or "none yet"); and its source. Every rule is about what this engine does, so most sources are
perfboard's own rules for it. A refusal's code (in capitals) comes back in the tool's answer with a hint.

## order: The order of work

1. `open_schematic` with `name` starts a new, empty project; its saved files get that name. With `project` it
   opens an existing KiCad project read only (section limits). With neither, it lists the projects. One design
   is open at a time: opening a schematic closes the open board, and `open_board` closes the schematic. A
   design with changes not saved is not closed unless you pass `discard` true: save it first, or ask the user.
   A schematic's work can't be brought back once it is closed.
2. Know the design before the first op: each part by its role, its symbol checked against the datasheet's pin
   table (section symbols), each net by name (section nets), each power rail's name, voltage and what feeds it
   (section power). Never invent a pin, a value or a source.
3. Sheets first: one `add_sheet` per block (`radio`, `power`), in the first `apply_schematic`.
4. Then one `apply_schematic` per block: its parts (`add_symbol`) and their connections (`connect`) together,
   each op with its `rationale` and `sources`. About ten calls draw a 30-part design.
5. Read each answer: the references the engine gave, its notes, the `PWR_FLAG`s it added and why, and that the
   proof passed (section proof). A refusal changed nothing: mend the ops it names and send the call again.
6. When the design is whole: `run_erc`. Mend what it finds (section erc); mark the pins meant to stay open
   (`mark_no_connect`).
7. Before a person looks: `layout_schematic` once, every page (section tidy). Every part may move.
8. Look: `schematic_sheet` for each sheet (its parts, nets and labels), `render_sheet` for a picture.
9. When the user wants the files: `save_schematic` into a new folder the user names.
10. Tell the user what part 1 can't do yet (section limits) and which checks ERC did not run.

## symbols: Symbols, from the datasheet

- **Rule:** Give each new symbol as KiCad's own text: one `(symbol "Lib:Name" ...)` with its pins, as a KiCad
  library holds it, in `add_symbol`'s `symbol_text`. A later part of the same symbol names it by `library_name`.
  - **Why:** the engine has no symbol library of its own; it reads the text with KiCad's parser.
  - **Check:** refusals `BAD_SYMBOL`, `UNKNOWN_SYMBOL` (a `library_name` this session was not given)
  - **Source:** perfboard, src/perfboard/schematic/README.md, section "The planner (M8b-T5)" (its codes table);
    perfboard, src/perfboard/kicad_sch/README.md, section "Main types" (symbols made from their texts by
    KiCad's own parser)
- **Rule:** Check every symbol's pins against the datasheet's pin table before you add it: each pin's number,
  and its type (a supply pin `power_in`, a regulator's output `power_out`). Cite the table's page in `sources`.
  - **Why:** the engine checks only that pins exist and that ERC agrees with their types; it can't know that a
    pin map is wrong.
  - **Check:** none yet
  - **Source:** (practice); perfboard, src/perfboard/schematic/README.md, section "The planner (M8b-T5)" (its codes
    table: the pin checks)
- **Rule:** One text per library name: two parts of one symbol use the same text (or `library_name`).
  - **Why:** KiCad keeps one symbol per name in a schematic.
  - **Check:** refusal `SYMBOL_TEXT_DIFFERS`
  - **Source:** perfboard, src/perfboard/schematic/README.md, section "The plain drawing (M8b-T6; replaced by M8b2-T7)"
- **Rule:** Symbols part 1 refuses: a power symbol (`(power)`), a symbol that `extends` another, two pins with
  one number (stacked pins), a hidden `power_in` pin, a pin end off the 1.27 mm grid, more than 2,000 pins.
  Give such a part as a plain symbol with each pin its own number, on the grid.
  - **Why:** power comes from net names (section power); the others the drawing or the proof can't hold yet.
  - **Check:** refusals `POWER_SYMBOL_NOT_A_PART`, `BAD_SYMBOL`, `HIDDEN_POWER_PIN`, `PIN_OFF_GRID`
  - **Source:** perfboard, src/perfboard/schematic/README.md, section "The planner (M8b-T5)" (its codes table)
- **Rule:** Fields: `Value`, `Footprint` as `lib:name`, `Datasheet`, `Description`, and your own (`MPN`,
  `LCSC`). KiCad's own names in KiCad's spelling (`Value`, not `value`). Never `Reference`: the engine gives it.
  `set_fields` changes them later; an empty value removes a field of yours.
  - **Why:** KiCad's fields have fixed names; the footprint is not checked against a library yet.
  - **Check:** refusals `BAD_FIELD`, `BAD_FOOTPRINT_ID`, `REFERENCE_IS_ENGINES`
  - **Source:** perfboard, src/perfboard/schematic/README.md, section "The planner (M8b-T5)" (its codes table)

## references: References

- **Rule:** Give only the prefix (`R`, `C`, `U`, `SW`: 1 to 8 capital letters). The engine gives the number: one
  more than the highest that prefix has now. To name a part added in the same call, write `@` and its op's `id`
  (`@add_U1`); after the call, use the reference the answer gave.
  - **Why:** the number isn't known before the engine gives it; the same calls always give the same numbers.
  - **Check:** refusals `BAD_REFDES_PREFIX`, `UNKNOWN_REF`
  - **Source:** perfboard, src/perfboard/schematic/README.md, section "The planner (M8b-T5)"

## nets: Connections by net name

- **Rule:** Join pins by `connect` with a net name and the pins by their numbers. A new name makes a new net;
  more pins can join a net in later calls. Give every net a name a person reads (`SDA`, `LED_R`).
  - **Why:** the name is what a person reads on the drawing: the engine draws a power net with power symbols,
    and any other named net with one label on each wired piece (a global label when the net is on 2 or more
    sheets, else a local one); the proof compares the name exactly.
  - **Check:** `schematic_sheet` (its nets and labels)
  - **Source:** perfboard, src/perfboard/schematic/README.md, section "The planner (M8b-T5)" (its rules: names
    compared exactly, a net with local labels by the one name KiCad gives it); perfboard,
    src/perfboard/schematic/README.md, section "The readable drawing's wires (M8b2-T6a-2)" (W5: one label a piece)
- **Rule:** A pin is on one net. To move it, `disconnect` it first. `name_net` renames a net, and never to a
  name another net has: joining two nets is done pin by pin.
  - **Why:** no op joins two nets by accident.
  - **Check:** refusals `PIN_ON_OTHER_NET`, `NAME_TAKEN`
  - **Source:** perfboard, src/perfboard/schematic/README.md, section "The planner (M8b-T5)" (its codes table)
- **Rule:** Net names: 1 to 256 bytes, no `/`, no `${`, no bus forms (`[`, `]`, `{`, `}`), and not KiCad's own
  forms (`Net-(`, `unconnected-(`, a leading `/`, `N$`).
  - **Why:** KiCad would change such a name in its netlist, or read it as a bus or a variable.
  - **Check:** refusals `BAD_NAME`, `BUS_NOT_SUPPORTED`, `RESERVED_NET_NAME`
  - **Source:** perfboard, src/perfboard/schematic/README.md, section "The planner (M8b-T5)"

## power: Power nets, flags and open pins

- **Rule:** Name rails as KiCad does: `GND`, `GNDA`, `VCC`, `VDD`, `VBUS`, `VBAT`, `+3V3`, `+5V`, `-12V`. A net
  is a power net when its name is one of these (`GND`, `GNDA`, `GNDD`, `GNDPWR`, `Earth`, `VCC`, `VDD`, `VEE`,
  `VSS`, `VBUS`, `VBAT`, or a sign, digits, `V`, digits) or a pin on it is `power_in` or `power_out`. The engine
  draws a power symbol of the net's name on each of its pins: don't add one.
  - **Why:** power comes from net names, so no power symbol can sit on the wrong net.
  - **Check:** `schematic_sheet` (labels of kind power)
  - **Source:** perfboard, src/perfboard/schematic/README.md, section "The planner (M8b-T5)" (power nets)
- **Rule:** Don't try to add `PWR_FLAG`. The engine adds one on a power net with no `power_out` pin only where a
  connector (`J`, `P`) or a battery (`BT`) pin is on it: a rail fed from outside. The answer says where and why.
  Anywhere else ERC's "power pin not driven" stays: find what should feed that rail.
  - **Why:** a flag on a rail nothing feeds would hide a real mistake.
  - **Check:** `run_erc`
  - **Source:** perfboard, src/perfboard/schematic/README.md, section "The planner (M8b-T5)" (power nets: where
    a PWR_FLAG goes)
- **Rule:** A rail fed through a passive part (a jumper, a ferrite, a fuse, a diode, a switch) from a rail that
  is driven keeps "power pin not driven" in part 1: a known gap of the engine, not your mistake. Tell the user.
  Never change a pin's type in a symbol to quiet ERC: the symbol must match the datasheet.
  - **Why:** the engine adds `PWR_FLAG` only where a connector or battery feeds a rail.
  - **Check:** `run_erc`
  - **Source:** perfboard, src/perfboard/schematic/README.md, section "The planner (M8b-T5)" (power nets)
- **Rule:** A `PWR_FLAG` the engine puts on `GND` (a connector's ground pin) is a power output, so ERC may
  report `pin_to_pin` where a chip's output pins are tied to `GND`. That too is a known gap: tell the user.
  - **Why:** KiCad's flag counts as a power output, and an output on a power output is an ERC error.
  - **Check:** `run_erc`
  - **Source:** perfboard, src/perfboard/schematic/README.md, section "The planner (M8b-T5)" (power nets);
    perfboard, tests/schematics/beacon-like/README.md, section "Results (M8b-T6)" (U3.31 with the GND `PWR_FLAG`)
- **Rule:** Mark each pin meant to stay open with `mark_no_connect`; never a `power_in` pin, never a pin on a
  net. A pin on no net and with no mark stays open, and ERC reports it.
  - **Why:** an open pin is either meant (marked) or a mistake (ERC finds it).
  - **Check:** refusals `NO_CONNECT_ON_POWER_PIN`, `PIN_ON_NET`; `run_erc`
  - **Source:** perfboard, src/perfboard/schematic/README.md, section "The planner (M8b-T5)" (its codes table);
    perfboard, src/perfboard/kicad_sch/README.md, section "Main types" (RunErc)

## proof: The proof after every call

- **Rule:** Each `apply_schematic` is all or nothing. The engine checks the ops, draws them, and then proves the
  drawing: KiCad's netlist of it must equal the design. An answer that says "the proof passed" is drawn right.
  - **Why:** the drawing can't drift from the design unseen.
  - **Check:** `apply_schematic` (its answer)
  - **Source:** perfboard, docs/adr/0030-schematic-in-a-worker-program.md, section "Decision", point 6;
    perfboard, src/perfboard/kicad_sch/README.md, section "Main types" (SchematicEditor: one push, then the
    proof, and a failed proof is undone)
- **Rule:** A refusal changed nothing. It lists every refused op with its code and hint: mend those ops and send
  the whole call again (an op that names a part a refused op would have added is refused too).
  - **Why:** a half-made change would leave a design you didn't ask for.
  - **Check:** the refusal's codes
  - **Source:** perfboard, src/perfboard/schematic/README.md, section "The planner (M8b-T5)"
- **Rule:** `PROOF_FAILED` (the proof's findings name the nets and pins) is the engine's drawing failing, not
  your design: tell the user, with the ops. `DRAWING_OVERLAP` for stacked pins (several pins of a part that end
  at one point) on different nets is yours: read the hint, and put those pins on one net in the same call, or
  use a symbol with one pin at each point. Any other `DRAWING_OVERLAP`, and `INTERNAL`, are the engine's: tell
  the user. `SHEET_FULL` has two cases, and its message says which: a new part that found no free place (put
  the new parts on another sheet with `AddSheet`), or a name, power symbol or field that no longer fits where
  it stands (a shorter name, or leave that change out). The hint names the cure, and also `layout_schematic`
  for that sheet (section tidy: it rarely helps).
  - **Why:** the drawing is the engine's, but KiCad joins pins that end at one point; a change never moves
    what is drawn, so a new part or a longer name needs free room beside it.
  - **Check:** the refusal's codes
  - **Source:** perfboard, src/perfboard/schematic/README.md, section "The step-by-step drawing (M8b2-T7)"
- **Rule:** `undo_schematic` goes back to an earlier revision's design and drawing, as a new revision.
  - **Why:** the engine keeps every accepted call in its record and replays it up to that revision.
  - **Check:** `undo_schematic` (its answer)
  - **Source:** perfboard, src/perfboard/schematic/README.md, section "The journal (M8b-T7)"

- **Rule:** If an answer says `WORKER_DIED` or `WORKER_TIMEOUT`, the session is gone, and its record with it:
  `open_schematic` again and send every call again, in order. Keep your calls until the schematic is saved.
  - **Why:** each schematic session runs in a program of its own, which holds the record; nothing replays it
    into a new session yet.
  - **Check:** the refusal's codes
  - **Source:** perfboard, src/perfboard/kernel/README.md, section "Main types" (`SchematicWorker`)

## tidy: Laying sheets out again

- **Rule:** Call `layout_schematic` once the design is in and before a person looks at it (`render_sheet`,
  `save_schematic`), not after every change. With no `sheets` it lays every page out again at once by the tidy
  rules, the root page too (`/` names the root page). Every part on the sheets it is given may move; the design
  does not change, other sheets stay as they are, and the proof runs as for every call.
  - **Why:** a change places only its own new parts and never moves an old one, so a sheet drawn change by
    change is looser than one laid out at once.
  - **Check:** `layout_schematic` (its answer names the sheets, and each page that grew or shrank)
  - **Source:** perfboard, src/perfboard/schematic/README.md, section "The re-layout op (M8b2-T8)"
- **Rule:** It is one revision of its own: `undo_schematic` to the revision before it brings the old drawing
  back. Tell the user the parts moved, and look again with `render_sheet`.
  - **Why:** the engine keeps it in its record like any call, and an undo takes the drawing from the record.
  - **Check:** `undo_schematic` (its answer)
  - **Source:** perfboard, src/perfboard/schematic/README.md, section "The re-layout op (M8b2-T8)"
- **Rule:** After a `SHEET_FULL` whose hint names `layout_schematic`, you may lay that one sheet out and send
  the same call once more. It rarely helps (measured: 2 of 92 such refusals cured in the engine's seeded
  runs): a re-layout makes room for the names the sheet has now, not for the longer one the change brings. Refused
  again: use the hint's first cures (a shorter name, another sheet) or leave the change out, and tell the user.
  From `layout_schematic` itself, `UNKNOWN_SHEET` lists the sheets there are, and `SHEET_FULL` means a sheet
  does not fit even A1: move parts to another sheet.
  - **Why:** the engine never lays a sheet out by itself: it moves every part, so the caller decides.
  - **Check:** the refusal's codes
  - **Source:** perfboard, src/perfboard/schematic/README.md, section "The re-layout op (M8b2-T8)"; (practice,
    measured by perfboard)

## erc: ERC

- **Rule:** Run `run_erc` when the design is whole, and mend every error before you call the schematic done. It
  is KiCad's ERC as `kicad-cli sch erc` runs it, with every severity.
  - **Why:** ERC finds what the proof can't: pins left open, rails nothing feeds, outputs that fight.
  - **Check:** `run_erc`
  - **Source:** perfboard, src/perfboard/kicad_sch/README.md, section "Main types" (`RunErc`)
- **Rule:** Read the "NOT checked" lines: checks the engine can't run yet, each with why (the ones that need the
  footprint libraries). No finding of those types does not mean none: say so to the user.
  - **Why:** a check left out is never the same as a check passed.
  - **Check:** `run_erc` (its "NOT checked" lines)
  - **Source:** perfboard, src/perfboard/schematic/README.md, section "The ERC JSON form (M8b-T4)"
- **Rule:** `lib_symbol_issues` warnings (a symbol not found in a library) are expected while symbols travel as
  text: the project has no symbol library of its own. Say so; they are not mistakes in the design.
  - **Why:** KiCad's ERC looks for each symbol in the project's libraries.
  - **Check:** `run_erc`
  - **Source:** perfboard, src/perfboard/kicad_sch/README.md, section "Main types" (`RunErc`)

## limits: What part 1 can't do yet

- **Rule:** Say plainly what part 1 can't do: buses, sheets under sheets (one level under the root), editing an
  opened project (it is read only), blocks from a block library, test points, simulation (no tool), a copy for
  an older KiCad (the saved files are our KiCad's newest format), and the board from the schematic.
  - **Why:** each is a later part of the schematic work; a refusal names it.
  - **Check:** refusals `BUS_NOT_SUPPORTED`, `SHEET_TOO_DEEP`, `READ_ONLY_PROJECT`, `UNSUPPORTED_OP`
  - **Source:** perfboard, src/perfboard/schematic/README.md, section "The planner (M8b-T5)" (its codes table:
    buses, sheets under sheets, blocks, test points); perfboard, src/perfboard/schematic/README.md, section
    "The journal (M8b-T7)" (an opened project is read only); perfboard, adapters/mcp/README.md, section
    "Schematics (M8b-T9, `--schematic`)" (the tools there are, and the saved files' format); perfboard,
    docs/adr/0030-schematic-in-a-worker-program.md, section "Consequences" (the netlist to the board comes later)
- **Rule:** `save_schematic` writes the sheets and the project file into a new folder under `perfboard-out/`
  that the user names, never over a file. KiCad's view settings (`.kicad_prl`) are not copied. The files are
  saved for the user's KiCad by KiCad's own downgrade (an opened project's release; a new schematic's KiCad
  10.0); if KiCad would have to cut something they stay in the newest format, and accept_loss is passed only
  after the user agreed to the losses the answer named. A copy of an opened project is what KiCad's loading
  made of it: a sheet an older KiCad wrote may differ in more than its version.
  - **Why:** the user's own files are never changed; KiCad's load can change an older file; a released KiCad
    can't open the newest format.
  - **Check:** `save_schematic` (its answer)
  - **Source:** perfboard, src/perfboard/kicad_sch/README.md, section "Main types" (`SaveSchematicCopy`,
    `DowngradeSchematicCopy`); perfboard,
    docs/upstream/kicad-schematic-old-file-first-save.md, section "Cause 1: hidden text in a library symbol"
