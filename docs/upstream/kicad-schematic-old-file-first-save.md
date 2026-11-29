# KiCad: the first save of an older schematic is not a fixed point (two causes)

> **Our own notes: delete this block before filing.** Written for KiCad's issue tracker
> (https://gitlab.com/kicad/code/kicad/-/issues). **Nothing has been sent. Sending it is the user's decision.**
> Ours: BACKLOG B516 and B517; found by the M8b spike (`docs/research/schematic-headless-spike.md`, S2, "The L3
> misses and their causes"; no patch made, S4). The two causes are not linked; they may be filed as two issues.

Our KiCad tree carries 11 small patches of our own (`patches/`). They touch only the root `CMakeLists.txt` (a build
hook for our program) and pcbnew code (`specctra_export`, ratsnest, DRC, connectivity, `pcb_shape`, the router).
None touches `eeschema/` or `common/`, so they play no part here.

---

**Title (cause 1):** Hidden text in a library symbol of an older schematic loses its content on load and comes back
as an empty "Field42"

**Title (cause 2):** A symbol instance under another project's name survives the first load and is pruned on the
second, so the first save is not a fixed point

**KiCad version:** master `137344c0` (2026-11-05), Linux. The files are KiCad's own demos, file version 20250114
(written by 9.0).

**How we found it.** A headless program built on KiCad's schematic code loads each demo, saves it (A), loads A and
saves it (B), loads B and saves it (C), and compares the bytes. On three demo folders A differs from B, and B equals
C: the second save is a fixed point, the first is not.

---

## Cause 1: hidden text in a library symbol

### What happens

An older file may hold a hidden `(text ...)` inside a library symbol. On load, the parser turns it into a field, as
its comment says, "Convert hidden symbol text (which is no longer supported) into a hidden field". But the field it
makes copies nothing from the text. So:

- **The text's content is lost on load** ("V+" and "V-" in multichannel's TL072CD, "+" in its CTEB capacitor).
- The field is named "Field42", is visible (but empty, so nothing shows), and sits at the default place and size.
- It is not tied to the text's unit or body style any more.
- On save it is written before Reference, once for each hidden text, all with the same name.
- On the next load these are ordinary user fields: they move after the mandatory fields and the repeated names
  become `Field42_1`, `Field42_2` and so on. So the second save differs from the first; the third equals the second.

What the user loses: the text, with its place and size. In our run the netlist of the saved copy matched the
original's. (We did not compare ERC before and after the loss.)

### The file that shows it (KiCad's own tree)

`demos/multichannel/channel_strip.kicad_sch`, inside `lib_symbols`, symbol `multichannel_mixer:TL072CD`, unit
`TL072CD_1_1`, lines 2925-2944:

```
				(text "V+"
					(at 5.08 -1.27 900)
					(effects
						(font
							(size 1.016 1.016)
						)
						(justify left bottom)
						(hide yes)
					)
				)
				(text "V-"
					(at 5.08 -8.89 900)
					(effects
						(font
							(size 1.016 1.016)
						)
						(justify right bottom)
						(hide yes)
					)
				)
```

TL072CD holds 8 such hidden texts ("V+" and "V-" in each of its 4 unit and body style blocks), in both
`channel_strip.kicad_sch` (lines 2925 to 3451) and `multichannel_mixer.kicad_sch` (lines 3380 to 3906). The CTEB
symbol holds one hidden "+" (`channel_strip.kicad_sch` line 1450, `multichannel_mixer.kicad_sch` line 2069). In the
files our program saved, TL072CD got 8 "Field42" fields and CTEB got 1: the counts match. `demos/vme-wren` shows the
same in four sheets (`clocks`, `fpga-config`, `fpga-hd-banks`, `fpga-hp-banks`).

### Steps to reproduce

1. Copy `demos/multichannel` to a scratch folder.
2. In the copy, run `kicad-cli sch upgrade --force multichannel_mixer.kicad_sch` and keep the file it wrote (save 1).
3. Run the same command again (save 2), and once more (save 3).
4. Compare: save 1 differs from save 2; save 2 equals save 3. Save 1 has `(property "Field42" ""` lines before
   `(property "Reference"` in the TL072CD symbol; save 2 has them after the mandatory fields, renamed `Field42_1`
   and so on. The texts "V+" and "V-" are in neither.

**What we ran:** `kicad-cli sch upgrade --force` three times on a copy of the multichannel folder, built from the
tree above: save 1 differed from save 2, save 2 equalled save 3, with the same `Field42` lines. Our own program
showed the same on multichannel and vme-wren. The other details (the field's place, size, unit, the order of the
lines) are read from the code below, not from a run.

### The code

1. `eeschema/sch_io/kicad_sexpr/sch_io_kicad_sexpr_parser.cpp:2453-2455`, in `parseSymbolText()`:

   ```cpp
   // Convert hidden symbol text (which is no longer supported) into a hidden field
   if( !text->IsVisible() )
       return new SCH_FIELD( text.get(), FIELD_T::USER );
   ```

2. `SCH_FIELD` has two constructors that take a pointer first (`eeschema/sch_field.h:55` and `:57`):

   ```cpp
   explicit SCH_FIELD( SCH_ITEM* aParent, FIELD_T aFieldId = FIELD_T::USER, const wxString& aName = wxEmptyString );
   explicit SCH_FIELD( SCH_ITEM* aParent, SCH_TEXT* aText );
   ```

   The call passes `FIELD_T::USER` as the second argument, so it picks the first one (`eeschema/sch_field.cpp:139`):
   the text object becomes the field's **parent**, not its source. The one that copies a text
   (`sch_field.cpp:177-182`, `SCH_ITEM::operator=( *aText ); EDA_TEXT::operator=( *aText );`) is not called.

3. What the first constructor gives (`sch_field.cpp:139-174`):
   - text: empty (nothing is copied);
   - name: `GetDefaultFieldName( FIELD_T::USER, TRANSLATED )` (`sch_field.cpp:147`), which is
     `GetUserFieldName( 42, ... )` (`common/template_fieldnames.cpp:84`), that is "Field42";
   - visibility: `SetVisible( true )` (`sch_field.cpp:150`), so the hidden flag is dropped;
   - ordinal (the sort order of user fields): set only when the parent is a symbol, a library symbol or a label
     (`sch_field.cpp:162-167`). The parent here is a `SCH_TEXT`, so it stays 0, the default (`sch_field.cpp:128`).
   - Position, size, justification, unit and body style are not copied either.

4. The parent is put right after: the caller sets it to the library symbol (`sch_io_kicad_sexpr_parser.cpp:608` and
   `:637`, and `LIB_SYMBOL::AddDrawItem`, `eeschema/lib_symbol.cpp:1508`). So no pointer to the freed text stays
   behind. But the ordinal is not set again, so it stays 0.

5. On save, `LIB_SYMBOL::GetFields` sorts the fields by ordinal (`lib_symbol.cpp:1893-1897`). A mandatory field's
   ordinal is its id (`sch_field.h:147`), and Reference's id is 1 (`include/template_fieldnames.h:42-46`). So the
   ordinal-0 fields come first. `saveField` writes them with name "Field42", empty text, and no `hide`
   (`sch_io_kicad_sexpr_lib_cache.cpp:735-762`).

6. On the next load each one is a normal property: it gets a new ordinal after the others
   (`sch_io_kicad_sexpr_parser.cpp:1441`, `LIB_SYMBOL::GetNextFieldOrdinal`, `lib_symbol.cpp:2010`), and a repeated
   name gets `_1`, `_2` and so on (`sch_io_kicad_sexpr_parser.cpp:1558-1578`). That loop tries 9 new names, so a
   symbol with more than 10 hidden texts would also drop the extra fields on the second load (read from the code,
   not seen).

### Does KiCad's own editor do the same? (our reading, not tested)

By the code, yes. The editor opens a `.kicad_sch` through the same `SCH_IO_KICAD_SEXPR` reader and the same
`parseSymbolText()`, and `kicad-cli` shows it as well. So opening such a file in the editor should already show the
empty "Field42" fields and no "V+" / "V-" text, before any save. We did not open the file in the editor.

### What we think was meant (our reading)

The comment says "into a hidden field". We think the intent was a field that keeps the text's content, place, size
and hidden flag, that is, the copying constructor, for example `new SCH_FIELD( nullptr, text.get() )`.

### A possible fix (a suggestion; we wrote no patch)

Call the copying constructor, and once the field is in its library symbol, give it a fresh ordinal and a unique
name (for example "Text", "Text_1", ...). With the copying constructor alone, every field would still be named
"Field42" with ordinal 0, so the second load would still rename and move them.

---

## Cause 2: a symbol instance under another project's name

### What happens

A symbol may carry instance data (its reference per sheet path) under `(project "" ...)`, an empty project name. On
the first load, pruning skips every instance whose project name is not the current project's, so a stale path is
kept. On save, the writer labels every instance whose path starts at the root sheet with the **current** project's
name. On the next load that stale path now belongs to this project, is found not to be valid, and is pruned. So the
first save differs from the second; the second equals the third. No data is lost: only a stale path goes, one save
later than it could.

### The file that shows it (KiCad's own tree)

`demos/openair-max/Battery-Holder.kicad_sch`, symbol R20 (uuid `7fdff635-3cdd-4a41-8001-6e5a1aacd3c1`), lines
7450-7461:

```
		(instances
			(project ""
				(path "/dd437b17-cf31-411e-a879-d9d26676cd44"
					(reference "R20")
					(unit 1)
				)
				(path "/dd437b17-cf31-411e-a879-d9d26676cd44/7de72618-d8c9-4e10-8ded-94a4d7241650"
					(reference "R20")
					(unit 1)
				)
			)
		)
```

`dd437b17-...` is the root sheet's uuid (`One-Air-Max.kicad_sch` line 5). `7de72618-...` is the sheet that uses
`Battery-Holder.kicad_sch` (`One-Air-Max.kicad_sch` line 33229). So the first path points at the root sheet only,
for a symbol that lives in a sub-sheet: it is stale. The second path is the real one.

### Steps to reproduce

Our program showed it: on a copy of `demos/openair-max`, save 1 of `Battery-Holder.kicad_sch` holds both paths
under `(project "One-Air-Max" ...)`; save 2 holds only the second path; save 3 equals save 2.

To see it in KiCad (read from the code, **not run**): open a copy of `One-Air-Max.kicad_pro` in the schematic
editor, save, close, open again, save again, and compare `Battery-Holder.kicad_sch` after each save. We do not offer
`kicad-cli sch upgrade` for this one: by the code (`eeschema/eeschema_jobs_handler.cpp:1463-1488`) it writes only
the file it is given, after a second, bare read of that file, so it may not show it. We did not run it on this
folder.

### The code

1. `eeschema/sch_screen.cpp:1749-1793`, `SCH_SCREEN::PruneOrphanedSymbolInstances`. Lines 1771-1773:

   ```cpp
   // Ignore instance paths from other projects.
   if( aProjectName != instance.m_ProjectName )
       continue;
   ```

   On the first load the instance's project name is "" and the current one is "One-Air-Max", so the stale path is
   kept. On the second load the names match. `/dd437b17-...` is found as a sheet path, but its screen is the root's,
   not `Battery-Holder`'s, so it is pruned (lines 1775-1783).

   The same pruning runs on every load path: `eeschema/eeschema_helpers.cpp:342` (used by `kicad-cli`) and
   `eeschema/files-io.cpp:728` (the editor).

2. `eeschema/sch_io/kicad_sexpr/sch_io_kicad_sexpr.cpp:1065-1068`, in the symbol writer:

   ```cpp
   if( aSchematic.IsTopLevelSheetUuid( uuid ) )
       projectName = m_schematic->Project().GetProjectName();
   else
       projectName = instances[0].m_ProjectName;
   ```

   The writer's own orphan check just above (`isOrphaned`, line 1038) does not drop the stale path, because a
   sheet path `/dd437b17-...` exists (the root's). It does not check that the path's screen holds this symbol, as
   the pruning does.

### What we think was meant (our reading)

Either the stale path should be dropped on the first load (it lies in this project's hierarchy), or the writer
should keep the project name it read. Today the two steps disagree about who owns an instance: pruning goes by the
stored name, the writer by the path's first sheet.

### A possible fix (a suggestion; we wrote no patch)

In `PruneOrphanedSymbolInstances`, treat an instance whose path starts at a top-level sheet of this schematic as
this project's, whatever its stored name (the test the writer uses, `SCHEMATIC::IsInstancePathInProject`). Or make
the writer's `isOrphaned` test also check that the path's screen holds the symbol.

---

## What we did not check

- We did not open any file in KiCad's editor. Every statement about the editor is read from the code.
- We ran `kicad-cli sch upgrade --force` only on multichannel (three times). Not on vme-wren, not on openair-max.
- We did not check a released KiCad (9.0.x); only master `137344c0`.
- We did not check which KiCad version wrote the hidden library texts or the empty project names, nor whether
  newer files can still hold them.
- For cause 1, the field's place, size and lost unit, and the drop past 10 repeated names, are read from the code
  only.
- Whether "Field42" is translated in a non-English user interface (the name comes from the TRANSLATED path,
  `template_fieldnames.cpp:84`): not checked.
- We read none of KiCad's dialog code; this report does not depend on it.
