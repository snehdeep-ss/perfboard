# KiCad: the zone fill waits forever for two zones with the same priority and the same ID

Status: written 2026-11-19, NOT sent. Only the user sends it.

Written for KiCad's issue tracker (https://gitlab.com/kicad/code/kicad/-/issues), to be filed by the user
(BACKLOG B607, found in B601). Nothing has been sent. All code lines below are KiCad at our pin `137344c0`
(master of 2026-11-05), read from the source. There is no KiCad patch with this report (the user decided so,
Q71 a).

---

**Title:** `ZONE_FILLER::Fill` never returns when two overlapping zones of different nets have the same priority
and the same ID (reached by loads that do not repair IDs, such as `kicad-cli`)

**Version:** master `137344c0` (2026-11-05), Linux. We used a headless program of ours that links pcbnew's board
code, built on this commit. Our build carries small patches to KiCad (the router, the ratsnest, DRC,
connectivity, the Specctra export and a polygon transform in `pcb_shape.cpp`). None of them touches the zone,
the fill, the ID or the file-reading code (checked in the patches' `+++` paths). We did not test a KiCad release
(9.x or 10.x). We did not run the KiCad program (GUI) or `kicad-cli` at all: what they would do is from reading
the code, see "Who is hit".

**What happens.** KiCad 5 saved many zones as `(tstamp 0)`. KiCad reads that as the all-zero ID, so an old board
can load with several zones that share one ID. If two of them are on the same layer, have different nets, have
the same priority and are close (their outlines are within about the worst clearance of each),
`ZONE_FILLER::Fill` waits for ever. The call uses no CPU and does not return. Cancel in a progress reporter does
not end it either (see "Why it never ends"). From reading the code, the KiCad program repairs duplicate IDs
after it opens a board, so we expect it to be safe. `kicad-cli` and other headless loads do not, so
`kicad-cli pcb drc --refill-zones` on such a board should hang (not tested).

**The one-file case.** A hand-made board in KiCad 5.1's format (`version 20171130`): a 40 x 30 mm outline, no
parts, no tracks, and two zones on F.Cu that overlap (we can attach the file, `zone-twins.kicad_pcb`):

| Zone | Net | Layer | Priority | ID in the file |
|---|---|---|---|---|
| 1 | `+5V` | F.Cu | 2 | `(tstamp 0)` |
| 2 | `+12V` | F.Cu | 2 | `(tstamp 0)` |

It is modelled on a real board: the mainboard of wntrblm/Sol (a public KiCad 5.1 board), where the pours `+5V`
and `+12V` on F.Cu tie in the same way. We have seen this in that one board only. We did not measure how common
it is.

## Steps to reproduce

What we ran (all of it), with our headless program:

- **One-file board.** The program loads the file and calls
  `ZONE_FILLER::Fill( const std::vector<ZONE*>&, bool, wxWindow* )` on both zones, through a `BOARD_COMMIT`, with
  no progress reporter. The call did not return: we killed it at 90 s, with 0.00 s of CPU used. The same file
  with the second zone's `(tstamp 0)` changed to `(tstamp 1)`: the fill ends in 0.29 s.
- **The real Sol mainboard** (not the one-file board). Our route step called the fill and waited for ever. We
  stopped it with gdb after 150 s. The board thread was in the 20 ms sleep loop of `run_fill_waves` (below), and
  threads 2 to 17 (KiCad's pool, 16 threads) were all idle in `BS::thread_pool::worker`: no fill task was queued
  or running. `strace` showed only the 20 ms sleeps. In a copy of that board with its five `(tstamp 0)` zones
  given different time stamps, the same route ends in 10 s.

What we did **not** run: `kicad-cli pcb drc --refill-zones` on the one-file board, or "Fill all zones" in the
GUI. A developer can try the first one:

```
kicad-cli pcb drc --refill-zones zone-twins.kicad_pcb
```

From reading the code (not tested) it reaches the same `Fill` call: `pcbnew/pcbnew_jobs_handler.cpp:2993`
(`if( drcJob->m_refillZones )`) and `:2998` call `ZONE_FILLER_TOOL::FillAllZones`, which calls
`m_filler->Fill( toFill )` at `pcbnew/tools/zone_filler_tool.cpp:232`. The job loads the board through
`PCBNEW_JOBS_HANDLER::getBoard` (`:540-575`) and `BOARD_LOADER::Load` (`:574`).

## The cause, step by step

1. **A KiCad 5 zone gets the all-zero ID.** The board parser reads `(tstamp ...)` and `(uuid ...)` of a zone
   alike: `pcbnew/pcb_io/kicad_sexpr/pcb_io_kicad_sexpr_parser.cpp:9685-9689` (`case T_tstamp: case T_uuid:` ...
   `zone->SetUuidDirect( CurStrToKIID() )`). `CurStrToKIID` (`:10737-10757`) builds `KIID( idStr )`. (When a board
   is appended to an open one it makes a fresh ID instead, `:10746-10750`, so appending cannot tie.) In
   `common/kiid.cpp:108-132` a string of 1 to 8 hex digits is a legacy time stamp that fills only the last four
   bytes of the ID. The string `"0"` therefore gives 16 zero bytes, the same as `niluuid` (`common/kiid.cpp:58`).
   The ZONE constructor (`pcbnew/zone.cpp:54`) made a normal ID first, and `SetUuidDirect` replaced it. The parser
   has no version check and no repair for this.
2. **A tie is broken by the ID.** `ZONE::HigherPriority` (`pcbnew/zone.cpp:543-554`) compares the teardrop type,
   then the assigned priority (`:550-551`), and then returns `m_Uuid > aOther->m_Uuid` (`:553`). `KIID::operator>`
   is `include/kiid.h:159-162`. For two zones with the same priority and equal IDs the result is `false` in both
   directions: neither is higher than the other.
3. **Each zone then waits for the other.** In `ZONE_FILLER::Fill`, the local `zone_fill_dependency`
   (`pcbnew/zone_filler.cpp:930-964`) says whether zone A must wait for zone B's fill. It does not if: B's fill
   is done (`:939`), B is a rule area (`:944`), B has no area (`:948`), the zones share no layer (`:952`),
   `aZone->HigherPriority( aOtherZone )` (`:955`), or the nets are the same (`:959`). Otherwise A waits when the
   two outlines are near enough (`zoneKnockoutMayInteract`, `:551-577`). "Near enough" is about the board's worst
   clearance: the reach is the worst clearance plus `m_zoneKnockoutSlack` (the extra clearance setting plus the
   fill's max error, `:386`) plus the zone's minimum thickness, plus the corner radius where a fillet or chamfer
   applies (`:553-565`). For our two zones: different nets, same layer, close, and `HigherPriority` false both
   ways. So A waits for B **and** B waits for A. The fill flags are clear at this point (`ZONE::UnFill`, through
   `unFillLocked` from `pcbnew/zone.cpp:571`, resets them at `:587`; it is called at `zone_filler.cpp:927`), so
   line 939 does not help.
4. **The dependency graph has a cycle.** `run_fill_waves` (`zone_filler.cpp:1026-1193`) builds `successors` and
   `inDegree` for every (zone, layer) pair: `addDependency` (`:1079-1093`) adds an edge when `aHasDependency`
   (`fill_item_dependency`, `:972-980`, which ends in `zone_fill_dependency`) says so. With the cycle both zones
   get `inDegree` 1.
5. **Only zones with in-degree 0 are started.** `roots` (`:1161-1168`) holds the pairs with `inDegree == 0`;
   only those are `dispatch`ed (`:1170-1171`). A started fill releases its successors when it ends
   (`:1149-1152`). Our two zones are not roots, and nothing releases them. (On a board whose only zones are
   these two, there are no roots at all, so no task is ever started. This is the one-file board.)
6. **The wait loop never ends.** `remaining` is set to the number of fills (`:1122`) and is decremented only when
   a fill ends (`:1158`). The board thread waits with `while( remaining.load( std::memory_order_acquire ) > 0 )`
   and a 20 ms sleep (`:1174-1185`). With a cycle `remaining` stays above 0 for ever. This is the loop in the
   gdb stack.

### Why it never ends, even with Cancel

In the loop (`:1174-1185`), `m_progressReporter->IsCancelled()` only sets the local `cancelled` flag
(`:1180-1181`). The loop condition is still `remaining > 0`. `IsCancelled()` and `cancelled` are read by the fill
and tessellate lambdas (`:985`, `:1007`) and by `process` (`:1155`), which only skip work, and no task is running.
So a cancel cannot end the wait.

### A tie is also a problem for the result

The knockout code uses `HigherPriority` too: `pcbnew/zone_filler.cpp:2830` (in `buildCopperItemClearances`) and
`:2909` (in `buildDifferentNetZoneClearances`, `:2875`) cut a clearance gap into a zone only for a different-net
zone that is `HigherPriority`. With a tie neither cuts the other, so even without the wait, two different-net
zones with a tie would be filled over each other. So the order must be total (fix 1), not only the wait.

## Who is hit

From reading the code. We did not run the KiCad program or `kicad-cli`.

- **The KiCad program (GUI) should be protected.** After it loads an existing board, `PCB_EDIT_FRAME::
  OpenProjectFiles` (`pcbnew/files.cpp:490`) runs `PCB_ACTIONS::repairBoard` (`pcbnew/files.cpp:878`). That
  reaches `BOARD_EDITOR_CONTROL::RepairBoard` (`pcbnew/tools/board_editor_control.cpp:797`), which calls
  `BOARD::RepairDuplicateItemUuids` (`:803`, defined at `pcbnew/board.cpp:2298`). That function walks the board's
  items, zones included (`:2353-2365`, over `GetItemSet()`; `collectOwnedItems` adds `m_zones`, `:4221`). The
  first item with an ID keeps it, and a later item with the same ID gets a new random one through `RebindItemUuid`
  (`:2308-2311`). So the second all-zero zone gets a new ID, and the tie is gone before a fill. Which of the two
  keeps the zero ID depends on the order of `GetItemSet()`, which we did not check.
- **`kicad-cli` and other headless loads are not protected.** `BOARD_LOADER::Load` (`pcbnew/board_loader.cpp:43-89`)
  has no repair, and `PCBNEW_JOBS_HANDLER::getBoard` (`pcbnew_jobs_handler.cpp:540-575`) uses it as it is. So
  `kicad-cli pcb drc --refill-zones` (above) and any other job that loads a board and fills the zones should hang
  on such a board. Other callers of `BOARD_LOADER::Load` (`pcbnew/pcbnew.cpp:1166`,
  `pcbnew/api/headless_pcb_context.cpp:293`, `pcbnew_jobs_handler.cpp:4254`): we did not check whether they
  repair afterwards. We did not check the Python and API loaders.
- A hang in `kicad-cli` is a quiet one: a CI job that refills zones on an old board never ends.
- KiCad already treats the all-zero ID as "no item": `BOARD::ResolveItem` (`pcbnew/board.cpp:2150-2151`) and
  `BOARD_COMMIT::ResolveItem` (`pcbnew/board_commit.cpp:1089-1090`) return nothing for `niluuid`. So such a zone
  cannot be found by its ID anyway.

## Two possible fixes (descriptions only)

**Fix 1: make the order total, so a tie cannot exist.** In `ZONE::HigherPriority` (`pcbnew/zone.cpp:543`), when
the priority and the ID are equal, break the tie by something that is always different and the same on every load
of the same file. A memory address must not be used (it differs between runs). Every caller of `HigherPriority`
would then agree: `pcbnew/zone_filler.cpp:955` (the wait), `:1445` (the refill's dependency test), `:2830` and
`:2909` (the knockouts), `:4642` (the refill's knockout set; the comment near `:4690` mentions the UUID
tie-break), `pcbnew/zone.cpp:1930` (the zone's board outline), and the two sorts
(`pcbnew/zone_settings_bag.cpp:52`, `pcbnew/zone_manager/model_zones_overview.cpp:47`). A change only in
`zone_fill_dependency` would leave `:2830` and `:2909` with the tie.

The tie-break key should **not** be the zone's place in the board's zone list. The writer saves the zones through
a `std::set<BOARD_ITEM*, BOARD_ITEM::ptr_cmp>` (`pcbnew/pcb_io/kicad_sexpr/pcb_io_kicad_sexpr.cpp:918-919`), and
for equal IDs `ptr_cmp` ends with the memory address (`pcbnew/board_item.cpp:427-439`, the address at `:438`). So
two tied zones can swap places in the saved file, and after a save and a reload a tie-break by place would pick
the other winner. A better key is one taken from the zone itself, for example the net name, then the position of
the zone's first outline corner (`ZONE::GetCornerPosition`, `pcbnew/zone.h:659`), then the layer set. This is a
suggestion only. Two zones that are equal in all of these are a degenerate case and still need a last resort.

What fix 1 could break: (a) the fills of existing boards with an exact tie could change, because one zone now
cuts the other (before, with different nets, the fill hung or the zones overlapped; with the same net the copper
is mostly the same, but the refill's cache and fill hash could differ); (b) the winner of a tie must not change
when the file is saved and loaded again, which is why the key above avoids the list place; (c) a key that is
slow to compute would cost time in the hot loops, so it could be cached when the zone is changed. It needs a
regression test: two tied zones fill, with the same result on every run and after a save and a reload.

**Fix 2: do in `BOARD_LOADER::Load` what the KiCad program already does after a load.** In `BOARD_LOADER::Load`
(`pcbnew/board_loader.cpp:43-89`), once the board is read, call `BOARD::RepairDuplicateItemUuids()`
(`pcbnew/board.cpp:2298`), as the GUI does through `repairBoard` (`pcbnew/files.cpp:878`). Then every headless
caller gets what the program gets, and zones that share a non-zero ID (for example after a copy-paste in an old
file) are covered too. A smaller form is in `PCB_IO_KICAD_SEXPR_PARSER::parseZONE`, in the `case T_tstamp:` block
(`pcb_io_kicad_sexpr_parser.cpp:9685-9689`): if `CurStrToKIID()` gives `niluuid`, keep the random ID the ZONE
constructor made. That form does not cover shared non-zero IDs. What fix 2 could break: (a) the ID of a repaired
zone differs from the file, so a file under version control gets a diff when it is saved; (b) the new ID is
random, so it differs on every load unless a seeded or name-based ID is used (`KIID::FromName`,
`common/kiid.cpp:237`, exists), which matters to a caller that keeps IDs between sessions; (c) the repair walks
every item once, a small cost on a big board; (d) it does not protect a zone given an equal ID after the load (a
plugin or the API), so fix 1 is the one that cannot be hit again. If only one change is made, fix 2 is the
smaller; fix 1 removes the hang for any equal IDs.

A third, smaller guard that is not a fix: in `run_fill_waves`, after the graph is built, if no fill is in flight
and `remaining > 0`, stop waiting and report a failure (`Fill` returns `false`, and `FillAllZones` then reverts
the commit, `zone_filler_tool.cpp:253`). It would turn a hang into an error. It needs care because the detached
tasks capture locals by reference (`:1187-1192`).

## What we did on our side meanwhile

Our program gives a zone with the all-zero ID, or with an ID an earlier zone already has, a new ID at load. It
also refuses to refill a board in which two zones tie, instead of calling `ZONE_FILLER::Fill`.
