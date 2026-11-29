"""KiCad's own report for exit check 2c, on the saved board (L1-T8b, the lead's call: the L1 plan's 2c says
"on the saved board").

`kicad-cli pcb drc --format json` (our pinned KiCad's, built as scripts/drc-crosscheck.sh builds it) names
each open connection with its two items by description: "Pad 68 [+3.3V] of U102 on F.Cu" (the pad's number,
its net in brackets, its part), "Track [GND] on F.Cu, length 4.5 mm", "Via [GND] on F.Cu - B.Cu". The
engine's own DRC names a pad's part only (BACKLOG B662), so two open connections of one net between the same
two parts can not be told apart there; here they can: a connection is its net and its two ends, a pad end as
`U102.68`, any other end as `copper`, the ends in order. The report's form (the keys `unconnected_items`,
`items`, `description`) is the one of `build/drc-crosscheck/pinned/embedded-fonts.kicad-cli.json`, made by
scripts/drc-crosscheck.sh.

`run_kicad_cli` makes the report from the files `save_board` would write (the engine's export, the newest
format, the pours' fills as saved: no refill), on a copy in a fresh folder with its own KiCad settings, as
d1demo/kicad_check.py does.
"""

from __future__ import annotations

import json
import os
import re
import subprocess
import tempfile
from collections import Counter
from collections.abc import Mapping
from dataclasses import dataclass
from pathlib import Path
from typing import Any

from perfboard_mcp.engine import repo_root
from perfboard_mcp.kicadnames import unescape

# One open connection: its net and its two ends in order ("U102.68", "copper").
CliJoint = tuple[str, str, str]
# A full DRC of a big board takes seconds; this only stops a kicad-cli that hangs.
CLI_TIMEOUT_S = 300.0
_PAD = re.compile(r"^(?:PTH |NPTH |SMD |Edge connector )?[Pp]ad (\S*) (?:\[(.*)\] )?of (\S+?)(?: on .*)?$")
_NET = re.compile(r"\[(.*)\]")
# A teardrop is a zone KiCad adds where a track meets a pad or via (B731: "Teardrop [/GPIO0] on F.Cu").
_COPPER = re.compile(r"^(?:Track|Via|Blind|Buried|Micro|Zone|Teardrop|Arc|Segment)\b")
# An end of the answer's list that is not a pad: its kind and place ("via@12.5,30.1").
_NOT_A_PAD = re.compile(r"^(?:item|pad|via|track|arc|zone)@-?[0-9.]+,-?[0-9.]+$")


class KicadCliError(RuntimeError):
    """kicad-cli did not give a report; the message says why."""


@dataclass(frozen=True)
class CliReport:
    """The open connections of a kicad-cli DRC report: how many, each as a joint, and the items whose
    description was not understood (none expected)."""

    count: int
    joints: list[CliJoint]
    not_understood: list[str]


def _item(description: str) -> tuple[str, str] | None:
    """One item's end and net: ("U102.68", "+3.3V") for a pad, ("copper", net) for a track, via, zone,
    teardrop or arc; None for a description this reader does not know."""
    pad = _PAD.match(description)
    if pad:
        return f"{pad.group(3)}.{pad.group(1)}", pad.group(2) or ""
    if _COPPER.match(description):
        net = _NET.search(description)
        return "copper", net.group(1) if net else ""
    return None


def parse_report(report: Mapping[str, Any]) -> CliReport:
    """The open connections (`unconnected_items`) of a kicad-cli report already read from JSON."""
    joints: list[CliJoint] = []
    unknown: list[str] = []
    entries = list(report.get("unconnected_items", []))
    for entry in entries:
        found = [_item(str(item.get("description", ""))) for item in entry.get("items", [])]
        for item, parsed in zip(entry.get("items", []), found, strict=True):
            if parsed is None:
                unknown.append(str(item.get("description", "")))
        known = [parsed for parsed in found if parsed is not None]
        if len(known) != 2:
            continue
        net = next((net for _, net in known if net), "")
        first, second = sorted(end for end, _ in known)
        joints.append((net, first, second))
    return CliReport(len(entries), sorted(joints), unknown)


def read_report(path: Path) -> CliReport:
    """kicad-cli's report at `path`; KicadCliError if it can not be read."""
    try:
        return parse_report(json.loads(path.read_text()))
    except (OSError, ValueError) as error:
        raise KicadCliError(f"kicad-cli's report at {path} can not be read: {error}") from error


def joint_of_answer(net: str, a: str, b: str) -> CliJoint:
    """A connection of the unrouted view (and the route answer) as kicad-cli names it: the net's name as
    KiCad writes it (the adapter's `kicadnames.unescape`: the one rule; the bar's answers come from the engine
    and `answers.py`, before the server turns the names readable), a pad "U3.4" stays, a part with a shared
    refdes ("STITCH1@1a2b3c4d.1") loses its ID digits, any other end is "copper"."""
    ends = []
    for end in (a, b):
        if _NOT_A_PAD.match(end):
            ends.append("copper")
        else:
            part, _, pad = end.rpartition(".")
            ends.append(f"{part.split('@')[0]}.{pad}")
    first, second = sorted(ends)
    return (unescape(net), first, second)


def cli_problems(
    report: CliReport,
    left: int,
    named: list[tuple[str, str, str]],
    open_list: list[tuple[str, str, str]],
) -> list[str]:
    """What differs between the route answer and KiCad's own report on the saved board (exit check 2c); empty
    when they agree: the answer's `left` is the report's count, every connection the answer names is in the
    report, and the whole list the answer is built from is the report's (by net and both ends, the pads'
    numbers included)."""
    problems = []
    if report.not_understood:
        problems.append(f"{len(report.not_understood)} items of kicad-cli's report not understood: "
                        f"{report.not_understood[0]}")  # fmt: skip
    if left != report.count:
        problems.append(f"the answer's left {left} is not kicad-cli's count {report.count}")
    theirs = Counter(report.joints)
    stray = Counter(joint_of_answer(*c) for c in named) - theirs
    if stray:
        problems.append(f"{sum(stray.values())} named connections are not in kicad-cli's list")
    mine = Counter(joint_of_answer(*c) for c in open_list)
    if mine != theirs:
        problems.append(
            f"kicad-cli's list differs from the list the answer is built from: "
            f"{sum((theirs - mine).values())} only in kicad-cli's, "
            f"{sum((mine - theirs).values())} only in the list"
        )
    return problems


def run_kicad_cli(cli: Path, files: Mapping[str, bytes], timeout_s: float = CLI_TIMEOUT_S) -> CliReport:
    """kicad-cli's DRC of the saved files (`files`: the names and bytes of the engine's export; one is the
    .kicad_pcb), run on a copy in a fresh folder with its own settings. KicadCliError if no report came."""
    boards = [name for name in files if name.endswith(".kicad_pcb")]
    if len(boards) != 1:
        raise KicadCliError(f"the export holds {len(boards)} board files, not 1")
    with tempfile.TemporaryDirectory(prefix="perfboard-launch-cli-") as scratch:
        work = Path(scratch)
        folder = work / "board"
        folder.mkdir()
        for name, data in files.items():
            (folder / Path(name).name).write_bytes(data)
        for name in ("config", "cache", "docs"):
            (work / name).mkdir()
        out = work / "drc.json"
        environment = dict(os.environ)
        environment.update(
            KICAD_CONFIG_HOME=str(work / "config"),
            KICAD_CACHE_HOME=str(work / "cache"),
            KICAD_DOCUMENTS_HOME=str(work / "docs"),
            KICAD_DRC_VIOLATION_LIMIT="100000",
        )
        if cli.resolve().is_relative_to(repo_root() / "build"):
            environment["KICAD_RUN_FROM_BUILD_DIR"] = "1"  # a build-tree kicad-cli finds its data there
        board_file = folder / Path(boards[0]).name
        command = [str(cli), "pcb", "drc", "--format", "json", "--severity-all", "--severity-exclusions",
                   "--all-track-errors", "--units", "mm", "-o", str(out), str(board_file)]  # fmt: skip
        try:
            done = subprocess.run(
                command, env=environment, capture_output=True, text=True, timeout=timeout_s,
                stdin=subprocess.DEVNULL, check=False,
            )  # fmt: skip
        except (OSError, subprocess.TimeoutExpired) as error:
            raise KicadCliError(f"kicad-cli did not run: {error}") from error
        if not out.is_file():
            detail = (done.stderr.strip().splitlines() or ["no error text"])[-1]
            raise KicadCliError(f"kicad-cli wrote no report (exit {done.returncode}): {detail}")
        return read_report(out)
