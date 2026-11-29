# KiCad: the downgrade to 9.0 calls every via of a KiCad 9 board a loss

Written for KiCad's issue tracker (https://gitlab.com/kicad/code/kicad/-/issues), to be filed by the user
(BACKLOG B487). Nothing has been sent. Found while making perfboard save boards for older KiCad versions, with
KiCad's own downgrade code at our pin (`137344c0`, master of 2026-11-05). perfboard works around it without a
patch (`src/perfboard/kicad/BoardDowngrade.cpp`, `ClearViaProtectionSwitchedOff`).

---

**Title:** Export to 9.0 reports "Via protection" as a loss for every via loaded from a 9.0 board

**Version:** master `137344c0` (board file 20261031), `kicad-cli pcb downgrade` and File > Export to an older
version, Linux.

**What happens.** Open any board saved by KiCad 9.0 that has vias, and export it back to KiCad 9.0. The report
lists "Via protection (N): IPC-4761 covering, plugging, capping, and filling are removed", one per via, so the
export is lossy and needs `--force`. Nothing is lost: KiCad 9.0 has no via protection, and the board never had any.

**Why.** The board loader gives every via of a file older than 20250228 an explicit "off" for its six protection
values, on purpose, so that an old board doesn't inherit protection from the stackup
(`pcbnew/pcb_io/kicad_sexpr/pcb_io_kicad_sexpr_parser.cpp`, the `m_requiredVersion < 20250228` block in the via
parser). The downgrade's `hasViaProtection` (`pcbnew/downgrade/board_downgrade.cpp`) counts a value that is set at
all, `has_value()`, so the loader's explicit "off" counts as protection.

**To see it (one file):**

```
kicad-cli pcb downgrade --dry-run --target 9.0 demos/openair-max/One-Air-Max.kicad_pcb
```

One-Air-Max is a KiCad 9.0 file (version 20241229) in KiCad's own `demos/`. Expected: nothing to approximate or
drop. Seen (the same code called from our engine): "Via protection (410)", one per via, so the export is refused
without `--force`.

**A fix that keeps the safety of the rule:** count a via only when one of its values is "on"
(`value_or(false)`), or, for a target older than 20250228, treat an explicit "off" as nothing to drop, since that
is what such a target means by no value. Values that are "on", and the board-wide defaults in the design settings,
stay a loss as today.
