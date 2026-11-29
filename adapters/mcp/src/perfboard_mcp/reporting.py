"""`bug_report`'s zip (L1-T7): one file on the user's disk, `<board root>/perfboard-out/report-<n>.zip`, with
what a developer needs to see a problem again: the session's journal, the board as the session opened it with
its project and rules file, and the versions. **Nothing here opens a connection and nothing is sent: the user
decides whether to share the file.**

What goes in, and why each is needed (every file is listed in the answer, with its size):
- `journal.jsonl`: every change of the session, what `perfboard-engine replay` reads;
- `board/board.kicad_pcb`, `.kicad_pro`, `.kicad_dru`: the board as it was opened, with its project and its
  custom rules, which the router and the checks read, so a replay gets the same board. The files are renamed
  `board.*` in the zip, but the project file and the board still hold the project's name (KiCad writes it
  inside them): the answer says so. Left out: the footprint library table and the libraries, KiCad's view
  settings (`.kicad_prl`), anything outside the board folder, other boards, the chat;
- `versions.txt`, `README.txt`: our own words, written without this user's name, home folder or computer's
  name (`privacy.scrub`).
With `include_board` False the board files stay out: a small file of the journal and the versions, which
cannot be replayed.

The user's own files (the board, its project, its rules file) are copied as they are: a replay needs them
exactly. They may hold the user's name or home folder (a 3D model's path, say) and they hold the project's
name. They are never changed; `privacy.find` counts such names and the answer says which file holds them
(never the names), so the user can choose the report without the board.

"As opened" holds only while the files did not change: a file that changed on disk after the open is packed
as it is now and said so; one that was not there at the open is left out (the engine never read it) and said
so; one that is gone is said so.

The zip is made the way `saving.py` makes a save: only inside the board root, a name nobody has, create only,
and what a failed write made is removed. It is deterministic (a fixed order, one fixed file time, fixed
permissions, only relative names under one folder `report-<n>/`), and at most `REPORT_LIMIT_BYTES`.
"""

from __future__ import annotations

import contextlib
import errno
import importlib.metadata
import json
import platform
import re
import stat
import zipfile
from dataclasses import dataclass
from pathlib import Path
from typing import BinaryIO

from perfboard.engine.v2 import perfboard_engine_pb2 as pb

from perfboard_mcp import answers, privacy, publicname, saving

# The zip may be this big (GitHub takes an attachment of about 25 MB; BACKLOG B675 checks the figure when the
# public repo exists). A big board packs to a tenth of its size: the 81 MB Jetson board fits.
REPORT_LIMIT_BYTES = 25_000_000
# A project name shorter than this is not looked for in the files: it would match ordinary text.
_MIN_PROJECT_NAME = 3
# A file of the user's bigger than this is not read into memory.
MAX_FILE_BYTES = 300_000_000
# Where the user takes a report to: the public repo's issue page, the one the README names (B676 (a); a test
# keeps the two the same).
ISSUES_PLACE = "an issue on perfboard's GitHub page (https://github.com/snehdeep-ss/perfboard/issues)"

# The board's files in the zip: what the engine reads beside the board (`BoardLoader`: the project named like
# the board, and, for KiCad's DRC, the rules file), and what each is for.
BOARD_NAME = "board"
_BOARD_FILES = (
    (".kicad_pcb", "your board as it was when this session opened it, before any change: your design"),
    (".kicad_pro", "its project (net classes and rule settings): the router and the checks read it"),
    (".kicad_dru", "its custom design rules"),
)
# What each says of itself when it changed on disk after the session opened the board: it is "as it is now".
_AS_NOW = {
    ".kicad_pcb": "your board as it is now (it changed on disk after this session opened it, so it may "
    "not be the board the session worked on): your design",
    ".kicad_pro": "its project as it is now (it changed on disk after this session opened the board)",
    ".kicad_dru": "its custom design rules as they are now (they changed on disk after this session opened "
    "the board)",
}
_CHUNK = 1 << 20
# Every file in the zip has this time (the zip's earliest) and these permissions, so the file says nothing of
# when it was made and the same inputs give the same bytes.
_FILE_TIME = (1980, 1, 1, 0, 0, 0)
_FILE_MODE = stat.S_IFREG | 0o644  # a plain file (never a link), readable by all
_UNIX = 3
_HINT = (
    "no zip was made and nothing was changed; tell the user the reason and make the report again once it is "
    "mended"
)
_TOO_BIG_HINT = (
    "tell the user; a report with include_board false (the journal and the versions only) is small, but "
    "the authors can't replay it"
)
_NUMBERED = re.compile(r"report-(\d+)\.zip")


class _TooBigError(Exception):
    """The zip passed the limit while it was being packed."""


class ReportError(Exception):
    """A report that was not made, and nothing left behind: the reason and what to do, in words for the AI."""

    def __init__(self, message: str, hint: str = _HINT) -> None:
        super().__init__(message)
        self.hint = hint

    @classmethod
    def from_os(cls, what: str, error: OSError) -> ReportError:
        reason = error.strerror or str(error)
        extra = " (the project folder is read-only?)" if error.errno in (errno.EACCES, errno.EROFS) else ""
        return cls(f"{what}: {reason}{extra}")


@dataclass(frozen=True)
class RunFacts:
    """How the adapter was started, for `versions.txt` (never a path or an address)."""

    tools: str  # "full" or "full-no-playbook"
    has_freerouting: bool
    uses_named_engine: bool  # started with `--engine`: a running engine, not the adapter's own


Signatures = dict[str, tuple[int, int]]  # a file's ending -> (size, modified time in ns)


@dataclass(frozen=True)
class Inputs:
    """What one report is made from."""

    root: Path  # the board root
    board: str  # the board as open_board took it, relative to the root
    journal: bytes  # the engine's journal of the session
    include_board: bool
    engine_version: str  # the engine's own words: "engine <commit>, KiCad <commit>"
    file_version: int | None  # the version of the user's board file, read at open
    facts: pb.OpenFacts | None
    run: RunFacts
    opened: Signatures  # the board's files as they were at open (`signatures`)


@dataclass(frozen=True)
class Report:
    """A finished report: the zip (relative to the board root), its size, each file in it, and what the user
    must be told."""

    zip: str
    zip_bytes: int
    files: tuple[answers.ReportedFile, ...]
    notes: tuple[str, ...]


@dataclass(frozen=True)
class _Entry:
    name: str  # inside the folder `report-<n>/`
    what: str
    data: bytes


def signatures(board: Path) -> Signatures:
    """The board's files (`_BOARD_FILES`) that are beside `board` now, each as (size, modified time)."""
    found: Signatures = {}
    for suffix, _ in _BOARD_FILES:
        signature = _signature(board.with_suffix(suffix))
        if signature is not None:
            found[suffix] = signature
    return found


def make(inputs: Inputs) -> Report:
    """The zip, made now; a ReportError if it can't be, with nothing left behind."""
    root = inputs.root.resolve()
    notes: list[str] = []
    entries: list[_Entry] = []
    if inputs.include_board:
        entries.extend(_board_entries(root, inputs.board, inputs.opened, notes))
    journal, named = saving.journal_for_copy(inputs.journal, f"{BOARD_NAME}/{BOARD_NAME}.kicad_pcb")
    if not named:
        notes.append(
            "the journal's first line still names the board by its full path (not in the form expected)"
        )
    count = _entry_count(journal)
    entries.insert(0, _Entry("journal.jsonl", _journal_what(count), journal + b"\n"))
    notes.extend(_private_names(entries))
    notes.extend(_project_name_notes(entries, Path(inputs.board).stem))
    versions = _Entry(
        "versions.txt", "the versions that ran, and how the server was started", _versions(inputs, count)
    )
    entries.insert(0, versions)
    # The README is made before the zip file is: an error or Ctrl-C from here on can't leave an empty file.
    entries.insert(
        0, _Entry("README.txt", "what this zip is and how to read it", _readme(inputs, entries, notes))
    )
    out = _out_folder(root)
    number, path, stream = _create(out)
    top = f"report-{number}"
    _pack(path, stream, top, entries)
    files = tuple(
        answers.ReportedFile(f"{top}/{entry.name}", entry.what, len(entry.data)) for entry in entries
    )
    return Report(f"{saving.OUT_FOLDER}/{path.name}", path.stat().st_size, files, tuple(notes))


def _out_folder(root: Path) -> Path:
    """`<root>/perfboard-out/`, made if needed; refused as `save_board` refuses (a link out of the root, a
    folder that can't be made)."""
    try:
        return saving.out_folder(root)
    except saving.SaveError as error:
        raise ReportError(str(error)) from error


def _board_file(root: Path, board: str) -> Path:
    """The board file the session opened, as it is on disk now; a ReportError if it is gone, or is now a link
    that leads out of the board folder."""
    path = (root / board).resolve()
    if not path.is_relative_to(root):
        raise ReportError(
            "the board file is now a link that leads outside the folder you gave perfboard, so it is not "
            "packed"
        )
    if not path.is_file():
        raise ReportError("the board file is not there any more, so it can't be packed")
    return path


def _board_entries(root: Path, board: str, opened: Signatures, notes: list[str]) -> list[_Entry]:
    """The board and the files beside it that the engine read, as `board/board.*`, copied as they are, if they
    are as the session opened them. A file that changed since is packed as it is now and said so; one that was
    not there at the open (the engine never read it) is left out and said so; one that is gone is said so; one
    that is a link out of the board folder is not read."""
    original = _board_file(root, board)
    entries = []
    for suffix, what in _BOARD_FILES:
        path = original.with_suffix(suffix)
        name = f"{BOARD_NAME}{suffix}"
        was_there = suffix in opened
        if not path.is_file():
            if was_there:
                notes.append(
                    f"{name}: your file of that kind was there when this session opened the board and is "
                    "gone now, so it is not in the zip; a replay may not match"
                )
            continue
        if suffix != ".kicad_pcb" and not was_there:
            notes.append(
                f"{name}: your file of that kind appeared after this session opened the board, so the engine "
                "never read it; it is not in the zip"
            )
            continue
        if not path.resolve().is_relative_to(root):
            notes.append(
                f"{name}: your file of that kind is a link that leads outside the folder you gave "
                "perfboard, so it is not in the zip"
            )
            continue
        data = _read(path)
        if was_there and opened[suffix] != _signature(path):
            notes.append(
                f"{name}: your file of that kind was changed on disk after this session opened it; the zip "
                "holds it as it is now, so a replay may not match"
            )
            what = _AS_NOW[suffix]
        entries.append(_Entry(f"{BOARD_NAME}/{name}", what, data))
    return entries


def _signature(path: Path) -> tuple[int, int] | None:
    """A file's (size, modified time in ns), or None if it can't be looked at."""
    try:
        status = path.stat()
    except OSError:
        return None
    return status.st_size, status.st_mtime_ns


def _read(path: Path) -> bytes:
    try:
        size = path.stat().st_size
        if size > MAX_FILE_BYTES:
            raise ReportError(
                f"{path.name} is {answers.size_text(size)}, too big to pack (the limit is "
                f"{answers.size_text(MAX_FILE_BYTES)})",
                _TOO_BIG_HINT,
            )
        return path.read_bytes()
    except OSError as error:
        raise ReportError.from_os(f"can't read {path.name}", error) from error


def _private_names(entries: list[_Entry]) -> list[str]:
    """One note for each file that names a home folder, this computer or this user: which file and what it
    names, never the names."""
    notes = []
    for entry in entries:
        for kind, count in privacy.find(entry.data).items():
            times = "once" if count == 1 else f"{count} times"
            notes.append(
                f"{entry.name} names {kind} ({times}); the file is copied as it is, so it is in the zip"
            )
    return notes


def _entry_count(journal: bytes) -> int | None:
    """How many entries the journal holds (a move, a route, a refill and an undo are one each), or None if
    it is not in the form expected."""
    try:
        entries = json.loads(journal)["journal"]["entries"]
    except (ValueError, TypeError, KeyError):
        return None
    return len(entries) if isinstance(entries, list) else None


def _project_name_notes(entries: list[_Entry], project: str) -> list[str]:
    """One note for each file that holds the project's name (KiCad writes it inside the project file, and the
    board names its schematic): the files are renamed `board.*`, but the name is still in them. Never the
    name itself."""
    if len(project) < _MIN_PROJECT_NAME:
        return []
    notes = []
    for entry in entries:
        count = entry.data.count(project.encode())
        if count:
            times = "once" if count == 1 else f"{count} times"
            notes.append(
                f"{entry.name} holds your project's name ({times}): KiCad writes it inside the files, so it "
                f"is in the zip although the files are renamed {BOARD_NAME}.*"
            )
    return notes


def _journal_what(count: int | None) -> str:
    if count == 0:
        return "the session so far: no change was made yet, so it holds only the start"
    if count is None:
        return "every entry of this session (moves, routes, refills and undos) and the reason given for each"
    entries = "1 entry" if count == 1 else f"{count} entries"
    return (
        f"every entry of this session ({entries}: moves, routes, refills and undos) and the reason given "
        "for each"
    )


def _package_version(name: str) -> str:
    try:
        return importlib.metadata.version(name)
    except importlib.metadata.PackageNotFoundError:
        return "unknown"


def _session_line(count: int | None) -> str:
    if count is None:
        return "session: the journal's entries could not be counted"
    entries = "1 journal entry" if count == 1 else f"{count} journal entries"
    return f"session: {entries} (moves, routes, refills, undos) since the board was opened"


def _versions(inputs: Inputs, count: int | None) -> bytes:
    """`versions.txt`: plain `name: value` lines. No path, address or name of this machine (scrubbed too)."""
    given = inputs.file_version
    newest = answers.NEWEST_FILE_VERSION
    written = ", ".join(
        f"{release} (up to file version {version})" for version, release in answers.KICAD_RELEASES
    )
    facts = inputs.facts
    if facts is None:
        read = "the engine did not say (an older engine)"
    else:
        project = "read" if facts.project_file else "not read (none beside the board, or it did not load)"
        if not facts.rules_file:
            rules = "none"
        else:
            rules = "read" if facts.is_rules_file_read else "found, but KiCad's checks could not read it"
        read = f"project file {project}; custom rules file {rules}"
    lines = [
        "perfboard bug report: the versions that ran",
        f"engine version: {inputs.engine_version or 'not said'}",
        f"adapter: perfboard-mcp {_package_version('perfboard-mcp')}; mcp {_package_version('mcp')}",
        f"python: {platform.python_version()} on {platform.system()} {platform.machine()}",
        f"the user's board file: version {given if given is not None else 'unknown'}"
        + (f" ({answers.kicad_that_opens(given)})" if given is not None else ""),
        f"board files it reads: up to version {newest}",
        f"it writes: version {newest} (the newest), and for KiCad {written}",
        f"tools: {inputs.run.tools}; save_board and bug_report offered",
        "routers: "
        + (
            f"{publicname.PUBLIC_NAME} and Freerouting"
            if inputs.run.has_freerouting
            else f"{publicname.PUBLIC_NAME} only"
        ),
        "engine process: "
        + (
            "a running engine named with --engine"
            if inputs.run.uses_named_engine
            else "started by the adapter"
        ),
        _session_line(count),
        f"the engine read: {read}",
        f"board in this zip: {'yes' if inputs.include_board else 'no (made with include_board false)'}",
    ]
    return (privacy.scrub("\n".join(lines)) + "\n").encode()


def _readme(inputs: Inputs, entries: list[_Entry], notes: list[str]) -> bytes:
    """`README.txt`: what this is, in plain words, for the user and for whoever gets the zip."""
    listing = "\n".join(
        f"- {entry.name} ({answers.size_text(len(entry.data))}): {entry.what}" for entry in entries
    )
    if inputs.include_board:
        board = (
            "The board is in it, so it holds your design. If you attach this zip to a public issue, "
            "everyone can read your design."
        )
        replay = (
            "To see the problem again, replay the journal on the board:\n"
            f"  perfboard-engine replay {BOARD_NAME}/{BOARD_NAME}.kicad_pcb journal.jsonl\n"
            'It should print "fingerprint_match":true.'
        )
    else:
        board = (
            "No board file is in it: it was made with include_board false. It holds the journal (which "
            "parts were changed, where they went and the reason given) and the versions only."
        )
        replay = (
            "Without the board, the journal can't be replayed. Ask the user for the board if you need it."
        )
    names = (
        f"The files are renamed {BOARD_NAME}.*, but the project file and the board still hold your project's "
        "name (KiCad writes it inside them)."
        if inputs.include_board
        else "Your board's file name is not in the files perfboard wrote."
    )
    kept_out = (
        "Not in it: the chat with Claude, your other boards and files, your footprint libraries and 3D "
        "models, KiCad's view settings, environment variables. perfboard wrote README.txt and versions.txt "
        f"with no user name, home folder or computer name. {names} perfboard looked in the files for home "
        "folders and for this computer's and this user's names; inside a container it may not know your real "
        "login name, so there only home-folder paths are found. A step that was refused or failed changed "
        "nothing, so it is not in the journal."
    )
    lines = [
        "This is a bug report from perfboard.",
        "perfboard made it on your computer, when you asked, in the perfboard-out/ folder of your project.",
        "It was not sent anywhere. perfboard never sends anything. You choose whether to share it.",
        "",
        "What is in it:",
        listing,
        "",
        board,
        "",
        kept_out,
    ]
    if notes:
        lines += ["", "Notes:", *(f"- {note}" for note in notes)]
    lines += ["", "For the perfboard authors:", replay]
    return (privacy.scrub("\n".join(lines)) + "\n").encode()


def _highest(out: Path) -> int:
    """The highest n of the files `report-<n>.zip` in `out` (0 if none)."""
    try:
        return max(
            (int(m.group(1)) for entry in out.iterdir() if (m := _NUMBERED.fullmatch(entry.name))), default=0
        )
    except OSError as error:
        raise ReportError.from_os(f"can't read {saving.OUT_FOLDER}/", error) from error


def _create(out: Path) -> tuple[int, Path, BinaryIO]:
    """A new file `report-<n>.zip`, open for writing: n one past the highest there, so the newest has the
    highest number. "Create only": a name something else took meanwhile is skipped, never written over."""
    number = _highest(out) + 1
    while True:
        path = out / f"report-{number}.zip"
        try:
            return number, path, path.open("xb")
        except FileExistsError:
            number += 1
        except OSError as error:
            raise ReportError.from_os(f"can't make {saving.OUT_FOLDER}/{path.name}", error) from error


def _pack(path: Path, stream: BinaryIO, top: str, entries: list[_Entry]) -> None:
    """`entries` into the zip in `stream` (the file `path`, made new by `_create`), each as `top/name`, in the
    order given. A failure, or a zip over the limit, removes the file; the limit is checked while packing, so
    a huge board is not compressed to the end."""
    try:
        try:
            with stream, zipfile.ZipFile(stream, "w", zipfile.ZIP_DEFLATED) as archive:
                for entry in entries:
                    _add(archive, stream, f"{top}/{entry.name}", entry.data)
            size = path.stat().st_size
            if size > REPORT_LIMIT_BYTES:
                raise _TooBigError
        except OSError as error:
            raise ReportError.from_os(f"can't write {saving.OUT_FOLDER}/{path.name}", error) from error
        except _TooBigError:
            raise _too_big(entries) from None
    except BaseException:  # also Ctrl-C: the file is ours (made by _create), so it goes
        with contextlib.suppress(OSError):
            path.unlink()
        raise


def _add(archive: zipfile.ZipFile, stream: BinaryIO, name: str, data: bytes) -> None:
    """One file in the zip, with the fixed time and permissions; past the limit the work stops."""
    info = zipfile.ZipInfo(name, _FILE_TIME)
    info.compress_type = zipfile.ZIP_DEFLATED
    info.create_system = _UNIX
    info.external_attr = _FILE_MODE << 16
    with archive.open(info, "w") as member:
        for start in range(0, len(data), _CHUNK):
            member.write(data[start : start + _CHUNK])
            if stream.tell() > REPORT_LIMIT_BYTES:
                raise _TooBigError


def _too_big(entries: list[_Entry]) -> ReportError:
    biggest = max(entries, key=lambda entry: len(entry.data))
    of = f" (the biggest file is {biggest.name}, {answers.size_text(len(biggest.data))} before packing)"
    return ReportError(
        f"the zip would be bigger than {answers.size_text(REPORT_LIMIT_BYTES)}, more than an issue takes{of}",
        _TOO_BIG_HINT,
    )
