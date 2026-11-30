"""The schematic tools' arguments and answers (M8b-T9): the ops by meaning as the AI gives them, the engine's
`SchematicTransaction` made from them, and each answer as text. Pure functions: no engine, no MCP.

The engine draws a schematic from ops by meaning (M8b-T5, T6): sheets, parts with their symbol's text, pins
joined by net name; never places. After every transaction it proves the drawing (KiCad's netlist of it equals
the design), or refuses the whole transaction. The rules and codes are the engine's
(`src/perfboard/schematic/README.md`); the adapter checks only the shape of what the AI gives.

The pydantic models are the tools' argument shapes (MCP gives the AI their JSON schema), not engine types: the
requests are the generated proto's.
"""

from __future__ import annotations

import re
from collections.abc import Sequence
from pathlib import Path
from typing import Annotated, Literal

from perfboard.engine.v2 import perfboard_engine_pb2 as pb
from pydantic import BaseModel, Field

from perfboard_mcp import answers
from perfboard_mcp.calculators import Source

# A sheet view's lists are cut to this many items by default.
DEFAULT_SHEET_ITEMS = 40
# ERC findings shown by default (the counts are always whole).
DEFAULT_ERC_FINDINGS = 15
# Ops of one answer named one by one; the rest are counted.
MAX_OPS_SHOWN = 30
# A new schematic's name: the engine's rule for NewSchematic.name (letters, digits, '-', '_', '.', at most 64,
# not starting with '.'); a save folder's name follows the same rule.
_PLAIN_NAME = re.compile(r"[A-Za-z0-9_\-][A-Za-z0-9_.\-]{0,63}")
# A note's pointer to our own backlog ("(B516)"), which means nothing to the AI or the user.
_BACKLOG_ROW = re.compile(r" \(B\d+\)")
# The project files a schematic project is opened by.
_PROJECT_ENDINGS = (".kicad_pro", ".kicad_sch")

READ_ONLY_WORDS = (
    "opened read only: run_erc, schematic_sheet, render_sheet and save_schematic work; apply_schematic and "
    "undo_schematic are refused (READ_ONLY_PROJECT): editing an opened schematic is not built yet"
)
PRL_NOT_COPIED = (
    "KiCad's view settings (.kicad_prl: zoom, open sheets) are not copied; KiCad makes new ones when it "
    "opens the copy, and nothing of the design is in them"
)
OPENED_COPY = (
    "this copy is what KiCad's loading made of the user's files, written by our KiCad: a sheet an older "
    "KiCad wrote may differ from the original in more than its version (KiCad's load can change an older "
    "file; for example a hidden text of an old library symbol is lost). The user's own files are untouched"
)


class Pin(BaseModel):
    """One pin of a part."""

    part: str = Field(description='its reference ("U1"), or "@<op id>" for a part this call adds')
    pin: str = Field(description='the pin\'s number as its symbol gives it ("2", "D8"), not its name')


class _Op(BaseModel):
    """What every op carries: an id, why, and where its facts come from."""

    id: str = Field(default="", description='names the op in the answer and in "@<id>"; empty: op1, op2, ...')
    rationale: str = Field(default="", description="why, in a sentence (kept in the journal)")
    sources: list[Source] = Field(
        default_factory=list, description="where the part, value or connection comes from (datasheet page)"
    )


class AddSheet(_Op):
    op: Literal["add_sheet"]
    name: str = Field(description="a new sheet under the root (one level only)")


class AddSymbol(_Op):
    op: Literal["add_symbol"]
    prefix: str = Field(description='the reference\'s letters ("R", "U", "SW"): the engine gives the number')
    symbol_text: str = Field(
        default="",
        description='the symbol as KiCad writes it, one (symbol "Lib:Name" ...) with its pins, checked '
        "against the datasheet's pin list",
    )
    library_name: str = Field(
        default="", description='instead of the text: "Lib:Name" of a symbol this session was given as text'
    )
    sheet: str = Field(default="", description="the sheet's name; empty: the root sheet")
    fields: dict[str, str] = Field(
        default_factory=dict, description="Value, Footprint (lib:name), Datasheet, MPN, ...; never Reference"
    )


class SetFields(_Op):
    op: Literal["set_fields"]
    part: str = Field(description='its reference, or "@<op id>"')
    fields: dict[str, str] = Field(description="an empty value removes a field of yours")


class Connect(_Op):
    op: Literal["connect"]
    net: str = Field(description='the net\'s name ("GND", "+3V3", "SDA"); a new name makes a new net')
    pins: list[Pin] = Field(description="the pins to put on it (a pin on another net is refused)")


class Disconnect(_Op):
    op: Literal["disconnect"]
    pins: list[Pin] = Field(description="the pins to take off their nets (also removes a no-connect mark)")


class NameNet(_Op):
    op: Literal["name_net"]
    old_name: str
    new_name: str = Field(description="not a name another net has (renaming never joins nets)")


class MarkNoConnect(_Op):
    op: Literal["mark_no_connect"]
    pin: Pin = Field(description="a pin meant to stay open (never a power input)")


class RemoveSymbol(_Op):
    op: Literal["remove_symbol"]
    part: str = Field(description="its reference; its pins leave their nets")


SchOp = Annotated[
    AddSheet | AddSymbol | SetFields | Connect | Disconnect | NameNet | MarkNoConnect | RemoveSymbol,
    Field(discriminator="op"),
]


def _pin(pin: Pin) -> pb.PinRef:
    return pb.PinRef(refdes=pin.part, pin=pin.pin)


def _sources(sources: Sequence[Source]) -> list[pb.Source]:
    return [pb.Source(kind=s.kind, title=s.title, locator=s.locator, quote=s.quote) for s in sources]


def to_op(op: SchOp, number: int) -> pb.SchOp:
    """One op as the engine's; `number` (from 1) names an op given no id. ValueError for a shape the engine
    would refuse anyway, said in the adapter's words."""
    made = pb.SchOp(op_id=op.id or f"op{number}", rationale=op.rationale, sources=_sources(op.sources))
    match op:
        case AddSheet():
            made.add_sheet.CopyFrom(pb.AddSheet(name=op.name))
        case AddSymbol():
            if bool(op.symbol_text) == bool(op.library_name):
                raise ValueError(
                    f"op {made.op_id}: give the symbol either as symbol_text (its KiCad text) or as "
                    "library_name (a symbol this session was given as text), not both and not neither"
                )
            made.add_symbol.CopyFrom(
                pb.AddSymbol(
                    refdes_prefix=op.prefix,
                    symbol_text=op.symbol_text,
                    symbol_lib_id=op.library_name,
                    sheet=op.sheet,
                    fields=op.fields,
                )
            )
        case SetFields():
            made.set_fields.CopyFrom(pb.SetFields(symbol=pb.ItemRef(refdes=op.part), fields=op.fields))
        case Connect():
            made.connect.CopyFrom(pb.Connect(net=op.net, pins=[_pin(pin) for pin in op.pins]))
        case Disconnect():
            made.disconnect.CopyFrom(pb.Disconnect(pins=[_pin(pin) for pin in op.pins]))
        case NameNet():
            made.name_net.CopyFrom(pb.NameNet(old_name=op.old_name, new_name=op.new_name))
        case MarkNoConnect():
            made.mark_no_connect.CopyFrom(pb.MarkNoConnect(pin=_pin(op.pin)))
        case RemoveSymbol():
            made.remove_symbol.CopyFrom(pb.RemoveSymbol(symbol=pb.ItemRef(refdes=op.part)))
    return made


def transaction(branch: pb.BranchRef, ops: Sequence[SchOp], intent: str) -> pb.SchematicTransaction:
    """The ops as one transaction: all or nothing (the engine's default)."""
    if not ops:
        raise ValueError("give at least one op")
    return pb.SchematicTransaction(
        branch=branch,
        intent=intent or "change the schematic",
        ops=[to_op(op, number) for number, op in enumerate(ops, start=1)],
    )


def check_name(name: str, what: str) -> str:
    """A new schematic's or a save folder's name: a plain name, so it can't lead anywhere else."""
    if not _PLAIN_NAME.fullmatch(name):
        raise ValueError(
            f"'{name}' can't be {what}: use letters, digits, '-', '_' and '.', at most 64, not starting "
            "with '.'"
        )
    return name


def project_path(root: Path, name: str) -> Path:
    """A KiCad project inside `root`: its .kicad_pro, its root .kicad_sch or its folder. ValueError for
    anything outside it or not a project."""
    path = (root / name).resolve()
    if not path.is_relative_to(root.resolve()):
        raise ValueError(f"'{name}' is outside {answers.GIVEN_FOLDER}; open_schematic lists the projects")
    if path.is_dir() or (path.is_file() and path.suffix in _PROJECT_ENDINGS):
        return path
    raise ValueError(f"no schematic project '{name}'; open_schematic with no name lists the projects")


def projects_answer(root: Path, limit: int = 60) -> str:
    """The KiCad projects under `root` (their .kicad_pro files), and how to start a new schematic."""
    found = [
        path.relative_to(root).as_posix()
        for path in sorted(root.rglob("*.kicad_pro"))
        if all(answers.is_listed(part) for part in path.relative_to(root).parts)
        and answers.SAVED_FOLDER not in path.relative_to(root).parts
    ]
    shown = "" if len(found) <= limit else f", the first {limit} shown"
    lines = [
        f"{len(found)} KiCad projects in {answers.GIVEN_FOLDER}{shown} (open_schematic project=<this name> "
        "opens one read only):",
        *found[:limit],
        "To draw a new schematic: open_schematic name=<a name for its files>.",
    ]
    return answers.fit("\n".join(lines))


def open_answer(info: pb.SessionInfo, what: str, sheets: Sequence[str], closed: str = "") -> str:
    """What open_schematic says: what was opened, its sheets, what works on it, and the design it closed."""
    lines = [f"{what}: revision {info.revision}; sheets: {', '.join(sheets) or '/'}"]
    if closed:
        lines.append(closed)
    if info.is_read_only:
        lines.append(READ_ONLY_WORDS)
        lines.append("Next: run_erc, schematic_sheet, render_sheet; save_schematic for a copy.")
    else:
        lines.append(
            "Next: read schematic_playbook (the order of work), then apply_schematic: sheets, parts, nets."
        )
    return answers.fit("\n".join(lines))


def _op_line(op: pb.OpResult) -> str:
    """One accepted op's line: the reference it gave, its notes, the nets it left with one pin."""
    parts = [f"{op.reference} ({op.op_id})" if op.reference else op.op_id]
    parts.extend(op.notes)
    if op.nets_left_short:
        parts.append(f"nets left with one pin: {', '.join(op.nets_left_short)}")
    return "; ".join(parts)


def apply_answer(result: pb.ApplyResult, intent: str) -> str:
    """An accepted transaction: its revision and that the proof passed, the references given, each op's notes,
    the PWR_FLAGs the drawing added and why, the nets left with one pin."""
    added = [f"{op.reference} ({op.op_id})" for op in result.results if op.reference]
    lines = [
        f"revision {result.new_revision}: {len(result.results)} ops applied ({intent}); the proof passed: "
        "KiCad's netlist of the drawing equals the design"
    ]
    if added:
        lines.append(f"parts added: {', '.join(added[:MAX_OPS_SHOWN])}" + _more(len(added)))
    noted = [op for op in result.results if op.notes or op.nets_left_short]
    lines.extend(f"- {_op_line(op)}" for op in noted[:MAX_OPS_SHOWN])
    if len(noted) > MAX_OPS_SHOWN:
        lines.append(f"... {len(noted) - MAX_OPS_SHOWN} more ops with notes")
    for flag in result.pwr_flags:
        lines.append(
            f"PWR_FLAG {flag.reference} added on {flag.net} at {flag.pin.refdes}.{flag.pin.pin}: {flag.why}"
        )
    lines.append("Next: more ops, or run_erc once the design is whole; render_sheet to look at a sheet.")
    return answers.fit("\n".join(lines))


def _more(count: int) -> str:
    return f" and {count - MAX_OPS_SHOWN} more" if count > MAX_OPS_SHOWN else ""


def refusal(result: pb.ApplyResult) -> tuple[str, str]:
    """A refused transaction (nothing changed): its code, then the reason, each refused op with its code and
    hint, and, when the drawing's proof refused it, the proof's findings (nets and pins)."""
    code, text = answers.refusal(result, max_ops=MAX_OPS_SHOWN)
    proof = [f for f in result.new_findings if f.checker == "netlist_proof"]
    if not proof:
        return code, text
    lines = [text, f"the proof found {len(proof)} differences between the drawing and the design:"]
    lines.extend(f"* {finding.type}: {finding.message}" for finding in proof[:MAX_OPS_SHOWN])
    if len(proof) > MAX_OPS_SHOWN:
        lines.append(f"... {len(proof) - MAX_OPS_SHOWN} more")
    lines.append(
        "this is the engine's drawing failing, not your design: tell the user, with the op list, and don't "
        "work around it"
    )
    return code, answers.fit("\n".join(lines))


def layout_answer(result: pb.ApplyResult) -> str:
    """A re-layout (M8b2-T8): its revision and that the proof passed, the engine's note (which sheets were
    laid out anew and that every part on them may have moved), each page that grew or shrank."""
    notes = [note for op in result.results for note in op.notes]
    lines = [
        f"revision {result.new_revision}: {'; '.join(notes) or 'laid out anew'}; the proof passed: KiCad's "
        "netlist of the drawing equals the design"
    ]
    lines.extend(f"- {f.message}" for f in result.new_findings if f.checker == "schematic_layout")
    lines.append(
        "Next: render_sheet to look at the sheets again (every part may stand elsewhere); "
        "undo_schematic to the revision before brings the old drawing back."
    )
    return answers.fit("\n".join(lines))


def undo_answer(result: pb.ApplyResult, to_revision: int) -> str:
    return answers.fit(
        f"revision {result.new_revision}: the design and drawing of revision {to_revision} again (the engine "
        "replayed its record up to it and proved the drawing)"
    )


def _item(item: pb.SchItem) -> str:
    """An ERC finding's item in a few words."""
    match item.kind:
        case "pin":
            return f"{item.ref}.{item.pin}"
        case "symbol":
            return item.ref
        case "field":
            return f"{item.ref} field {item.text}"
        case "label":
            return f"label {item.text}"
        case "sheet_pin":
            return f"sheet pin {item.text} of {item.sheet_name}"
        case "sheet":
            return f"sheet {item.sheet_name}"
        case _:
            return item.description or f"an item at {_place(item.location)} mm"


def _finding_line(finding: pb.Finding) -> str:
    level = "error" if finding.severity == pb.Finding.SEVERITY_ERROR else "warning"
    items = ", ".join(_item(item) for item in finding.sch_items[:6])
    if len(finding.sch_items) > 6:
        items += f" and {len(finding.sch_items) - 6} more"
    where = f"{finding.sheet_path or '/'} at {_place(finding.location)} mm"
    named = f" [{items}]" if items else ""
    return f"* {finding.type} ({level}) on {where}{named}: {finding.message}"


def _place(at: pb.Vec2) -> str:
    return f"({answers.mm(at.x_nm)}, {answers.mm(at.y_nm)})"


def erc_answer(report: pb.CheckReport, max_findings: int) -> str:
    """KiCad's ERC: errors and warnings apart, the count of each type, the checks the engine could not run
    with why (never left out), the checks the project turns off and the findings it excludes, then the first
    findings, errors first, by type."""
    lines = [f"ERC: {report.errors} errors, {report.warnings} warnings"]
    for count in sorted(report.counts, key=lambda c: (-c.errors, -c.warnings, c.type)):
        both = [f"{count.errors} errors"] if count.errors else []
        both += [f"{count.warnings} warnings"] if count.warnings else []
        lines.append(f"- {count.type}: {', '.join(both)}")
    for skipped in report.types_not_checked:
        why = _BACKLOG_ROW.sub("", skipped.why) or "the engine cannot run it yet"
        lines.append(f"NOT checked: {skipped.type}: {why}")
    if report.board_disabled_rules:
        lines.append(f"turned off by the project: {', '.join(report.board_disabled_rules)}")
    excluded = [f"{c.type} {c.errors + c.warnings}" for c in report.excluded_counts]
    if excluded:
        lines.append(
            f"excluded by the project (the designer's choice, not counted above): {', '.join(excluded)}"
        )
    shown = sorted(
        report.findings, key=lambda f: (f.severity != pb.Finding.SEVERITY_ERROR, f.type, f.sheet_path)
    )[: max(0, max_findings)]
    lines.extend(_finding_line(finding) for finding in shown)
    total = len(report.findings)
    if total > len(shown):
        lines.append(f"... {total - len(shown)} more findings (max_findings)")
    return answers.fit("\n".join(lines))


# The newest schematic file version each KiCad release reads, oldest first (KiCad's own list of downgrade
# targets, include/downgrade_target.h: m_schVersion), as the engine's Export names them (M8b3-T6).
SCH_KICAD_RELEASES = ((20250114, "9.0"), (20260306, "10.0"))
# The release a new schematic is saved for: it has no file of the user's to go by, and KiCad 10.0 is the
# newest release (B511).
NEW_SCHEMATIC_TARGET = "10.0"


def sheet_file_version(text: bytes) -> int | None:
    """The `(version N)` near the top of a .kicad_sch file; None if it isn't there."""
    match = re.search(rb"\(version\s+(\d{8})\)", text[:500])
    return int(match.group(1)) if match else None


def root_sheet(path: Path) -> Path | None:
    """The root .kicad_sch of a project named as project_path gives it (its .kicad_pro, root sheet or folder);
    None when there is no one root sheet to read."""
    if path.is_dir():
        projects = sorted(path.glob("*.kicad_pro"))
        path = projects[0] if len(projects) == 1 else path
    root = path.with_suffix(".kicad_sch") if path.suffix in _PROJECT_ENDINGS else path
    return root if root.is_file() else None


def project_file_version(path: Path | None) -> int | None:
    """The file version of an opened project's root sheet: the KiCad the user's files are for."""
    root = root_sheet(path) if path is not None else None
    if root is None:
        return None
    try:
        with root.open("rb") as file:
            return sheet_file_version(file.read(500))
    except OSError:
        return None


def kicad_target_for(version: int | None, is_new: bool) -> str:
    """The KiCad release save_schematic saves for (M8b3-T6): for an opened project, the oldest release that
    reads its root sheet, so a KiCad 9 project goes back as KiCad 9 files and a KiCad 10 one is not cut down
    to 9; for a new schematic, the newest release; "" for files newer than every release (a nightly's) or of
    an unknown version: then the newest format only."""
    if is_new:
        return NEW_SCHEMATIC_TARGET
    if version is None:
        return ""
    return next((name for newest, name in SCH_KICAD_RELEASES if version <= newest), "")


def kicad_that_opens(version: int | None) -> str:
    """Which KiCad opens schematic files of this version, in one sentence."""
    if version is None:
        return "KiCad, if it knows the files' format (their version could not be read)"
    refused = " and ".join(name for newest, name in SCH_KICAD_RELEASES if version > newest)
    first = next((name for newest, name in SCH_KICAD_RELEASES if version <= newest), None)
    if first is not None:
        return f"KiCad {first} or newer" + (f"; KiCad {refused} refuses them" if refused else "")
    return (
        f"a KiCad nightly (10.99) whose file format is dated {version} or later; KiCad {refused} refuse them "
        "(the format is newer than they know)"
    )


def for_users_kicad(
    version: int | None, is_new: bool, asked: str, downgrade: pb.KicadDowngrade, accepted: bool = False
) -> str:
    """The line that says which KiCad the saved files are for (M8b3-T6), in save_board's words: saved for the
    release asked (`asked`) by KiCad's own downgrade, or why they are in the newest format only. Nothing is
    forced: files KiCad would cut down stay in the newest format, and this names the losses and how the user
    can have the copy anyway; `accepted`: the user said yes to them."""
    given = (
        "a new schematic has no file of the user's to go by, and it is the newest KiCad release"
        if is_new
        else f"the oldest KiCad release that reads the user's files (version {version})"
    )
    if not asked:
        why = "newer than every KiCad release" if version else "of a version that could not be read"
        return f"Kept in the newest format only: the user's schematic files are {why}."
    target = downgrade.target or f"KiCad {asked}"
    if downgrade.outcome == pb.KicadDowngrade.OUTCOME_UNSPECIFIED:
        return f"Kept in the newest format only: the engine did not answer for {target} (an older engine?)."
    lost = answers.downgrade_changes(downgrade.changes)
    if downgrade.outcome == pb.KicadDowngrade.OUTCOME_WRITTEN:
        saved = f"Saved for {target} by KiCad's own downgrade (file {downgrade.file_version}): {given}"
        if accepted and lost:
            return f"{saved}. With the losses the user accepted: {lost}."
        return f"{saved}. Nothing was approximated or left out."
    reason = downgrade.reason or "the engine gave no reason"
    cut = f": {lost}" if lost else ""
    newest = (
        f"{target} can't hold this schematic as it is{cut}. So it is saved in the newest format only, which "
        "needs a KiCad nightly (Opens in, below); nothing was forced."
    )
    if downgrade.outcome == pb.KicadDowngrade.OUTCOME_REFUSED_LOSS:
        return (
            f"{newest} The user can still have a copy for {target} with exactly these losses: tell them what "
            "would be lost, and only if they say yes, call save_schematic again (a new folder) with "
            f"accept_loss true. KiCad's words: {reason}"
        )
    return f"{newest} No copy for {target} is possible. KiCad's words: {reason}"


def save_answer(
    folder: str,
    files: Sequence[tuple[str, int]],
    notes: Sequence[str],
    opened: bool,
    for_kicad: str = "",
    opens_in: str = "",
) -> str:
    """Where the copy went, each file with its size, which KiCad it is for (`for_kicad`) and opens it
    (`opens_in`), and what it is not: the view settings, and for an opened project, the original files."""
    lines = [f"saved into {folder}/ (a new folder; nothing was written over):"]
    lines.extend(f"- {name} ({answers.size_text(size)})" for name, size in files)
    if for_kicad:
        lines.append(for_kicad)
    if opens_in:
        lines.append(f"Opens in: {opens_in}.")
    lines.append(PRL_NOT_COPIED)
    if opened:
        lines.append(OPENED_COPY)
    lines.extend(f"note: {_BACKLOG_ROW.sub('', note)}" for note in notes if ".kicad_prl" not in note)
    return answers.fit("\n".join(lines))
