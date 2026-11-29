"""The launch plan's exit check 2c, with the built engine (L1-R1, B663, B730): Loom routes a real board as its
engineer placed it (its tracks cleared), and route_board's "left" is KiCad's own count, the connections the
answer names are in show_unrouted's list, the whole list the answer is built from is show_unrouted's, and both
are the same set as the `unconnected_items` of KiCad's full DRC. The answer's groups (power and ground, other
pours, signal) are then checked against the kinds of the connections the route really left, so no sentence is
asserted that only a certain result makes true. Each answer is printed (run with `-s` to keep it).

Boards, by what the router leaves on them (the L1 plan's V3 note, the engine `a899fa1`, the engineer's
placement): multichannel 0 left; kit-dev-coldfire 0 left (the long test, hash 36492681); interf_u 3 left, 1
of them power or ground and 2 signal (measured 2026-11-29, BACKLOG B947);
esp32-c3-devkit-lipo 3 left, 2 of them power (+5V_USB) and 1 signal (about 6 s); esp32-poe 30 left, 3 of
them power (+3.3VLAN's pad RM1.3.1) and 27 signal (about 2.5 minutes). The last two are open boards, fetched
by scripts/get-open-boards.sh onto the cloud machine only, so their tests skip where the board is not there.
Run with `pytest -m engine` (scripts/smoke.sh does); kit-dev-coldfire's case (a 3-minute route, marked
`long_route`) runs only with PERFBOARD_LONG_ROUTE=1. The grouping itself (power and ground first, the
first 20) is pinned with no engine by tests/test_route_answer.py and tests/test_route_answer_checks.py."""

from __future__ import annotations

import json
import os
import re
from collections import Counter
from collections.abc import Awaitable, Callable
from dataclasses import dataclass
from pathlib import Path

import pytest
from perfboard.engine.v2 import perfboard_engine_pb2 as pb
from route_answer_checks import check_groups, named_in

from d1demo.launchboards import read_open_list
from perfboard_mcp import answers
from perfboard_mcp.answers import NetKind, OpenConnection
from perfboard_mcp.engine import default_engine_binary, repo_root
from perfboard_mcp.tools import Workbench

pytestmark = [pytest.mark.engine, pytest.mark.anyio]

DEMOS = repo_root() / "third_party/kicad/demos"
# A connection as both lists can name it: its net and the parts of its two ends ("copper" for an end that is
# not a pad), in order. KiCad's DRC names a pad's part, not the pad, so the pads' numbers can't be compared.
Joint = tuple[str, str, str]


@pytest.fixture
def anyio_backend() -> str:
    return "asyncio"


async def no_progress(done: float, total: float, what: str) -> None:
    del done, total, what


# An end that is not a pad, as the unrouted view names it: its kind and place ("via@12.5,30.1").
_COPPER_END = re.compile(r"^(?:item|pad|via|track|arc|zone)@-?[0-9.]+,-?[0-9.]+$")


def by_parts(net: str, a: str, b: str) -> Joint:
    """A connection of the unrouted view by its net and its ends' parts (a pad "U3.4" is U3's). A pad's name
    may hold a dot ("RM1.3.1" is pad "3.1" of RM1: esp32-poe), a reference never does, so the split is at the
    first dot."""
    first, second = sorted("copper" if _COPPER_END.match(end) else end.split(".", 1)[0] for end in (a, b))
    return (net, first, second)


def drc_joints(report: pb.CheckReport) -> Counter[Joint]:
    joints: Counter[Joint] = Counter()
    for finding in report.findings:
        if finding.type != "unconnected_items":
            continue
        assert len(finding.items) == 2, finding
        ends = [item.refdes or "copper" for item in finding.items]
        nets = set(finding.nets)
        assert len(nets) == 1, finding
        first, second = sorted(ends)
        joints[(nets.pop(), first, second)] += 1
    return joints


@dataclass(frozen=True)
class Routed:
    """A route's answer, KiCad's count of what it left, and the connections left (with their nets' kinds)."""

    answer: str
    left: int
    connections: list[OpenConnection]

    @property
    def kinds(self) -> list[NetKind]:
        return [connection.kind for connection in self.connections]


async def route_and_compare(board: str, root: Path = DEMOS) -> Routed:
    """Routes `board` (a path under `root`) with Loom from an empty board and checks the answer's counts and
    names against show_unrouted and KiCad's full DRC, and its groups against the kinds of the connections
    left; gives the answer, the count and the kinds."""
    bench = Workbench(root, default_engine_binary(), None)
    try:
        await bench.open_board(board)
        answer = await bench.route_board("clear", 0, "", no_progress)
        print(f"\n=== route_board on {board} ===\n{answer}\n=== end ===")
        counted = re.search(r"^left: (\d+) connections \(KiCad's count", answer, re.MULTILINE)
        assert counted is not None, answer
        left = int(counted.group(1))
        # The answer names at most 20; exit check 2c is about the whole list it was built from, which only
        # the workbench's own reader gives, so the test calls it (the same reads route_board makes).
        built_from = await bench._still_open()
        # show_unrouted as the AI sees it: its summary line, then the view's JSON on one line; a cut note, if
        # any, comes on a third line, and the count check below would then fail.
        unrouted = json.loads((await bench.show_unrouted(max(1, left))).split("\n")[1])
        listed = [(c["net"], c["a"], c["b"]) for c in unrouted.get("unrouted", [])]
        assert unrouted["count"] == left == len(listed) == len(built_from)
        assert sorted((c.net, c.a, c.b) for c in built_from) == sorted(listed)
        # The names (how many, each one of the open ones and once, under its own kind) and the groups.
        check_groups(answer, left, built_from)
        engine, branch = bench.engine_and_branch()
        report = await engine.run_drc(branch, max_findings_per_type=1000)
        count = sum(c.errors + c.warnings for c in report.counts if c.type == "unconnected_items")
        print(f"full DRC: unconnected_items {count}; show_unrouted {unrouted['count']}; answer's left {left}")
        assert count == left
        assert drc_joints(report) == Counter(by_parts(*joint) for joint in listed)
        return Routed(answer, left, built_from)
    finally:
        await bench.shutdown()


def long_route(test: Callable[[], Awaitable[None]]) -> Callable[[], Awaitable[None]]:
    """Marks a test that is one Loom route of minutes (kit-dev-coldfire about 3, esp32-poe about 2.5): it runs
    only with PERFBOARD_LONG_ROUTE=1 (B663)."""
    skip = pytest.mark.skipif(
        os.environ.get("PERFBOARD_LONG_ROUTE") != "1",
        reason="one Loom route of minutes: run with PERFBOARD_LONG_ROUTE=1 (B663)",
    )
    return pytest.mark.long_route(skip(test))


def must_leave(routed: Routed, board: str, why: str) -> None:
    """Fails with a plain message when the router no longer leaves what this test needs (B730: the test must
    check the router's result before it asserts a sentence that depends on it)."""
    if not routed.left:
        pytest.fail(
            f"the router left nothing on {board}, so this test no longer shows {why}. If the router got "
            "better, pick another board that still leaves connections (the L1 plan's V3 note lists them); "
            "if it did not, look at the router.",
            pytrace=False,
        )


@long_route
async def test_kit_dev_coldfire_left_and_named_are_kicads() -> None:
    """Since the via fix (L1-V2) Loom finishes this board on the engineer's placement (0 left, hash 36492681;
    37 left before). route_and_compare has checked the answer's left against KiCad's own count and the DRC's
    unconnected items, and its groups against the connections left. If the router leaves something again, this
    fails with a plain message."""
    routed = await route_and_compare("kit-dev-coldfire-xilinx_5213/kit-dev-coldfire-xilinx_5213.kicad_pcb")
    if routed.left:
        pytest.fail(
            f"the router left {routed.left} connection(s) on kit-dev-coldfire (KiCad's count, same as the "
            "answer's); the measured route (hash 36492681) left 0. If this is a regression, look at the "
            "router; if the change is meant, set this test's expected count to the new one.",
            pytrace=False,
        )


async def test_multichannel_left_and_named_are_kicads() -> None:
    await route_and_compare("multichannel/multichannel_mixer.kicad_pcb")


async def test_interf_u_leaves_connections_and_the_answer_groups_and_names_them() -> None:
    """interf_u (in the repo, one of KiCad's demos) is left 3 connections by Loom on the engineer's placement
    (1 power or ground, 2 signal; measured 2026-11-29): they must be named, grouped by their nets' kinds, and
    be KiCad's own set. Which groups the answer prints is checked against the kinds of the connections left
    (route_and_compare), never assumed."""
    routed = await route_and_compare("interf_u/interf_u.kicad_pcb")
    must_leave(routed, "interf_u", "named connections and groups on a real board")


def open_board(name: str) -> tuple[Path, str]:
    """The folder and file of an open board fetched by scripts/get-open-boards.sh (cloud machine only);
    skips the test where it is not there."""
    board = next((found for found in read_open_list() if found.key == name), None)
    if board is None:
        pytest.fail(f"{name} is not in tests/boards/open-boards.txt", pytrace=False)
    if not board.path.is_file():
        pytest.skip(f"{name} is not fetched: run scripts/get-open-boards.sh {name} (cloud machine only)")
    return board.path.parent, board.path.name


async def test_esp32_c3_open_power_connections_are_grouped_first_with_the_pour_words() -> None:
    """An open board that leaves power: 3 left, 2 on +5V_USB (the three open pads of the V3 note; B693) and
    1 signal, /CC2 (measured 2026-11-20). The answer must have a power and ground group, with the pour words,
    and name it before the signal."""
    root, board = open_board("esp32-c3-devkit-lipo")
    routed = await route_and_compare(board, root)
    must_leave(routed, "esp32-c3-devkit-lipo", "a power or ground connection left")
    if NetKind.POWER_OR_GROUND not in routed.kinds:
        pytest.fail(
            f"esp32-c3-devkit-lipo leaves {routed.left} connection(s) but none on a power or ground net "
            "(the V3 note had 3, on +5V_USB): the router got better there, so this test no longer shows "
            "an open power connection: pick another board (esp32-poe, moteus-r5).",
            pytrace=False,
        )


@long_route
async def test_esp32_poe_power_is_named_before_the_signals() -> None:
    """The one real board that leaves more than 20 (the answer names 20): 30 left on the engineer's
    placement, 3 of them power (+3.3VLAN's pad RM1.3.1), the rest signal (measured 2026-11-20).
    check_groups has seen that the 3 power are named first, each name is under its own kind, and the line of
    the rest."""
    root, board = open_board("esp32-poe")
    routed = await route_and_compare(board, root)
    kinds = set(routed.kinds)
    if NetKind.POWER_OR_GROUND not in kinds or len(kinds) < 2:
        pytest.fail(
            f"esp32-poe leaves {routed.left} connection(s) of the kinds "
            f"{sorted(k.name for k in kinds)}; this test needs power and ground and one more kind "
            "(measured: 3 power, the rest signal). "
            "The router changed: pick another board (moteus-r5).",
            pytrace=False,
        )
    if routed.left <= answers.MAX_OPEN_NAMED:
        pytest.fail(
            f"esp32-poe leaves {routed.left}, not more than the {answers.MAX_OPEN_NAMED} the answer names, "
            "so this test no longer shows the line of the connections not named (measured: 30). The router "
            "got better: pick another board that leaves more than 20.",
            pytrace=False,
        )
    not_named = routed.left - len(named_in(routed.answer))
    assert f"{not_named} more not named here:" in routed.answer
