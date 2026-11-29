"""`perfboard demo` (B686): copies KiCad's multichannel demo board into your project folder, so the
10-minute demo (the public page `demo.md`) has a board to open.

    run.sh demo [--board-root <folder>]
    <image> demo                                      (the container's entry point; see packaging/README.md)

It makes one new folder, `perfboard-demo/`, in the project folder, and puts these in it, byte for byte as
KiCad ships them: the board (`multichannel_mixer.kicad_pcb`), its project (`.kicad_pro`), its footprint
library table (`fp-lib-table`) and its footprint library (`multichannel_mixer.pretty/`). Left out: the
schematics, their symbol library and `multichannel_mixer-unrouted.kicad_pcb`; nothing in perfboard reads
them, and the demo uses the routed board (it clears the board's own tracks, then routes again).

The rules it keeps:
- It never writes over anything. The folder is made by one `mkdir` that fails if anything is called that
  already (a folder, a file, a link, even a broken one), and each file is made "create only". If the name is
  taken it says so, in one line, and changes nothing.
- It writes only inside the project folder, only in that one new folder. It never writes under perfboard's
  own `third_party/` folder.
- A copy that fails, or is stopped with Ctrl-C, removes what it made. (A kill or a power loss can leave a half
  copy; the next run then says the folder exists, and its line says to remove it and run again.)
- It checks each file it wrote against the one it came from (sha256).
- It needs no network, no engine and no Claude, and it prints no path of this machine: only the folder as you
  typed it, or "the current folder".
"""

from __future__ import annotations

import argparse
import errno
import hashlib
import shutil
import sys
from collections.abc import Sequence
from dataclasses import dataclass, field
from pathlib import Path

from perfboard_mcp.doctor import inside_third_party
from perfboard_mcp.engine import repo_root

# KiCad's multichannel demo, at the pin. The image carries it at the same place under /opt/perfboard
# (packaging/make-image.sh stages exactly these files), so one default fits both.
DEMO_SOURCE = Path("third_party") / "kicad" / "demos" / "multichannel"
BOARD = "multichannel_mixer.kicad_pcb"
LIBRARY = "multichannel_mixer.pretty"
# The files the demo needs, besides the library folder's files.
PROJECT_FILES = (BOARD, "multichannel_mixer.kicad_pro", "fp-lib-table")
# The new folder, made inside the project folder.
TARGET = "perfboard-demo"
# Where KiCad's demo files' licence is written out (a plain address in the output: nothing is fetched).
LICENCE_URL = "https://creativecommons.org/licenses/by-sa/4.0/"
# What to say to Claude next (the line of the public page `demo.md`, step 3).
CLAUDE_SAYS = f"Open {TARGET}/{BOARD} and tell me what you see."
# Failures only a writable folder would mend (the same set saving.py and doctor.py use).
_NOT_WRITABLE = (errno.EACCES, errno.EROFS, errno.EPERM)
# A full disk, or a user's quota used up: freeing space mends it.
_DISK_FULL = (errno.ENOSPC, errno.EDQUOT)
_CHUNK = 1 << 20
_REPORT = "tell the perfboard authors, and paste this output."


class DemoError(Exception):
    """A copy that did not happen: what is wrong, and what to do."""

    def __init__(self, text: str, fix: str) -> None:
        super().__init__(text)
        self.text = text
        self.fix = fix


@dataclass(frozen=True)
class Config:
    root: Path  # the project folder
    root_text: str  # as the user typed it (never a longer path of this machine)
    source: Path  # the demo folder to copy from
    in_container: bool  # say the fixes in the container's words


@dataclass
class _Made:
    """What this run made, so that a failed copy removes that, and nothing else."""

    files: list[Path] = field(default_factory=list)
    folders: list[Path] = field(default_factory=list)


@dataclass(frozen=True)
class Copied:
    """One file written: its name under the new folder, and its size."""

    name: str
    size: int


def source_files(source: Path, in_container: bool) -> list[str]:
    """The demo's files to copy, as names under its folder, sorted; a DemoError if this install lacks any."""
    missing_fix = "pull the image again." if in_container else "fetch KiCad's demos: scripts/bootstrap.sh."
    names = list(PROJECT_FILES)
    library = source / LIBRARY
    if library.is_dir():
        names += sorted(f"{LIBRARY}/{path.name}" for path in library.iterdir() if path.is_file())
    absent = [name for name in names if not (source / name).is_file()]
    if absent or not any(name.startswith(f"{LIBRARY}/") for name in names):
        raise DemoError("the demo board is missing from this install.", missing_fix)
    return names


def _digest(path: Path) -> str:
    sha = hashlib.sha256()
    with path.open("rb") as stream:
        while chunk := stream.read(_CHUNK):
            sha.update(chunk)
    return sha.hexdigest()


def _write_problem(config: Config, error: OSError) -> DemoError:
    why = error.strerror or "an error"
    if error.errno in _NOT_WRITABLE:
        fix = (
            "mount the folder without :ro, as a folder your user may write."
            if config.in_container
            else "make the folder writable for this user, or give --board-root another folder."
        )
        return DemoError(
            f"{TARGET}/ in {config.root_text} can't be made ({why}): the folder is read-only or not yours.",
            fix,
        )
    if error.errno in _DISK_FULL:
        return DemoError(
            f"{TARGET}/ in {config.root_text} can't be written ({why}).",
            "free some disk space, then run it again.",
        )
    return DemoError(f"{TARGET}/ in {config.root_text} can't be written ({why}).", _REPORT)


def _check_root(config: Config) -> None:
    root = config.root
    fix = (
        'mount your project folder: -v "$PWD":/boards (see packaging/README.md).'
        if config.in_container
        else "give --board-root a folder of yours."
    )
    if not root.is_dir():
        kind = "is not a folder" if root.exists() else "is not there"
        raise DemoError(f"no project folder: {config.root_text} {kind}.", fix)
    if inside_third_party(root):
        raise DemoError(
            f"{config.root_text} is inside perfboard's own third_party/ folder, which it never writes.",
            "make the demo folder somewhere else: give another folder.",
        )


def _remove(made: _Made) -> list[str]:
    """What this run made, taken away again (files first, then folders, the last made first); the names that
    could not be removed."""
    left = []
    for path in reversed(made.files):
        try:
            path.unlink()
        except FileNotFoundError:
            pass
        except OSError:
            left.append(path.name)
    for path in reversed(made.folders):
        try:
            path.rmdir()
        except FileNotFoundError:
            pass
        except OSError:
            left.append(f"{path.name}/")
    return left


def _copy_one(name: str, source: Path, target: Path, made: _Made) -> Copied:
    """One file, "create only", and the written file checked against its source."""
    with source.open("rb") as origin, target.open("xb") as written:
        made.files.append(target)
        shutil.copyfileobj(origin, written, _CHUNK)
    if _digest(target) != _digest(source):
        raise DemoError(f"{target.name} was written, but it is not the same as the demo's.", _REPORT)
    return Copied(name, target.stat().st_size)


def copy_demo(config: Config) -> list[Copied]:
    """Make `perfboard-demo/` in the project folder and copy the demo into it. A DemoError says what is wrong;
    what this run made is then removed, and "Nothing was changed." ends its text when that worked."""
    _check_root(config)
    names = source_files(config.source, config.in_container)
    target = config.root / TARGET
    made = _Made()
    try:
        try:
            target.mkdir()  # no exist_ok: it fails if anything has that name, a broken link included
        except FileExistsError as error:
            raise DemoError(
                f"{TARGET} already exists in {config.root_text} (a folder, a file or a link), so nothing "
                "was copied. Nothing was changed.",
                "move or rename it, or run this in another folder. If an earlier run was stopped, "
                f"remove {TARGET} and run it again.",
            ) from error
        made.folders.append(target)
        (target / LIBRARY).mkdir()
        made.folders.append(target / LIBRARY)
        return [_copy_one(name, config.source / name, target / name, made) for name in names]
    except OSError as error:
        problem = _write_problem(config, error)
        raise _after_cleanup(problem, made) from error
    except DemoError as problem:
        raise _after_cleanup(problem, made) from problem
    except BaseException:  # Ctrl-C too: what this run made goes
        _remove(made)
        raise


def _after_cleanup(problem: DemoError, made: _Made) -> DemoError:
    """`problem`, after what this run made is removed: it says so, or what could not be removed."""
    if not made.folders and not made.files:
        return problem  # nothing was made (the name was taken): the text already says so
    left = _remove(made)
    if left:
        return DemoError(
            f"{problem.text} Also it could not remove {', '.join(left)} again.",
            f"remove {'it' if len(left) == 1 else 'them'} by hand ({TARGET}/ in your project folder).",
        )
    return DemoError(f"{problem.text} Nothing was changed.", problem.fix)


def report(config: Config, copied: Sequence[Copied]) -> str:
    """What was written, and the next step, in plain lines."""
    top = [item for item in copied if "/" not in item.name]
    library = [item for item in copied if "/" in item.name]
    rows = [(f"{TARGET}/{item.name}", f"{item.size:,} bytes") for item in top]
    rows.append(
        (f"{TARGET}/{LIBRARY}/", f"{len(library)} footprint files, {sum(i.size for i in library):,} bytes")
    )
    width = max(len(name) for name, _ in rows)
    where = f"{config.root_text} (your folder)" if config.in_container else config.root_text
    lines = [
        f"perfboard demo: KiCad's multichannel demo board is now in {TARGET}/ in {where}.",
        f"It is KiCad's own demo, copied without a change (CC BY-SA 4.0, {LICENCE_URL}). What was written:",
        *(f"  {name.ljust(width)}  {size}" for name, size in rows),
        f"Nothing else in {config.root_text} was touched.",
        "Next: connect Claude to this folder (docs/install.md), then say to Claude:",
        f"  {CLAUDE_SAYS}",
        "The rest of the demo is in docs/demo.md.",
    ]
    return "\n".join(lines)


def parse_args(argv: Sequence[str]) -> argparse.Namespace:
    parser = argparse.ArgumentParser(prog="perfboard demo", description=__doc__.split("\n\n")[0])
    parser.add_argument(
        "--board-root", default=None, help="your project folder (default: the current folder)"
    )
    parser.add_argument("--source", type=Path, default=None, help="the demo folder to copy from")
    parser.add_argument(
        "--container",
        action="store_true",
        help="say the fixes in the container's words (the image's entry point)",
    )
    return parser.parse_args(argv)


def config_from(args: argparse.Namespace) -> Config:
    """The paths as given; what is printed for them is as the user typed them (or a plain phrase)."""
    return Config(
        root=Path(args.board_root if args.board_root is not None else "."),
        root_text=args.board_root if args.board_root is not None else "the current folder",
        source=args.source if args.source is not None else repo_root() / DEMO_SOURCE,
        in_container=args.container,
    )


def main(argv: Sequence[str] | None = None) -> int:
    """Copy the demo and print what happened; 0 when it is copied, 1 when it is not, 2 for a bad option."""
    config = config_from(parse_args(sys.argv[1:] if argv is None else argv))
    try:
        copied = copy_demo(config)
    except DemoError as problem:
        print(f"perfboard demo: {problem.text} Fix: {problem.fix}", file=sys.stderr)
        return 1
    print(report(config, copied))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
