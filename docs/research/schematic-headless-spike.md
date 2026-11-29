# Spike: does KiCad's schematic side run with no screen in our build?

**Status: all steps run. S1 reading; S2 on the build machine on 2026-11-17; S3 (L10 to L12) and S5 (b) (L13) in a
quiet slot on 2026-11-18; S4 written; S5 (a) link try and (c) reading on 2026-11-18. The lead reads the lines.**

Task M8b-T1 (`docs/plan/milestones/M8b-schematic-engine.md`, "The spike: task T1"). The spike program lives on the
throwaway branch `spike/m8b-headless` (never merged), folder `spike/m8b/`. Every line number below is at KiCad
`137344c0` with our patches applied (`third_party/kicad/`). "Read" means read in the code, not run.

## S1: what the code says

### 1. What each step needs

| Step | Frame | `TOOL_MANAGER` | `Pgm()` | Settings manager, project | `Kiface()` settings | Symbol tables | KIWAY / cvpcb |
|---|---|---|---|---|---|---|---|
| Load (`EESCHEMA_HELPERS::LoadSchematic`) | no (a frame is used only if `SetSchEditFrame` was called: `eeschema_helpers.cpp:121`) | makes its own bare one (`:362-363`) for the clean-up commit; it is never deleted (a small leak per load) | `Pgm().GetSettingsManager()` (`:108`) | loads the `.kicad_pro` itself with `LoadProject( path, aSetActive )` (`:119`) when no project is passed; that takes a lock file | `Kiface().KifaceSettings()` is handed to the tool manager (`:363`) | only for old `.sch` files (`:276-313`); a `.kicad_sch` uses its own embedded symbols (`UpdateLocalLibSymbolLinks`, `:318`) | none |
| Netlist (`NETLIST_EXPORTER_KICAD( sch, kiway )`) | no | no | no | the project (text variables) | no | no | optional: with a kiway it asks cvpcb for the pad numbers of each footprint (`netlist_exporter_base.cpp:388-440`) |
| ERC (`ERC_TESTER::RunTests`) | optional; with none it records exclusions, clears markers and recalculates connectivity itself (`erc/erc.cpp:3522-3546`) | no | `Pgm().GetLibraryManager()` (library checks) | the project (settings, severities) | no | `kicad-cli` loads them first (`eeschema_jobs_handler.cpp:1397-1400`); `TestLibSymbolIssues` compares with them | cvpcb optional (see part 2) |
| Save (`SCH_API_SAVE::SaveSheetToFile`, `api/sch_api_save.cpp:44-80`) | no | no | no | `SaveSchematic` (`:179-219`) then writes the `.kicad_pro` through `UpdateProjectFile` (`:83-168`, `SaveProject` at `:167`); `SaveSheetToFile` alone does not | no | no | none |
| Edit (`SCH_COMMIT`) | no: with no frame it adds `SKIP_UNDO` (`sch_commit.cpp:217-218`) and rebuilds connectivity on the `SCHEMATIC` (`:596-600`) | yes, a bare one (`SetEnvironment( sch, nullptr, nullptr, settings, nullptr )`, as `api/headless_sch_context.cpp:37-43`) | no | no | the tool manager carries them; field autoplace reads them (`autoplace_fields.cpp:102`, asserts if null) | no | none |
| Clean-up (`SCHEMATIC::CleanUpConnections`) | no (K5 holds: run by the CLI loader at `eeschema_helpers.cpp:365-369` with a bare commit) | through the commit | no | no | no | no | none |
| Plot (`SCH_PLOTTER( SCHEMATIC* )`) | no (a headless constructor, `sch_plotter.h:117`); PNG is drawn by cairo into memory (`common/plotters/` PNG plotter, `cairo_image_surface_create`), no display | no | `GetAppSettings<EESCHEMA_SETTINGS>` for the default font (`eeschema_jobs_handler.cpp:367-370`) | colour theme from the settings manager (`::GetColorSettings`, `settings/settings_manager.h:625`); empty name gives the built-in default (`settings_manager.cpp:305`) | the painter's `eeconfig()` reads them **with no null check** (`sch_painter.cpp:81-84`, used at `:310, 614, 695, 971, 1163`) | no | none |

**`Pgm()` methods used:** `GetSettingsManager()`, `GetLibraryManager()`, `IsGUI()` (false with no `wxApp` GUI,
`pgm_base.cpp:821-827`), `InitPgm( true )` (`pgm_base.cpp:363`) and the thread pool it starts. Our board side's
`EnginePgm` (overrides only `MacOpenFile`) covers all of them.

**`EESCHEMA_SETTINGS` (K11 checked).** Read two ways:
- `Kiface().KifaceSettings()`, cast to `EESCHEMA_SETTINGS`: `sch_painter.cpp:83` (crash if null, no check),
  `sch_render_settings.cpp:79` (checked), `autoplace_fields.cpp:102` (`wxASSERT`, then defaults), the CLI loader
  (`eeschema_helpers.cpp:363`) and the headless context (`api/headless_sch_context.cpp:43`, `:118`), both only pass it on.
- `GetAppSettings<EESCHEMA_SETTINGS>( "eeschema" )`: `schematic_settings.cpp:92` (every `SCHEMATIC` made), `sch_item.cpp:1014`
  (default font), `pin_layout_cache.cpp:254`, the plot job (`eeschema_jobs_handler.cpp:369`). If never registered,
  the settings manager fires `wxFAIL_MSG( "Tried to GetAppSettings before registering" )` (`settings_manager.h:160`)
  and returns null; the callers then use defaults.

So the spike program must register them as eeschema's own `OnKifaceStart` does (`eeschema.cpp:875-890`):
`InitSettings( new EESCHEMA_SETTINGS )`, register a `SYMBOL_EDITOR_SETTINGS`, then register `KifaceSettings()`.
It does, in its own `Kiface()` (one `Kiface()` per process: K11 stands, a reason for a separate program).

**Library tables.** `kicad-cli` starts with `GetLibraryManager().LoadGlobalTables()` (`kicad/kicad_cli.cpp:557`) after
registering `KICAD_SETTINGS` (`:552`); `LoadGlobalTables` needs `KICAD_SETTINGS` or it stops at a `wxCHECK` after
the tables are read (`common/libraries/library_manager.cpp:605-608`). With an empty config folder there is no global
table, on both sides. The project tables load on `LoadProject` (`settings_manager.cpp:1123-1124`,
`GetLibraryManager().ProjectChanged()`). 12 of the 17 demo folders carry their own `sym-lib-table` and `fp-lib-table`.
The program registers `KICAD_SETTINGS` and calls `LoadGlobalTables()` too, so both sides see the same tables.

**KIWAY.** `kicad-cli` hands a KIWAY to the netlist exporter and `KiFACE( FACE_CVPCB )` to ERC
(`eeschema_jobs_handler.cpp:529, 1418`). With no KIWAY nothing breaks by reading: every use is behind a null check
(`netlist_exporter_base.cpp:391, 429`; `kiface_services.h:124`; `erc.cpp:3719`). The settings manager's own KIWAY
(`SetKiway`, `kicad_cli.cpp:554`) is only used to tell kifaces that the project changed (`settings_manager.cpp:1126`):
not needed.

### 2. ERC with no cvpcb and with or without symbol libraries

`RunTests` (`erc/erc.cpp:3522-3779`) takes `aCvPcb`. With `nullptr`:
- **`footprint_link_issues` is skipped whole** (`erc.cpp:3719`). This also skips its "not a valid footprint identifier"
  message (`:3155-3157`), which needs no cvpcb at all.
- **`TestPinMap` runs (`:3578-3587`) but half of it is skipped, it does not report wrongly.** K7's worry is answered:
  with no cvpcb `padFetcher` is null (`erc.cpp:425-426`). The two checks that need no pads still run: stale pins
  (`pin_map_stale_pin`) and two pins on one pad (`pin_map_duplicate_pad`). The two that need pads are skipped
  silently: `pin_map_bad_pad` (`:547`, `&& padFetcher`) and `pin_map_unmapped_pin` (`:586`, `&& padFetcher`). No false
  finding is made. None of the 17 demos has a pin map (`grep pin_map` over `demos/`: no hit), so on the demos all four
  pin-map checks find nothing either way.
- So the program lists three checks as "not run as kicad-cli runs them": `footprint_link_issues`,
  `pin_map_bad_pad`, `pin_map_unmapped_pin` (each only when the project has it switched on).
- **With no symbol libraries loaded**, `TestLibSymbolIssues` (`erc.cpp:3709-3716`) would compare against nothing. The
  program loads them as `JobSchErc` does (`SymbolLibAdapter( project )->AsyncLoad(); BlockUntilLoaded()`). A library
  named in no table (an empty config folder has no global table) gives `lib_symbol_issues` on **both** sides alike.
- `TestTextVars( aDrawingSheet )` (`:3666-3672`) reads the drawing sheet: the program makes the same
  `DS_PROXY_VIEW_ITEM` as `getDrawingSheetProxyView` (`eeschema_jobs_handler.cpp:2660-2682`, a private member, so its
  body is copied).

### 3. `kicad-cli sch erc` and `sch export netlist` against a direct call
- **Load.** No project is open before the job (`kicad/cli/command.cpp`: `Perform` loads nothing), so `getSchematic`
  takes its third branch: `LoadSchematic( path, true, false, nullptr, true, m_reporter )`
  (`eeschema_jobs_handler.cpp:265-268`; `aRequireRoot` defaults to true, so the root reporter is given). The program
  makes the same call.
- **ERC.** Same steps as the program (`:1394-1419`); differences: `kicad-cli` passes cvpcb (part 2), and its default
  severities are error and warning (`common/jobs/job_rc.cpp:40`); units mm by default (`command_sch_erc.cpp`). The
  spike runs `kicad-cli --severity-all` and writes its own report with all severities too, so the two are alike.
- **Netlist.** `kicad-cli` also runs an annotation check and a duplicate-sheet-name check (messages only,
  `:507-531`), then `NETLIST_EXPORTER_KICAD( sch, m_kiway )` with option 0. **The KIWAY can change the netlist:**
  for each pin whose symbol has a footprint, the exporter asks cvpcb for the footprint's pads
  (`netlist_exporter_base.cpp:388-414`); if the footprint is found and the pin number is not one of its pads, the pin
  is UNMAPPED and **left out of `kicad-cli`'s netlist** (`sch_pin.cpp:811-815`: an empty pad number). Our program
  passes no KIWAY, so it keeps every pin (identity). With no pin maps in the demos, the two netlists differ exactly
  where a demo's symbol pin numbers do not match its footprint's pad names and the footprint can be loaded from the
  project's `fp-lib-table`. **Because of this reading, L2 was amended on 2026-11-17, before any build or run**
  (part 7 says how it is judged now). For the netlist proof the real answer is **ours**: every pin kept, with no
  footprint libraries. The footprint pad mapping comes with the footprint libraries in M8b-3 (B513).
- Both `kicad-cli` reports carry a date (`erc_report.cpp:169`; netlist `netlist_exporter_xml.cpp:989`). Our program
  writes KiCad's own files unchanged, so those dates are in ours too. The judge compares connectivity and counts only.

### 4. Saving with no frame
- One sheet: `SCH_API_SAVE::SaveSheetToFile( sheet, sch, path )` (`api/sch_api_save.cpp:44-80`) calls
  `SCH_IO_KICAD_SEXPR::SaveSchematicFile` (`sch_io/kicad_sexpr/sch_io_kicad_sexpr.cpp:394-430`). It writes through a
  temp file beside the target, then renames it (`common/richio.cpp:699-725`, `SIBLING_TEMP_FILE`). No backup, no lock.
- The whole project: `SaveSchematic` (`:179-219`) writes every screen at its **own** path, then `UpdateProjectFile`
  writes the `.kicad_pro` next to the root (`:167`). It never writes the `.kicad_prl`. `SaveSchematicCopy` writes only
  the root sheet (`:222-258`); `kicad-cli sch upgrade` also writes only the root (`eeschema_jobs_handler.cpp:1484-1489`).
  None of them saves a hierarchy into another folder.
- So the spike saves each screen with `SaveSheetToFile` to the same relative path under the target folder (after
  copying the project folder there), and sets the virtual page numbers as `SaveSchematic` does. As first written it
  did not write the `.kicad_pro`; S2 showed that was wrong (bus aliases live there now: see S2, "What the program had
  to change"). It now writes a copy of the project file into the target folder, never next to the source.
- Lock files: `LoadProject( path, true )` makes `~<name>.kicad_pro.lck` (`settings_manager.cpp:1032`, `1099-1100`). The
  program calls `ReleaseProjectLocks()` right after each load, as `BoardLoader` does, and unloads with `aSave = false`.
- **What could make B differ from A:** (1) `FixupJunctionsAfterImport` runs only on files older than our version
  (`eeschema_helpers.cpp:355-358`), so it runs on the demo load (before A) but not on A's load (before B): if it adds
  junctions that the writer then drops or moves, A and B differ. (2) The clean-up commit on every load
  (`GLOBAL_CLEANUP`, `:365-369`) may merge wires again. (3) IDs made at load for items saved without one (seeded, so
  the same in each process, but A already holds them as text, so B reads them back). (4) Anything the writer
  normalises on a second pass (sort order of `lib_symbols`, instance data). None of these is known to differ; S2
  measures.

### 5. Item IDs on an edit, and the seed (L7)
- Every new item gets `KIID()` from a per-thread generator (`common/kiid.cpp:49-50, 72-86`); by default it is seeded at
  random. `KIID::SeedGenerator( n )` (`:361-365`) makes it repeat, per thread.
- On the edit, IDs come from: the new `SCH_SYMBOL` and its pins and fields, the wire, the label, the no-connect flag,
  and any junction the clean-up adds. All are made on the main thread by reading (the commit's clean-up runs on the
  calling thread). The library loads run on the thread pool, which has its own generators and does not touch the
  main thread's.
- The program seeds before the load (as `BoardLoader`, seed 1 by default) and again right before the edit (seed + 1),
  so two processes doing the same steps make the same IDs. Nothing found by reading that would break this.

### 6. Patches (L9)
**None found by reading.** Every step has a frame-free path in KiCad's own code: the CLI loader, `SCH_COMMIT` with a bare
tool manager, `ERC_TESTER` with null frame and cvpcb, the netlist exporter with a null KIWAY, `SCH_API_SAVE`, the
headless `SCH_PLOTTER`. The only hard need is `EESCHEMA_SETTINGS` registered under our own `Kiface()` (no patch: our
program owns `Kiface()`). Two small leaks seen, neither a patch matter for L1 to L7: the CLI loader's `TOOL_MANAGER`
(`eeschema_helpers.cpp:362`, one per load), and removed items in a headless commit are freed only with
`DELETE_REMOVED_ITEMS` (`sch_commit.cpp:437`); the soak passes that flag, as a real engine must.

### 7. Lines at risk as worded
- **L2 was amended on 2026-11-17, before any build or run** (the lead, then the reviewer), because of part 3: the
  cvpcb pad mapping drops pins from `kicad-cli`'s netlist and ours keeps them. `kicad-cli sch export netlist` now runs
  twice per project: on a copy with every `fp-lib-table` taken out (`ref-nofp.net`) and on a normal copy (`ref.net`).
  A project passes L2 only if **both** hold: (1) our netlist equals `ref-nofp.net` by connectivity (each net as its
  set of `REF.pin`); (2) against `ref.net`, the only differences are pins missing on `kicad-cli`'s side (the pad-mapping
  drop). A pin only `kicad-cli` has, or a net split or joined differently once those dropped pins are set aside, is a
  miss. The dropped pins are listed per project in `result.json` (with the reference and its footprint field) and
  counted in the table, shown. ERC's reference stays the normal copy. No other line or pass rule changed.
- **L5:** differences in `footprint_link_issues` are allowed by the line (K7 names them, the program lists them). The
  pin-map pair is allowed only if the lead counts them under K7's `TestPinMap`; on the demos they find nothing, so the
  question does not arise.
- **L3** has the four risks of part 4.

## S2 to S5: results
### S2: the program on the demos
**Where and what.** A 16-core cloud machine, checkout `~/perfboard-schematic`, branch
`spike/m8b-headless` at commit `c7bc166` (the judged run; the program first built at `1383e31`), KiCad `137344c0`
with our 11 patches, `kicad-cli` and its modules built from the same tree. Every process had its own empty KiCad
config, cache and documents folder; ours ran with `DISPLAY` and `WAYLAND_DISPLAY` unset. All on copies of the demos.
`ldd` of `m8b-sch-spike`: every KiCad library comes from `~/perfboard-schematic/build/Release/` (`libkigal`,
`libkicommon`, `libkiapi`), none from `~/perfboard`. Program and judge: `spike/m8b/` (`run-spike.sh`, `judge.py`); raw
result `build/m8b-spike/result.md` and `result.json` on the machine, copied to the spike worktree's
`build/m8b-results/`.

**The judge's summary, as it came out** (a folder passes a line only if every project in it passes; 17 folders,
36 projects):

| Line | 5 small | other 12 | folders that missed |
|---|---|---|---|
| L1 | 5 of 5 | 12 of 12 | none |
| L2 (as amended, both parts) | 5 of 5 | 12 of 12 | none |
| L3 | 4 of 5 | 10 of 12 | multichannel (small), openair-max, vme-wren |
| L4 | 5 of 5 | 12 of 12 | none |
| L5 | 5 of 5 | 12 of 12 | none |
| L6 | 5 of 5 | n/a | none |
| L7 | 5 of 5 | n/a | none |
| L8 (shown here, multichannel, 1,000 pairs) | heap growth from pair 10 to 1,000: **745,792 bytes** (`mallinfo2` in-use + mmap), 0 asserts | | |

**The L3 misses and their causes (read in KiCad's code).** In all three, A differs from B and B equals C: the
second load-and-save is a fixed point, the first is not. Two causes, both in KiCad's own load path, none in the
spike program:
1. **Hidden texts inside library symbols (multichannel, vme-wren).**
   - An old file's hidden `(text ...)` inside a library symbol is turned into a field when the file is parsed:
     `return new SCH_FIELD( text.get(), FIELD_T::USER );` (`eeschema/sch_io/kicad_sexpr/sch_io_kicad_sexpr_parser.cpp:2453-2455`).
   - That call picks the constructor that takes a parent, a field kind and a name (`sch_field.cpp:139`), not the one
     that copies a text (`:177-182`). So **the text's content is lost at load** ("V+" and "V-" in multichannel's
     TL072CD), and with it the text's place and size.
   - The new field is named at once: an empty name becomes the default, "Field42" (`sch_field.cpp:147`,
     `common/template_fieldnames.cpp:84`). `SetVisible( true )` drops the hidden flag. When it is made its parent is
     the text object, not a symbol, so it keeps ordinal 0; the caller then sets the library symbol as its parent
     (`sch_io_kicad_sexpr_parser.cpp:608, 637`). (Corrected on 2026-11-18 while writing the report for KiCad,
     `docs/upstream/kicad-schematic-old-file-first-save.md`: an earlier wording said the parent stayed the freed text.)
   - Written, ordinal 0 sorts it before Reference (`lib_symbol.cpp:1893-1897`). On the next load these are ordinary
     user fields: they get new ordinals after the mandatory ones, and the duplicate names become `Field42_1` and so on
     (`sch_io_kicad_sexpr_parser.cpp:1558-1573`). So B moves and renames them, and C equals B.
   - The counts match: TL072CD holds 8 `(text` items and gets 8 such fields, CTEB holds 1 and gets 1 (from the saved
     files on the machine).
   - **KiCad's own CLI does the same:** `kicad-cli sch upgrade --force` run three times on a copy of multichannel gives
     save 1 ≠ save 2 = save 3, with the same `Field42` lines (log `m8b-diag5` on the machine).
2. **An instance path from another project (One-Air-Max, `Battery-Holder.kicad_sch`).** R20 carries, under
   `(project "" ...)`, a stale path `/dd437b17-...` (a root-only path for a symbol in a sub-sheet). On the first load,
   pruning skips instances of other projects (`sch_screen.cpp:1771-1781`), so it stays. The writer then labels every
   instance under a top-level sheet with the current project's name (`sch_io_kicad_sexpr.cpp:1065-1068`), so A holds
   it under "One-Air-Max". On A's load it is this project's and not a valid path, so it is pruned
   (`sch_screen.cpp:1775-1781`): B lacks it; C equals B.

Both are KiCad's behaviour on old files (20250114). Fixing either would be a KiCad patch (L9); none was made.

**L2 (as amended).** Part (1), ours against `kicad-cli` with no footprint table: equal on all 36 projects. Part (2),
against `kicad-cli` with its footprint table: the only differences are pins `kicad-cli` drops by its pad mapping,
on one project: cm5_minima, `J701.M1` to `J701.M4` (footprint `CM5IO:M.2 M Key socket_2230_2242`). This confirms part
3's reading. All other 35 projects: no pin dropped.

**L5.** Every difference is `footprint_link_issues` (the check our program lists as not run: no cvpcb), for example
jetson 0 against 1,141, vme-wren 0 against 1,580, complex_hierarchy 0 against 70. Every other type and severity
count is equal on all 36 projects.

**What the program had to change on the machine (the real answer to "what does headless need").**
- To compile and link: **nothing.** The first build compiled and linked as written (`eeschema_kiface_objects` +
  `common`, `kicommon`, `pads_common`, `pcm`, `kimath`, `core`, `markdown_lib`; our own `Kiface()` registering
  `EESCHEMA_SETTINGS` and `SYMBOL_EDITOR_SETTINGS`; `KICAD_SETTINGS` registered before `LoadGlobalTables()`). No
  change outside `spike/m8b/` except the one `add_subdirectory` line in the root `CMakeLists.txt`.
- One bug of ours, found by the first full run (L4 missed on cm5_minima, jetson, vme-wren: bus member nets split
  across sheets): **saving must also write the project file.** At our pin the writer no longer writes `(bus_alias ...)`
  into the `.kicad_sch`; bus aliases live in the `.kicad_pro` (`schematic.bus_aliases`,
  `common/project/project_file.cpp:171`; the schematic copies them there, `schematic.cpp:1689-1701`). The program
  first saved only the sheets, so A lost its aliases. Now it updates the project in memory as `UpdateProjectFile` does
  (`api/sch_api_save.cpp:83-166`) and writes a copy into the target folder with `SETTINGS_MANAGER::SaveProjectCopy`
  (`settings_manager.cpp:1389-1417`). KiCad skips that save, returning false, when nothing changed and the target
  exists (`json_settings.cpp:505-510`); the program then keeps the loaded file's copy. After this, L4 passed everywhere.
- One judge bug: `constraints` has no symbols, so its netlist has no nets, and the first judge read that as a missing
  file (an L2 and L4 miss). The judge now treats a netlist with an `export` root and no nets as empty, not missing. No
  pass rule changed.

**Shown, not judged** (from `read.json` and `save.json`; times in ms on a machine shared with another session's
`count` chain; peak memory from `getrusage`):

| Project | Sheets | Symbols | Load | Netlist | ERC | Load + save A | Peak memory |
|---|---|---|---|---|---|---|---|
| ecc83 (ecc83-pp) | 1 | 26 | 23 | 12 | 6 | 49 | 203 MB |
| interf_u | 1 | 52 | 93 | 46 | 22 | 111 | 214 MB |
| sonde xilinx | 1 | 48 | 29 | 11 | 8 | 48 | 207 MB |
| complex_hierarchy | 3 | 119 | 49 | 42 | 14 | 115 | 209 MB |
| multichannel | 5 | 169 | 49 | 52 | 17 | 83 | 223 MB |
| cm5_minima | 8 | 199 | 138 | 100 | 118 | 257 | 233 MB |
| kit-dev-coldfire | 3 | 281 | 144 | 59 | 112 | 906 | 232 MB |
| tiny_tapeout | 2 | 295 | 144 | 51 | 59 | 220 | 239 MB |
| One-Air-Max | 3 | 375 | 136 | 59 | 1,217 | 183 | 233 MB |
| video | 8 | 395 | 339 | 147 | 95 | 448 | 266 MB |
| jetson-agx-thor | 15 | 1,855 | 1,530 | 648 | 3,468 | 2,108 | 653 MB |
| vme-wren | 73 | 2,876 | 1,791 | 1,617 | 3,803 | 2,683 | 746 MB |

(Sheets and symbols are the program's own counts: sheet paths, and symbol instances with power symbols. The other
projects, simulation's 18 among them, are in `result.json`; all under 210 ms to load.) The whole run of 36 projects,
with `kicad-cli` three times per project, took 3 min 8 s. The PNG of the root sheet was written for all five small
demos (`plot.json`: ok; cairo, no display).

**The build (shown, never a result for L10).** The first build of `m8b-sch-spike kicad-cli eeschema_kiface
cvpcb_kiface` from an empty build folder: 1,955 steps, **29 min 10 s** wall, 208 min 49 s user, with `-j 8` and its own
empty compiler cache, beside another session's `count` chain. Configure: 12 s.

**Sizes (2026-11-17, on the machine).** `m8b-sch-spike`: 67,916,032 bytes (67.9 MB) as first built, 67,924,312
bytes after the save fix. `_eeschema.kiface` 68.6 MB, `_cvpcb.kiface` 33.1 MB, `kicad-cli` 4.8 MB. `~/perfboard-schematic`
4.8 GB, its `build/` 3.2 GB. `/` 96 GB, 21 GB used, 76 GB free. `~/.ccache-m8b`: 32 MB (`ccache -s`: 501 cacheable
calls, all misses; 1,299 of 1,800 calls not cacheable, with the precompiled headers). Commit built: `1383e31` first,
`c7bc166` for the judged run.

**Where this stopped.** The judged run is complete. Not done: S3 (the timed clean build), S4, S5 (not this step's
work).

### The lead's reading of S2 (2026-11-17), by the decision lines as committed before the run ("docs(plan): M8b's spike line L2 amended before any run")
The lines are in `docs/plan/milestones/M8b-schematic-engine.md`. The lead checked the judge's table, and read the code
of cause 1 himself (`sch_io_kicad_sexpr_parser.cpp:2453-2455`, `sch_field.cpp:139-172`).

| Line | Reading | Why |
|---|---|---|
| L1 no screen | **pass** | 17 of 17 folders, 36 of 36 projects, no window, exit code 0 |
| L2 netlist equals `kicad-cli`'s (as amended before any run) | **pass** | both parts, 17 of 17; the only pins `kicad-cli` drops are J701.M1 to M4 on cm5_minima |
| L3 save is a fixed point | **miss** | multichannel (one of the five small demos), One-Air-Max, vme-wren: the first save differs from the second; the second equals the third |
| L4 the saved copy's netlist | **pass** | 17 of 17, after our own bug was fixed (a save must write the project file too) |
| L5 ERC equals `kicad-cli`'s | **pass** | 17 of 17; every difference is `footprint_link_issues`, which the program lists as not run |
| L6 one edit through `SCH_COMMIT` | **pass** | 5 of 5 |
| L7 the same bytes from two processes | **pass** | 5 of 5 |
| L8 no leak | **pass, with a note** | 745,792 bytes over 990 pairs: under the 1 MB line, but about 750 bytes a pair. What grows is not known (B518) |
| L9 patches | **not settled: it hangs on Q70** | L1, L2 and L4 to L8 needed 0 patches. L3 cannot pass on these old files without changing KiCad (one change per cause; no diff is written, so their size is not known). With Q70 a the count is 0 and L3 stays a miss; with Q70 b it is 2, and the diffs go to the user before G1 |
| L10 to L13 | not run | S3 and S5 |

**L3 is a miss on a small demo. By the rule written before the run that is ⛔: the user decides (Q70).** The lead does
not read it away, and the line is not rewritten: whatever the user picks, L3 stays a recorded miss, and G1 records it
as one. Seven sheet files differ between the first and the second save: multichannel 2
(`channel_strip`, `multichannel_mixer`), One-Air-Max 1 (`Battery-Holder`), vme-wren 4 (`clocks`, `fpga-config`,
`fpga-hd-banks`, `fpga-hp-banks`). Not shown by the judge for these three: whether the source folder stayed untouched
(it prints that only on a pass); to be read from `save.json` on the machine before G1. What the numbers say, for that decision:
- **A file our KiCad wrote is a fixed point: 17 of 17** (B equals C everywhere). Every schematic the engine makes is
  written by our KiCad from its first save.
- **The first save of an older file is not, on 3 of 17.** Both causes are KiCad's own (above), and `kicad-cli sch
  upgrade` shows the first one too. In M8b-1 an opened schematic is read only (Q64 a); only "save a copy" of one
  meets this.
- **Cause 1 loses data:** a hidden text inside an old library symbol comes back as an empty field named "Field42".
  The text itself ("V+", "V-" on multichannel's TL072) is gone after the first load: the loss happens on load, not
  on save. KiCad's own editor uses the same parser, so by reading it does the same (not tried in the editor). The
  netlist of the saved copy equals the original's (L4 passes on all three folders). ERC was not compared before
  and after the loss: L5 sets our ERC beside `kicad-cli`'s on the same load, where both have lost the text already. This is worth a report to KiCad (B516).
- The spike was right to stop here: this is what a line written before the run is for.

**Also learned, for the plan:** a save must write the project file as well as the sheets (bus aliases live there):
into T3. The compiler cache could not store 1,299 of 1,800 compiler calls of this build (precompiled headers): S3
looks at what a second build costs (B519).

### S3: build cost
**Run on 2026-11-18, 06:06:52 to 06:41:59 UTC, on a 16-core cloud machine, quiet marker, machine alone** (started
from TERMINATED; no other marker during the chain). Checkout `~/perfboard-schematic`, commit `f747073`, KiCad
`137344c0`. Script `spike/m8b/s3-build.sh $HOME/.ccache-m8b-s3`, in one chain: a fresh, empty compiler cache, build
type Release, `scripts/build.sh`'s configure flags, `-j 16`. Times are wall seconds (`date +%s.%N`); user time and
peak memory from GNU time. Load average (1, 5, 15 min) before and after each build.

| Build | Folder | Steps | Wall | User | Peak memory | Load before | Load after |
|---|---|---|---|---|---|---|---|
| (b) `perfboard-engine perfboard-client`, clean | `build/s3-with` | 2,012 | **857.65 s** | 12,219 s | 1.95 GB | 0.21 0.05 0.01 | 11.89 14.21 9.40 |
| (c) `m8b-sch-spike` alone, right after (b) | `build/s3-with` | 502 | **381.13 s** | 5,117 s | 2.39 GB | 11.89 14.21 9.40 | 14.06 14.74 11.23 |
| (d) `perfboard-engine perfboard-client`, clean, `-DPERFBOARD_NO_M8B_SPIKE=ON` | `build/s3-without` | 2,012 | 842.84 s (not judged; its compiler calls could hit the cache (b) filled) | 11,825 s | 1.95 GB | 12.05 14.28 11.12 | 12.83 15.13 13.71 |
| (e) incremental: `touch spike/m8b/main.cpp`, rebuild `m8b-sch-spike` (shown) | `build/s3-with` | 5 | 4.65 s | 2.97 s | 0.65 GB | 12.83 15.13 13.71 | 11.88 14.90 13.65 |

- **L10:** (c) / (b) = 381.13 / 857.65 = **0.444** (the line: at most 1.5).
- **L11:** `perfboard-engine` + `perfboard-client` from clean: **2,012 steps** with the schematic targets configured
  and **2,012** without. `perfboard-engine`: **77,171,184 bytes** in both folders (difference 0). Its size in
  `build/s3-with` was the same before and after `m8b-sch-spike` was built. `build/s3-without` has no `m8b-sch-spike`
  target. The step counts are each clean build's own last `[N/N]`. The script's dry-run count before the build read 2
  in both folders: it caught ninja's "[0/2] Re-checking globbed directories" line, a bug in the script. It is fixed
  in `005c4fd` and played no part in these numbers.
- **L12:** `m8b-sch-spike`: **67,924,784 bytes (67.9 MB)** (the line: at most 150 MB).
- The (b) wall time, 857.65 s, sits next to the plan's planning number of 840 s for the engine's clean build.
- Afterwards `build/s3-with`, `build/s3-without` and `~/.ccache-m8b-s3` were deleted; `df -h /`: 96 GB, 27 GB used,
  69 GB free. Raw numbers: `build/s3/raw.txt`, `result.json`, `result.md` (copied to the spike worktree's
  `build/m8b-results/s3/`; `result.md`'s L11 line there shows the dry-run "2"s, see above).

### S4: patches
**None made, and none needed for L1, L2, L4, L5, L6, L7 and L8:** S1 found none by reading, and S2 ran all of them with
KiCad's code as pinned. The program needed no change to compile or link. Its one fix (writing the project file, for
the bus aliases) is in our own code.

**L3's two causes would each need a change in KiCad** (S2 has the code lines): the parser turning a hidden library
text into an unnamed, empty field (`sch_io_kicad_sexpr_parser.cpp:2453-2455`), and an instance path from another
project kept on the first load and relabelled on save (`sch_screen.cpp:1771-1781`, `sch_io_kicad_sexpr.cpp:1065-1068`).
By the user's answer (Q70 a), no patch is made: L3's miss stays a recorded miss.

**Shown alongside L3** (read 2026-11-18 from the S2 run's `save.json`, which the judge did not print for the three
missed folders): the source folders stayed untouched and no lock file was left. multichannel: 15 files, sha256 before
equals after. One-Air-Max: 11 files, equal. vme-wren: 128 files, equal. All three: `lock_files_left` empty.

### S5: process shape
**(b) a second program, L13 (2026-11-18, right after S3 in the same chain: the same machine, quiet marker, machine
alone, commit `f747073`, the program from `build/s3-with`).** `m8b-sch-spike pipe <root>` loads the project as `read`
does, then answers one request per stdin line on stdout: `ping` → `pong`, `count` → the symbol and net counts, `quit`.
`spike/m8b/s5-pipe.py` started it 20 times per project as a child on pipes. Each start had a fresh, empty KiCad config
folder and no display variables, and ran on a copy of the demo. It timed each start from just before the start to the
first `pong`, then 20 `count` round trips per start (400 per project).

| Project | Start to first answer: median (min, max) of 20 | `count` round trip: median of 400 | Load before → after |
|---|---|---|---|
| ecc83 (26 symbols) | **0.207 s** (0.202, 0.533) | **0.059 ms** | 5.15 12.60 12.93 → 4.82 12.41 12.86 |
| multichannel (169 symbols) | **0.238 s** (0.235, 0.248) | **0.295 ms** | 4.82 12.41 12.86 → 4.52 12.22 12.80 |

The line asks: start under 1 s, round trip under 5 ms; shown, not a stop. All 40 children ended with exit code 0.
The 5- and 15-minute load averages still carry S3's builds, which had just ended; the 1-minute one was about 5 and
falling. One thing to know about the `count` request: it walks the hierarchy for the symbol count (26 and 169: right).
Its net count read 0: the old `CONNECTION_GRAPH`'s net map, which it asks, stays empty under the connectivity
engine this pin uses. So the round trip measured one hierarchy walk plus the pipe, not a net lookup. Output:
`build/s5/pipe-ecc83.json`, `pipe-multichannel.json` (copied to the spike worktree's `build/m8b-results/s5/`).

**(a) one program with both halves: the link try (2026-11-18).** `m8b-both-link`: a program with an empty `main` and
its own `Kiface()`, linked with the board side's whole link set (`pcbnew_kiface_objects` first) and
`eeschema_kiface_objects`. It is configured only with `-DM8B_BOTH_LINK=ON` and kept out of "all" (so no other build
sees it), in a third folder `build/s5-both`. Built by `spike/m8b/s5-both-link.sh 8` on the build machine, commit
`aa2c56e` (the parser fixed and re-run on the kept log at `f747073`), `-j 8` in a **count** chain beside two other
sessions' count chains (load average 22.5 at the end, and 2,343 steps: both read from the job's log on the machine, not in the fetched files). 2,588 s. It **did not link**, as expected:
**40 distinct duplicate symbols** (66 "multiple definition" lines), no undefined reference, no other error. By class:
- the six screen dialogs that exist in both trees with different code (K12 named four):
  `DIALOG_TEXT_PROPERTIES(_BASE)`, `DIALOG_SHAPE_PROPERTIES(_BASE)`, `DIALOG_TABLE_PROPERTIES(_BASE)`,
  `DIALOG_TABLECELL_PROPERTIES(_BASE)`, `DIALOG_GLOBAL_EDIT_TEXT_AND_GRAPHICS(_BASE)`, `PANEL_SETUP_FORMATTING(_BASE)`:
  their constructors, destructors, `TransferDataToWindow`/`FromWindow` and handlers, 35 symbols;
- `TEXT_SEARCH_HANDLER::Search` and `GROUP_SEARCH_HANDLER::Search` (`widgets/search_handlers.cpp` in both trees);
- `checkOverwriteDb(wxWindow*, wxString&, wxString&)` (`sch_design_block_utils.cpp` / `pcb_design_block_utils.cpp`);
- two global variables: `allowedActions` (`tools/sch_selection_tool.cpp` / `tools/pcb_selection_tool.cpp`) and
  `g_excludedLayers` (`panel_eeschema_color_settings.cpp` / `panel_pcbnew_color_settings.cpp`).

The whole list, with both object files for each, is in `build/s5/both-link-duplicates.txt` (copied to the spike
worktree's `build/m8b-results/s5/`). These are only the duplicates the linker reports. Symbols the compiler marks weak
(inline functions, templates, vtables, type information) are not reported when two different classes share a name:
one copy silently wins. So the list is the floor of what a one-program build would have to rename. `build/s5-both` was
deleted afterwards; `df -h /` then: 96 GB, 30 GB used, 67 GB free.

**(c) loading `_eeschema.kiface` as `kicad-cli` does: by reading only (2026-11-18, KiCad `137344c0`).**
- **What the module shows a caller.** All of KiCad builds with hidden symbols (`CMakeLists.txt:293-294`,
  `CMAKE_CXX_VISIBILITY_PRESET hidden`). The module exports one function, `KIFACE_GETTER` (`KIFACE_1`, `include/kiway.h:110,
  590`), which returns the `KIFACE` object. Everything else is reached only through that object's virtual functions
  (`include/kiway.h:152-320`): `OnKifaceStart`/`OnKifaceEnd`/`Reset`, `CreateKiWindow` (windows), `IfaceOrAddress`,
  `HandleJob`, `HandleJobConfig`, `HandleApiOpenDocument`/`HandleApiCloseDocument`, `PreloadLibraries`,
  `ProjectChanged`, `RegisterLibraryHandlers`, `LoadAllLibraries`.
- **Jobs (`HandleJob`):** everything `kicad-cli sch` does, through `EESCHEMA_JOBS_HANDLER` (`eeschema/eeschema.cpp:875-899`):
  netlist, ERC, plot (PDF, SVG, PNG, DXF, PostScript), BOM, upgrade, downgrade, import, diff. Each job loads the
  schematic from a file path and writes files. Reachable, read only.
- **`IfaceOrAddress`** (`eeschema/eeschema.cpp:745-771`): seven services: the schematic netlist as a string
  (`generateSchematicNetlist`), footprint-filter matching, starting and polling the symbol library load, the merge
  driver, and two diff-viewer services. None edits a schematic.
- **Edits are reachable, but only as KiCad API messages.** `HandleApiOpenDocument` loads a schematic into a
  `HEADLESS_SCH_CONTEXT` and registers `API_HANDLER_SCH` on a `KICAD_API_SERVER` the caller passes
  (`eeschema/eeschema.cpp:1294-1325`). That handler serves KiCad's IPC API (protobuf, `kiapi.common` and
  `kiapi.schematic`): `BeginCommit`, `CreateItems`, `UpdateItems`, `DeleteItems`, `EndCommit`
  (`common/api/api_handler_editor.cpp`), and also `GetItems`, the netlist, the hierarchy, page settings, an ERC task,
  saving and exports (`eeschema/api/api_handler_sch.cpp`). `KICAD_API_SERVER` is exported from `kicommon`
  (`include/api/api_server.h:55`), but it takes requests as wx events from its socket (`onApiRequest`,
  `handleApiEvent`, `handleApiRequestString` are private, `:138-146`). So a caller drives it like any API client.
- **Not reachable: our own C++ on a loaded `SCHEMATIC`.** `SCH_COMMIT`, `SCHEMATIC`, `SCH_SYMBOL` and the rest are
  hidden inside the module, so a program that only loads the module cannot call their functions. It would have to
  compile and link eeschema's code itself, and that is shape (b).
- **So, for `ApplySchematic`:** shape (c) could do the reading half: netlist, ERC, plots and BOM through jobs (files
  in, files out). It could edit only through KiCad's API messages: our engine's ops would have to become
  `CreateItems`/`UpdateItems` protobuf requests over KiCad's API server, with KiCad's types and rules, not our own code
  with `SCH_COMMIT`. It could not run our own netlist proof, our layout code or our journal on KiCad's objects in
  memory. Whether the API's item messages cover all `ApplySchematic` needs (symbols from an embedded library, labels,
  no-connect flags, fields) is not read here.

## Gate G1: the lead's reading of every line (2026-11-18)
By the decision lines as committed before the run, and the user's answer Q70 a. The lead checked the S3 and S5
numbers in the raw files (`build/m8b-results/s3/raw.txt`, `s5/pipe-*.json` in the spike worktree).

| Line | Reading | The number |
|---|---|---|
| L1 no screen | pass | 17 of 17 folders |
| L2 netlist equals `kicad-cli`'s (amended before any run) | pass | 17 of 17, both parts |
| L3 save is a fixed point | **miss, accepted by the user (Q70 a); it stays a miss** | first save differs from the second on 3 of 17 (7 sheet files); second equals third on 17 of 17; the three source folders untouched (sha256, no lock file) |
| L4 the saved copy's netlist | pass | 17 of 17 |
| L5 ERC equals `kicad-cli`'s | pass | 17 of 17; only `footprint_link_issues` differs, listed as not run |
| L6 one edit with no frame | pass | 5 of 5 |
| L7 the same bytes from two processes | pass | 5 of 5 |
| L8 no leak | pass, with B518 | 745,792 bytes over 990 pairs (line: under 1 MB) |
| L9 new KiCad patches | **0** | with Q70 a no patch is made |
| L10 build cost | pass | the schematic program adds 381.13 s to a clean engine build of 857.65 s: **0.444 times** (line: at most 1.5); 16 jobs, machine alone |
| L11 launch B's engine untouched | pass | 2,012 steps with and without the schematic targets; `perfboard-engine` 77,171,184 bytes in both (difference 0) |
| L12 the program's size | pass | 67.9 MB (line: at most 150 MB) |
| L13 a call's cost (shown) | within the line | start to first answer 0.207 s (ecc83) and 0.238 s (multichannel), median of 20 starts; a small request's round trip 0.059 ms and 0.295 ms (each the median of 400 trips: 20 starts of 20 trips; the line said 20) |

**Verdict.** By the lines alone G1 does not pass: L3 missed on a small demo. **G1 passes by the user's word (Q70 a,
2026-11-18):** the miss is accepted, stays on record, and no KiCad patch is made. Every other line holds, with 0
patches. The shape is **(b), a second program** (ADR-0030): (a) does not link (40 duplicate symbols in the link try; and one `Kiface()`
per process, by reading, K11), and (c) lets our own code reach nothing inside KiCad.

**What L13 did and did not measure.** The round trip is a pipe, a walk over the sheets and a line back. The `count`
request's net count came back 0 (it asked the old connection graph, which this KiCad leaves empty), so no net lookup
is in that time. T8 measures real calls.

**What the lines did not ask, to keep in mind:** the timed builds used 16 jobs with a fresh compiler cache, and the
cache stored little of KiCad's schematic code (B519), so a rebuild after a clean probably costs about the same again. That is a guess: no rebuild with a warm cache was
timed for the schematic program. The one hint is the engine's second clean build in S3, which had the first build's
cache and took 842.84 s against 857.65 s. An
incremental build after one file of ours changed took 4.65 s.
