"""save_board's files (L1-T2): the engine's exported board written as a new KiCad project in a folder of its
own under `<board-root>/perfboard-out/`, with the session's journal and the project's footprint library table.
The caller picks which export: the files for the user's own KiCad release when the engine wrote them (L1-T3:
the board, its project and rules file), else the newest-format ones. Only one board file goes into a folder,
so nobody opens the wrong one; the journal rebuilds the newest-format board exactly in either case.

Never over a file: each save gets a new folder (`<board>-1`, `<board>-2`, ...), made by one `mkdir`, which
fails if anything already has that name, and each file in it is made "create only". The user's own files are
only read (the project, its rules file and its library table). Nothing is written outside the board root: a
`perfboard-out` that leads elsewhere (a link) is refused, and so is an exported file name that is not a plain
name starting with the board's. A save that fails removes what it wrote, so a save folder is whole or not
there; an empty `perfboard-out/` made by a first save that failed may stay.
"""

from __future__ import annotations

import contextlib
import errno
import json
import os
import re
from collections.abc import Mapping
from dataclasses import dataclass
from pathlib import Path

from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from perfboard_mcp import answers, libtable

OUT_FOLDER = answers.SAVED_FOLDER
# KiCad's project footprint library table: its project libraries are named relative to the project's folder.
LIBRARY_TABLE = "fp-lib-table"
# What each of the export's files is, by its ending (src/perfboard/kicad/BoardWriter.cpp).
_WHAT = {
    ".kicad_pcb": "the board as it is now",
    ".kicad_pro": "its project (net classes, rule settings): the rules this session checked against, {rules}",
    ".kicad_prl": "KiCad's view settings for it",
    ".kicad_dru": "its custom design rules",
}
# KiCad's project and settings files name themselves inside ("meta": {"filename": ...}).
_NAMES_ITSELF = (".kicad_pro", ".kicad_prl")
# Failures only the user can mend by letting perfboard write the folder.
_NOT_WRITABLE = (errno.EACCES, errno.EROFS, errno.EPERM)
_READ_ONLY_HINT = (
    f"the board in this session is unchanged; tell the user {answers.GIVEN_FOLDER} can't be written (a "
    "read-only folder or mount?) and save again once it can"
)
# Said of a saved journal whose header still names the board by its full path.
_FULL_PATH_KEPT = " (its first line still names the board by its full path: not in the form expected)"
_OTHER_HINT = (
    "the board in this session is unchanged; tell the user the reason and save again once it is mended"
)


class SaveError(Exception):
    """A save that left nothing behind: the reason and what to do, in words for the AI."""

    def __init__(self, message: str, hint: str = _OTHER_HINT) -> None:
        super().__init__(message)
        self.hint = hint

    @classmethod
    def from_os(cls, what: str, error: OSError, more: str = "") -> SaveError:
        """`what` failed with `error`: its reason (then `more`), and the read-only hint when only write
        access would help."""
        hint = _READ_ONLY_HINT if error.errno in _NOT_WRITABLE else _OTHER_HINT
        return cls(f"{what}: {error.strerror or error}{more}", hint)


@dataclass(frozen=True)
class Saved:
    """A finished save: its folder (relative to the board root) and every file in it, in the order written."""

    folder: str
    files: tuple[answers.SavedFile, ...]


def save(
    root: Path,
    board: str,
    exported: Mapping[str, bytes],
    journal: bytes,
    facts: pb.OpenFacts | None = None,
) -> Saved:
    """The export of `board` (a name open_board took, inside `root`) and its `journal`, in a new folder.
    `facts`: what the engine said at open of the project and rules file it read (B484); None: the folder says,
    as before L1-T4."""
    root = root.resolve()
    original = (root / board).resolve()
    stem = original.stem
    _check_names(stem, exported)
    table = _read_library_table(original.parent)
    folder = _new_folder(out_folder(root), stem)
    journal, named = journal_for_copy(journal, original.relative_to(root).as_posix())
    rules = _rules_read(root, original, facts) if facts is not None else _rules_from(root, original)
    contents = _contents(stem, folder.name, exported, journal, rules)
    if not named:
        file, data = contents[-1]
        contents[-1] = (answers.SavedFile(file.name, file.what + _FULL_PATH_KEPT), data)
    if table is not None:
        contents.append(_library_table(table, root, original.parent, folder))
    _write_all(folder, contents)
    return Saved(folder.relative_to(root).as_posix(), tuple(file for file, _ in contents))


def _check_names(stem: str, exported: Mapping[str, bytes]) -> None:
    """Every exported file is the board's (`<stem>.kicad_pcb` among them) and a plain name: never a path,
    which could lead out of the save folder."""
    hint = (
        "the board in this session is unchanged; tell the user the engine sent a file perfboard won't write"
    )
    for name in exported:
        if Path(name).name != name or name in (".", "..") or not name.startswith(stem):
            raise SaveError(f"the engine's export holds a file name that is not the board's: {name!r}", hint)
    if f"{stem}.kicad_pcb" not in exported:
        given = ", ".join(sorted(exported)) or "no files"
        raise SaveError(
            f"the engine's export has no {stem}.kicad_pcb (it gave: {given})",
            "the board in this session is unchanged; try once more, and tell the user if it fails again",
        )


def _rules_from(root: Path, original: Path) -> str:
    """Whose rules the session used, as far as the adapter can tell (BACKLOG B481): the engine loads the
    project named like the board, else KiCad's defaults under the board's name, which still read a rules
    file named like the board (src/perfboard/kicad/BoardLoader.cpp). Whether the project loaded, only the
    engine knows (B484)."""
    project, rules = original.with_suffix(".kicad_pro"), original.with_suffix(".kicad_dru")
    rules_file = f"the rules in {rules.relative_to(root).as_posix()}" if rules.is_file() else ""
    if project.is_file():
        found = f"from the project beside the board, {project.relative_to(root).as_posix()}"
        return f"{found} and {rules_file}" if rules_file else found
    if rules_file:
        return f"KiCad's defaults plus {rules_file} (no {project.name} beside the board)"
    return f"KiCad's defaults, as no {project.name} is beside the board"


def _rules_read(root: Path, original: Path, facts: pb.OpenFacts) -> str:
    """Whose rules the session used, in the engine's words (B484): the project file it read beside the board,
    or KiCad's defaults; and the rules file, if KiCad's DRC read it."""
    beside = original.parent.relative_to(root).as_posix()

    def named(name: str) -> str:
        return f"{beside}/{name}" if beside != "." else name

    if facts.rules_file and facts.is_rules_file_read:
        rules_file = f"the rules in {named(facts.rules_file)}"
    elif facts.rules_file:
        rules_file = f"not the rules in {named(facts.rules_file)} (KiCad's DRC could not read them)"
    else:
        rules_file = ""
    if facts.project_file:
        found = f"from the project beside the board, {named(facts.project_file)}"
        return f"{found} and {rules_file}" if rules_file else found
    project = original.with_suffix(".kicad_pro").name
    defaults = f"KiCad's defaults (the engine read no {project} beside the board)"
    return f"{defaults}, and {rules_file}" if rules_file else defaults


def _read_library_table(project: Path) -> bytes | None:
    """The project's own footprint library table, if it has one."""
    path = project / LIBRARY_TABLE
    if not path.is_file():
        return None
    try:
        return path.read_bytes()
    except OSError as error:
        raise SaveError.from_os(f"can't read the project's {LIBRARY_TABLE}", error) from error


def _library_table(table: bytes, root: Path, project: Path, folder: Path) -> tuple[answers.SavedFile, bytes]:
    """The table for the copy: each project library pointed back to `project`, or, if the table can't be
    read, as it is, said plainly."""
    back = os.path.relpath(project, folder.resolve()).replace(os.sep, "/")
    pointed = libtable.point_back(table, back)
    if pointed is None:
        what = (
            "the project's footprint library table as it is: it could not be read, so its libraries could "
            "not be pointed back, and KiCad won't find the project's own libraries from this copy"
        )
        return answers.SavedFile(LIBRARY_TABLE, what), table
    where = f"{project.relative_to(root).as_posix()}/" if project != root else answers.GIVEN_FOLDER
    return answers.SavedFile(
        LIBRARY_TABLE, f"the project's footprint libraries, still read from {where}"
    ), pointed


def out_folder(root: Path) -> Path:
    """`<root>/perfboard-out/`, made if needed; refused if it can't be made or leads outside the root."""
    out = root / OUT_FOLDER
    try:
        out.mkdir(exist_ok=True)
    except OSError as error:
        raise SaveError.from_os(
            f"can't make {OUT_FOLDER}/ at the top of {answers.GIVEN_FOLDER}", error
        ) from error
    if not out.resolve().is_relative_to(root):
        raise SaveError(
            f"{OUT_FOLDER}/ in {answers.GIVEN_FOLDER} leads outside it (a link): nothing is written there"
        )
    return out


def _highest(out: Path, stem: str) -> int:
    """The highest n of the folders `<stem>-<n>` in `out` (0 if none)."""
    pattern = re.compile(re.escape(stem) + r"-(\d+)")
    try:
        return max(
            (int(m.group(1)) for entry in out.iterdir() if (m := pattern.fullmatch(entry.name))), default=0
        )
    except OSError as error:
        raise SaveError.from_os(f"can't read {OUT_FOLDER}/", error) from error


def _new_folder(out: Path, stem: str) -> Path:
    """A new folder `<stem>-<n>`: n one past the highest there, so the newest save has the highest number;
    a name something else took meanwhile is skipped, never reused."""
    number = _highest(out, stem) + 1
    while True:
        folder = out / f"{stem}-{number}"
        try:
            folder.mkdir()
            return folder
        except FileExistsError:
            number += 1
        except OSError as error:
            raise SaveError.from_os(f"can't make {OUT_FOLDER}/{folder.name}/", error) from error


def save_named(root: Path, name: str, files: Mapping[str, bytes]) -> tuple[str, list[tuple[str, int]]]:
    """save_schematic's files (M8b-T9): `files` (by their paths in the copy, '/' between folders) in a NEW
    folder `<root>/perfboard-out/<name>/`, made by one `mkdir`: a name that is taken is refused, never
    written into. Each file is made "create only"; a save that fails removes what it wrote. Returns the
    folder (relative to the root) and each file with its size, in the order written."""
    if Path(name).name != name or name in ("", ".", "..") or name.startswith("."):
        raise SaveError(
            f"{name!r} is not a plain folder name", "give a new folder's name: letters, digits, '-', '_', '.'"
        )
    for path in files:
        parts = path.split("/")
        if path.startswith("/") or any(part in ("", ".", "..") for part in parts):
            raise SaveError(
                f"the engine's export holds a file name that is not a plain path: {path!r}",
                "the schematic in this session is unchanged; tell the user the engine sent a file perfboard "
                "won't write",
            )
    root = root.resolve()
    folder = out_folder(root) / name
    try:
        folder.mkdir()
    except FileExistsError as error:
        raise SaveError(
            f"{OUT_FOLDER}/{name} is there already",
            "nothing is ever written into an existing folder: ask the user for a new folder name",
        ) from error
    except OSError as error:
        raise SaveError.from_os(f"can't make {OUT_FOLDER}/{name}/", error) from error
    contents = [(answers.SavedFile(path, ""), files[path]) for path in sorted(files)]
    made = [folder]
    try:
        subs = {parent for path in files for parent in Path(path).parents} - {Path(".")}
        for sub in sorted(subs, key=lambda sub: (len(sub.parts), sub)):
            (folder / sub).mkdir()
            made.append(folder / sub)
        _write_all(folder, contents)
    except (OSError, SaveError) as error:
        for empty in reversed(made):  # the files are gone already (_write_all), so these are empty
            with contextlib.suppress(OSError):
                empty.rmdir()
        if isinstance(error, SaveError):
            raise
        raise SaveError.from_os(f"can't make a folder in {OUT_FOLDER}/{name}/", error) from error
    return folder.relative_to(root).as_posix(), [(path, len(files[path])) for path in sorted(files)]


def journal_for_copy(journal: bytes, board: str) -> tuple[bytes, bool]:
    """The journal with its header's `board_path` set to `board` (the board's path in the board folder), so a
    saved journal names no folder of this machine (the engine writes the full path it opened); and whether
    that was done. `replay` opens the board named on its command line and checks the board's load
    fingerprint, never this path (src/perfboard/kernel/Session.cpp, `Session::Replay`). The line is parsed
    to find the field; only that field's value changes, every other byte stays as the engine wrote it. A
    journal not in the expected form is kept as it is (False)."""
    try:
        line = json.loads(journal)
        old = line["journal"]["header"]["board_path"]
    except (ValueError, TypeError, KeyError):
        return journal, False
    if not isinstance(old, str):
        return journal, False
    # The engine writes compact JSON with UTF-8 kept as it is (kernel/JsonReader.hpp, DumpLine), as these do.
    field = f'"board_path":{json.dumps(old, ensure_ascii=False)}'.encode()
    if journal.count(field) != 1:
        return journal, False
    renamed = journal.replace(field, f'"board_path":{json.dumps(board, ensure_ascii=False)}'.encode())
    line["journal"]["header"]["board_path"] = board
    if json.loads(renamed) != line:  # the change is that field alone
        return journal, False
    return renamed, True


def _contents(
    stem: str,
    new_stem: str,
    exported: Mapping[str, bytes],
    journal: bytes,
    rules: str,
) -> list[tuple[answers.SavedFile, bytes]]:
    """The export's files under the save's name (the board first), then the journal; `rules` says whose rules
    the project holds."""
    contents = []
    for name in sorted(exported, key=lambda name: (not name.endswith(".kicad_pcb"), name)):
        data = exported[name]
        suffix = name.removeprefix(stem)
        new_name = f"{new_stem}{suffix}"
        if suffix in _NAMES_ITSELF:
            data = data.replace(f'"filename": "{name}"'.encode(), f'"filename": "{new_name}"'.encode(), 1)
        opens_in = ""
        if suffix == ".kicad_pcb":
            opens_in = answers.kicad_that_opens(answers.board_file_version(data))
        what = _WHAT.get(suffix, "from the engine's export").format(rules=rules)
        contents.append((answers.SavedFile(new_name, what, opens_in), data))
    replay = "every change of this session; `perfboard-engine replay <the board> <this file>` rebuilds it"
    contents.append((answers.SavedFile(f"{new_stem}.journal.jsonl", replay), journal + b"\n"))
    return contents


def _write_new(path: Path, data: bytes) -> None:
    """`data` in a new file at `path` (create only: an existing one is an error, never written over)."""
    with path.open("xb") as stream:
        stream.write(data)


def _write_all(folder: Path, contents: list[tuple[answers.SavedFile, bytes]]) -> None:
    """Each file made new in the fresh `folder`; on a failure the files written and the folder are removed
    (a file that was there before is left alone)."""
    written: list[Path] = []
    for file, data in contents:
        path = folder / file.name
        try:
            _write_new(path, data)
        except OSError as error:
            if not isinstance(error, FileExistsError):
                written.append(path)  # it may have been made before the write failed
            not_removed = _remove(written, folder)
            left = f"; could not remove {', '.join(not_removed)}" if not_removed else ""
            raise SaveError.from_os(f"can't write {folder.name}/{file.name}", error, left) from error
        written.append(path)


def _remove(written: list[Path], folder: Path) -> list[str]:
    """The files written and then the folder (if it is empty now) removed; the names that couldn't be."""
    not_removed = []
    for path in written:
        try:
            path.unlink(missing_ok=True)
        except OSError:
            not_removed.append(path.name)
    with contextlib.suppress(OSError):
        folder.rmdir()
    return not_removed
