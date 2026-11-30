# perfboard_kicad_sch

The only library that talks to KiCad's **schematic** code (M8b-T3, ADR-0030). It is the schematic worker's half of
KiCad, as `perfboard_kicad` is the board's: everything above it uses our own types (`perfboard::schematic`).

- **Namespace:** `perfboard::kicad_sch`
- **CMake target:** `perfboard_kicad_sch` (OBJECT library, as `perfboard_kicad`; see "Building programs" below)
- **May depend on:** `perfboard_core`, `perfboard_schematic` and KiCad's schematic libraries (`eeschema_kiface_objects`
  and its link set). **Never the board half** (`perfboard_kicad`, `pcbnew_kiface_objects`): the two never meet in one
  program. Never GUI code: no windows, no `SCH_EDIT_FRAME`, no `TOOL_MANAGER`, but one: `SchematicEditor` holds one
  bare `TOOL_MANAGER` (no view, frame or tools) to make `SCH_COMMIT`s (ADR-0030 point 4, coding standard S-14).
- **Compiled as KiCad's schematic code:** `EESCHEMA` defined (KiCad's schematic unit, 100 nm), eeschema's include
  folders as SYSTEM, never `PCBNEW`.
- **Include as:** `#include "perfboard/kicad_sch/SchematicLoader.hpp"`
- **License:** GPL-3.0-or-later, because it links KiCad.

## Main types
Public (use these from outside the library): `SchematicProgram` (and `WorkerDataFolder()`, `CountTopLevelWindows()`),
`SchematicLoader`, `ExportKicadNetlist` and `ReadDesign` (`SchematicNetlist.hpp`), `SaveSchematicCopy`
(`SchematicSaver.hpp`), `DowngradeSchematicCopy` (`SchematicDowngrade.hpp`), `MakeEmptyProject` (`EmptyProject.hpp`), `RunErc` (`SchematicErc.hpp`), `SchematicEditor`,
`TransactionRunner`, `CompareDrawing` (`DrawingCompare.hpp`), `SchematicSession` (with `MakeNewProjectHeader`, `MakeOpenedProjectHeader`, `AnswerRequest`),
`ViewSheet` and `PlotSheet` (`SchematicSheets.hpp`), `ServePipe` and `TakeStdoutForAnswers` (`PipeServer.hpp`),
`TemporaryFolder` and `ProjectRootIn` (`ProjectFolder.hpp`).
Internal (they include KiCad headers, so only this library's own `.cpp` files may include them): `SchematicPgm`,
`SchematicKiface`, `KicadSchText`, `NewFolder`, `SchematicItems`, `SchematicPush`.

| File | What it is |
|---|---|
| `SchematicProgram.hpp` | Starts KiCad's core for the worker with no windows and stops it when destroyed: wxWidgets with no display, the program object, KiCad's program settings (`KICAD_SETTINGS`, before the library tables), the worker's kiface with the schematic editor's and symbol editor's settings, the global library tables as `kicad-cli` loads them, KiCad's default font. KiCad's config and cache in `WorkerDataFolder()` (the engine's data folder + `schematic/`). One per process. `CountTopLevelWindows()`: a program checks at its end that it is 0. |
| `SchematicLoader.hpp` | Opens a project read only, as `kicad-cli` does (`EESCHEMA_HELPERS::LoadSchematic`: the project file, every sheet, the clean-up commit, connectivity). Seeds KiCad's item-ID generator first (`k_itemIdSeed`), releases KiCad's lock file at once, unloads the project without saving. Every failure is a `core::EngineException` with KiCad's own reason (a parse error is read again, since KiCad's loader swallows it). One at a time. KiCad's loader leaks one bare `TOOL_MANAGER` per load (B518): its pointer never leaves KiCad's function. |
| `SchematicNetlist.hpp` | `ExportKicadNetlist`: KiCad's own netlist exporter (`NETLIST_EXPORTER_KICAD`) with no KIWAY, so no footprint service drops a pin (K8, B513); `ReadDesign`: that text read by `schematic::ReadKicadNetlist`. |
| `SchematicSaver.hpp` | `SaveSchematicCopy`: every sheet (KiCad's own sheet writer) and the project file (bus aliases live there; none when the source has none, so KiCad's shared default project is left alone) into a NEW folder, never over a file, never the project's own folder; the `.kicad_prl` is not copied; what was written is removed on a failure. Names every sheet an older KiCad wrote, whose first copy may differ from it in more than its version (B516, B517). |
| `SchematicDowngrade.hpp` | M8b3-T6: `DowngradeSchematicCopy`: a saved copy's files (as `SaveSchematicCopy` wrote them) for KiCad 10.0 or 9.0 by KiCad's own downgrade, in the steps of KiCad's project export to an older version: the project file through `DowngradeProjectFileJson` first, then KiCad's own schematic job (`EESCHEMA_JOBS_HANDLER::JobDowngrade`, as `kicad-cli sch downgrade --output` runs it; `--force` only when the loss is accepted), then the project file written beside the sheets. Refused (the answer's outcome, KiCad's report and words): a block, a loss not accepted, a word the release can't read. Every sheet of the copy must come back, or it throws. Runs on a thread of its own with a seeded ID generator (`k_downgradeItemIdSeed`), so the session's thread draws no ID and the same files give the same bytes. `FindSchematicTarget`, `SchematicTargetNames`: KiCad's list of releases. |
| `SchematicErc.hpp` | `RunErc`: KiCad's ERC on a loaded project as `kicad-cli sch erc` runs it (M8b-T4, ADR-0030 point 7): the project's symbol libraries loaded and waited for first, the drawing sheet as kicad-cli makes it, `ERC_TESTER` with no frame and no footprint service, the findings read as kicad-cli's JSON report reads them with `--severity-all`. Returns `schematic::ErcReport`: each item by reference and pin, label text, sheet, or place (nm); the project's exclusions apart; `footprint_link_issues`, `pin_map_bad_pad` and `pin_map_unmapped_pin` named in `engineSkippedRules` when the project has them on (they need the footprint libraries, B513). Judged against `kicad-cli` by `scripts/sch-crosscheck.sh --erc`. |
| `EmptyProject.hpp` | `MakeEmptyProject`: a new project (one empty root sheet and a project file) written into a new folder by KiCad's own steps, the same bytes in every process: the start of a schematic drawn from nothing (M8b-T6). Its root page is A3 since M8b2-T6b (B869; KiCad's new screen would be A4), as is every sheet the drawing adds. |
| `ProjectFolder.hpp` | M8b-T6: `TemporaryFolder` (a scratch folder, removed when it goes) and `ProjectRootIn` (the root sheet of the one project in a folder). No KiCad. |
| `SchematicEditor.hpp` | M8b-T6: one transaction's drawing (`schematic::DrawEdit`s) into the schematic in **one** `SCH_COMMIT` push (bare `TOOL_MANAGER`; with no frame KiCad forces `SKIP_UNDO`), then **the proof** (KiCad's netlist of it against the intended design, `schematic::CompareNetlists`; since M8b2-T4 the intended side with its engine names made empty, `schematic::MakeIntendedNetlist`, Q99); a failed proof (or one that throws) is undone by a second commit with the inverse edits (the removed items were kept alive for it), so the schematic is exactly as before, byte for byte. KiCad's ID generator is seeded before each push from the count of pushes that stayed. M8b-T7: `ProofMode::k_Skip` for a replay's steps; every item ID on every page is counted before and after the push, and if KiCad's clean-up merged or deleted anything it throws `k_Internal` naming the items, before any undo (B533). The header says how, with KiCad's lines. M8b2-T6b (T2.10 rule 2): `Apply(edits, intended, layoutAfter, PushChecks)`; after a push, K8's guard (its message also names the nets of the wires the clean-up merged), then the needed-junction guard (since M8b2-T7, B885, after every push and on every page it touches: items added, removed, a label's text, a symbol's fields, a sheet moved; `GetNeededJunctions` given every item of each such page: a point found is the push taken back and `EditResult::wouldJoin`, `DRAWING_WOULD_JOIN`), then the proof with the local labels' name rule (`schematic::LocalLabelNetNames`). The readable drawing's items: turned and mirrored symbols (KiCad's transform from the layout's own pin math), local labels, junctions, titles, fields placed where the layout's field items say (no call to KiCad's field placement), sheet symbols moved. The push's parts are `SchematicPush.cpp` (staging) and `SchematicPushChecks.cpp` (census, guards), internal header `SchematicPush.hpp`. |
| `TransactionRunner.hpp` | M8b-T6: the worker's first transaction path: plan (`schematic::PlanSchematicTransaction`), draw (`schematic::DrawTransaction`), apply and prove (`SchematicEditor`); keeps the design, the layout, the symbol texts given so far (a later `AddSymbol` may name one by its library name) and the revision; no history (M8b-T7: `SchematicSession` journals and undoes by replay). `Run` takes the head revision and `ProofMode` from the session (a replay's steps skip the proof). Starts from a schematic with no items at all. M8b2-T6b: `DrawLayout(laidOut)` puts a whole `LayoutSheets` result into KiCad in one push with both guards and the proof (M8b2-T8: the session's re-layout calls it; with `ProofMode::k_Skip` it is an undo's or a replay's step); M8b2-T7: every transaction is drawn step by step by the readable drawing (B594: a transaction after `DrawLayout` is drawn, never refused), and `RunWithLayout` replays a transaction with its layout after taken from the journal (an undo's step: planned, then the edits pushed, nothing placed or routed again); `SetOverlapCheck` (the worker's `run --check-overlaps`, T2.10 rule 4) puts H1's pairs by KiCad's boxes into each accepted report. Test-only hooks (`SetEditHookForTest`, `SetProofHookForTest`: in the binary, no caller outside tests, nothing while empty) break a drawing or the proof on purpose for the M8b plan's exit check 6 and the undo's tests. |
| `SchematicSession.hpp` | M8b-T7: one project in the worker with its journal (`schematic::SchematicJournal`). Revision 0 is a new, empty project (`perfboard`, in the session's scratch folder) or an opened one (read only: `READ_ONLY_PROJECT`). `Apply`: the runner's path; an accepted change is an `apply` entry with its facts (the layout text, the design digest, the push count, each saved sheet's sha256 from a real save into the scratch folder). `UndoTo(N)`: a new project, the journal's replay plan to N with no proof per step, each step's layout taken from the journal (M8b2-T7, T2.11 T7 rule 8: `RunWithLayout`; a full `Replay` draws every step again) and `CheckReplayStep` after each, the proof once at the end, the saved sheets compared with N's; an `undo_to` entry, or `REPLAY_DIFFERS` and the head rebuilt the same way. `Replay(journal)`: every entry again, each must give the journal's own line. M8b2-T8: `Layout(sheets)`, the re-layout ("tidy the whole sheet", `schematic::RelayoutSheets`): one push with both guards and the proof, a `layout` entry of its own with its facts after, even when nothing moved; the answer a transaction's report with one result (`layout`) and its note; refused with nothing changed (`READ_ONLY_PROJECT`, `UNKNOWN_SHEET`, `SHEET_FULL`, and our own bugs' `DRAWING_WOULD_JOIN`, `PROOF_FAILED`); K8's guard's `k_Internal` after the push rebuilds the head from the journal (B886). An undo across it takes its layout from the journal (`ReplayFromJournal`: nothing laid out or routed again), a replay lays it out again. `AnswerRequest`: one `run` request's answer line (M8b-T8's `serve-pipe` reuses it). Code in `SchematicSession.cpp` (the session and its journal facts), `SchematicSessionReplay.cpp` (undo and replay), `SchematicSessionLayout.cpp` (the re-layout and its replay step, M8b2-T8) and `SchematicSessionViews.cpp` (checks, copies, views, answers), split by meaning in M8b2-T7 (B884); shared: `SchematicSessionDetail.hpp`, not API. M8b-T8: `ViewSheet`, `PlotSheet`, `SaveCopyFiles` (a copy read into memory, then removed) for the pipe; `RunErc` takes ERC's markers off the pages again after it (`RemoveErcMarkers`), so the next commit, save and picture see the schematic as before. |
| `SheetReadability.hpp` | M8b2-T3: the readability score of a loaded project, each page read from KiCad's own items (`MeasureReadability`, the worker's `readability`). M8b2-T6b: `ReadPagesReadability` (each page's result as data, its drawing's sheet name with it) and `FindKicadOverlaps` / `CountKicadOverlaps` (H1's pairs by KiCad's boxes on one page of the worker's schematic, T2.10 rule 4). T2.5 rule 5 since 2026-11-27 (B882): a power symbol and a PWR_FLAG boxed like a part, body and Value apart (`PowerSymbolBox::k_BodyAndValueApart`, the default); the whole box stays a shown number (`k_Whole`; `readability --overlaps` prints its pairs as `overlaps_whole_power`). |
| `DrawingCompare.hpp` | M8b2-T6b (T2.10 rule 1; B583, B590, B872): `CompareDrawing` sets KiCad's drawing beside the layout it was drawn from: every pin end against the layout's pin math, KiCad's body-and-pins box inside the layout's body box, how far KiCad's text, label and symbol boxes reach past the layout's (by kind), the items in KiCad's title block, and every field item whose KiCad field was not found (`fieldsNotFound`). Changes nothing. |
| `SchematicSheets.hpp` | M8b-T8: one sheet by its path (`/`, `/power/`) or name (`power`; an unknown or doubled name: `k_NotFound` with the sheet list). `ViewSheet`: its parts and nets from KiCad's netlist (`ReadDesign`), its labels and power symbols from its page (`schematic::SheetView`, B52). `PlotSheet`: a PNG or SVG of the whole page by KiCad's own plotter (`SCH_PLOTTER`, K9) with `kicad-cli sch export`'s render settings, no display; a PNG's dpi is the whole number nearest the asked width (72 to 2,400), an SVG loses KiCad's date; the file is made in a scratch folder, read back and removed. `SetSheetPages` (M8b2-T6a-1b, Q103 a): each sheet whose page the layout changed gets KiCad's paper of that name (A3, A2, A1, landscape), so the saved file carries it; `TransactionRunner` calls it once a push stays; a page the layout did not change is never written. |
| `PipeServer.hpp` | M8b-T8: `perfboard-schematic serve-pipe` (below, "The pipe protocol"). `TakeStdoutForAnswers` keeps a copy of the standard output for the answers and points the standard output at the standard error before KiCad starts. |
| `SchematicItems.hpp` (internal) | KiCad's items made from the drawing's (symbols from their texts by KiCad's own parser, turned and mirrored since M8b2-T6b, wires, global and local labels, junctions, titles, power symbols, PWR_FLAGs, no-connect flags, sheets with new A3 pages: their file name is the sheet's name made safe, `_2`, `_3`, ... when taken, B527), positions converted to KiCad's 100 nm (refused when not whole), drawn items found again by kind, page and place (`SchematicFind.cpp`), a part's fields set and placed (`SchematicFields.cpp`). |
| `SchematicPgm.hpp`, `SchematicKiface.hpp` (internal) | The two global objects KiCad's core expects (`Pgm()`, `Kiface()`), with no windows. The worker's `Kiface()` is the schematic editor's (`FACE_SCH`): it registers `EESCHEMA_SETTINGS` and `SYMBOL_EDITOR_SETTINGS` as eeschema's own start does. |
| `NewFolder.hpp` (internal) | `MakeNewFolder` (new or empty, never over a file) and `RemoveFailedWrite`, shared by the saver and `MakeEmptyProject`. |
| `KicadSchText.hpp` (internal) | KiCad texts, paths and `IO_ERROR` messages as ours (`IO_ERROR::what()` is garbage). |

## The pipe protocol (M8b-T8)
The rules are the lead's: "M8b-T8: the API rules" in `docs/plan/milestones/M8b-schematic-engine.md`. The engine
(`kernel/SchematicWorker.hpp`) starts one `perfboard-schematic serve-pipe` per schematic session and writes one JSON
request line to its standard input; the worker writes one answer line to its standard output. The lines' forms are
in `schematic/PipeProtocol.hpp` (KiCad-free; unit tested in `tests/unit/schematic/PipeProtocolTest.cpp`).

| Method | Params | Result |
|---|---|---|
| `open` | `{"new": true}` or `{"project": "<root .kicad_sch, .kicad_pro or folder>"}` (read only) | `{"revision", "read_only", "root_sheet"}` |
| `apply` | `{"transaction": <TransactionJson's form>}` | the transaction's report (`ToJsonLine`), accepted or refused |
| `undo_to` | `{"revision": N}` | the undo's report |
| `layout` | `{"sheets": ["/", "power"]}` (M8b2-T8; `[]` or none: every page) | the re-layout's report, a transaction's form with one result (`layout`), accepted or refused |
| `erc` | `{}` | the ERC JSON form (`schematic/README.md`), on one line |
| `sheet` | `{"sheet", "max_items"}` | `{"summary", "view"}` (`schematic::SheetView`) |
| `render` | `{"sheet", "format": "png" \| "svg", "width_px"}` | `{"sheet", "format", "width_px", "height_px", "dpi", "page_width_nm", "page_height_nm", "bytes_base64"}` |
| `save_copy` | `{}`, or (M8b3-T6) `{"kicad_target": "10.0", "accept_loss": false}` | `{"files": {"<name>": "<Base64>"}, "notes": [...]}`; with a target also `"downgrade": {"target", "file_version", "outcome", "files", "changes", "reason"}` (`schematic/PipeProtocol.hpp`) |
| `journal` | `{}` | `{"text", "entries"}`: the journal's lines, as `run --journal` writes them |
| `quit` | `{}` | `{}`, then the worker ends (exit 0) |

Every request is `{"id": n, "method", "params"}`; every answer `{"id": n, "method", "ok": true, "result"}` or `{"id",
"method", "ok": false, "error": {"code", "message", "hint"}}`. A request's own error is its answer and the next one
runs (`BAD_REQUEST`, `UNKNOWN_METHOD`, `REQUEST_TOO_BIG`, `NO_PROJECT`, `PROJECT_OPEN`, `UNKNOWN_SHEET`, `BAD_RENDER`,
a session error in capitals); a bug is answered `INTERNAL` and the worker ends (exit 1). Request lines are at most 8 MB
(a longer one is skipped unread). The end of its input (the engine is gone) ends it too.

**Pictures and files travel inside the answer line, as Base64**, not as files the engine reads: the worker writes into
its own scratch folder, reads the bytes back and removes the folder, so the engine never reads a path the worker
names, no folder is shared between the two programs, and nothing is left behind when either one dies. The cost is a
third more bytes on the pipe (a 1,600-pixel PNG of a sheet is a few hundred KB).

## Rules
- The public headers only forward-declare KiCad types (`class SCHEMATIC;`), so code that uses this library never sees
  KiCad's headers.
- Every KiCad error (`IO_ERROR`) becomes a `core::EngineException` before it leaves this library.
- The worker never changes the user's files: a project is opened read only (Q64 a), and a copy goes only into a new
  folder. One thing is written into the user's folder, as `kicad-cli` does too: KiCad makes its lock file
  (`~<name>.kicad_pro.lck`) beside the project on every load, and `SchematicLoader` removes it at once.
- A saved copy holds the sheets and the project file only: not the local settings (`.kicad_prl`, view state), not the
  libraries, their tables or the board.
- Units: KiCad's schematic unit is 100 nm. Anything geometric this library takes or returns is integer nanometres,
  converted here, and a value that is not a whole number of KiCad's units is refused (ADR-0030 point 10). ERC's places
  are returned through `schIUScale.IUToNm`; the editor's positions go in the other way.
- Edits go through `SCH_COMMIT` only (`SchematicEditor`), never by changing an item that is in the schematic
  directly.

## Building programs that use it
Make every program or test that uses this library with `perfboard_add_kicad_sch_program(<name> <sources...>)`
(defined in this folder's `CMakeLists.txt`). It compiles your sources where KiCad's headers can't be reached, then
links the program with KiCad's schematic half only. The folder that calls it must first clear what it inherits from
KiCad's build (the helper stops with this line if you forget):
```cmake
set_directory_properties( PROPERTIES INCLUDE_DIRECTORIES "" COMPILE_DEFINITIONS "" )
```
No target of our build may link both halves, directly or through another library: once configured, every executable
and library of our build is checked, and configuring stops with a clear error (`cmake/PerfboardKicadHalves.cmake`). The engine
reaches the schematic only through the worker program, `perfboard-schematic` (`apps/schematic/`).
