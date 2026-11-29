"""check_physics (M5-T19) with the built engine: the planted boards' findings are named in the answer
(tests/boards/return-path: the slot, the split and the layer change; tests/boards/too-thin: too thin, covered
by its own copper, not checked, no current given, the switch node), and One-Air-Max answers with its switch
nodes' currents (tests/boards/too-thin/one-air-max-currents.json), each answer under 4 KB with every check's
limits. The answers are printed (run with -s to keep them). Run with `pytest -m engine`."""

from __future__ import annotations

import json
import re

import pytest

from perfboard_mcp import answers
from perfboard_mcp.engine import default_engine_binary, repo_root
from perfboard_mcp.tools import NetCurrent, Workbench

pytestmark = [pytest.mark.engine, pytest.mark.anyio]

BOARDS = repo_root() / "tests" / "boards"
DEMOS = repo_root() / "third_party" / "kicad" / "demos"


@pytest.fixture
def anyio_backend() -> str:
    return "asyncio"


def currents(name: str) -> list[NetCurrent]:
    """The currents of a `hello --currents` file, as the tool takes them."""
    nets = json.loads((BOARDS / "too-thin" / name).read_text())["nets"]
    return [NetCurrent.model_validate(net) for net in nets]


def checked(text: str, label: str) -> str:
    """The answer, printed whole, after the rules every answer keeps."""
    print(f"\n===== check_physics: {label} ({len(text.encode())} bytes)\n{text}\n=====")
    assert len(text.encode()) <= answers.MAX_ANSWER_BYTES, label
    assert "cut to 4 KB" not in text, label
    assert answers.PHYSICS_HEAD in text, label
    assert text.count("  what it can't know:") == text.count("  what it is: an estimate"), label
    assert re.search(r"B[0-9]{2,}", text) is None, label  # no internal row number
    return text


async def test_the_planted_return_path_findings_are_named() -> None:
    bench = Workbench(BOARDS, default_engine_binary(), None)
    try:
        await bench.open_board("return-path/return-path.kicad_pcb")
        summed = checked(
            await bench.check_physics(["return_path"], [], [], None, [], False), "return-path, default"
        )
        assert (
            "return path: 2 gaps (0 on likely fast nets), 1 layer changes (0 on likely fast nets)" in summed
        )
        assert "2 gaps and 1 layer changes on nets no name calls fast are counted, not listed" in summed
        listed = checked(
            await bench.check_physics(["return_path"], [], [], None, [], True), "return-path, slow listed"
        )
        assert "- split gap: SIG3 on B.Cu over In2.Cu" in listed
        assert "- void gap: SIG1 on F.Cu over In1.Cu" in listed
        assert re.search(r"from \(29\.7\d*, 30\) to \(30\.2\d*, 30\) mm", listed)  # the slot, to 1 µm
        assert "a plane on In2.Cu (GND) lies under this stretch" in listed  # named, not judged
        assert "- layer change: SIG5 goes from F.Cu to B.Cu at (25.000, 55.000) mm" in listed
        assert "SIG2" not in listed and "SIG4" not in listed and "SIG6" not in listed and "SIG7" not in listed
        named = checked(await bench.check_physics(["return_path"], [], ["SIG1"], None, [], False), "SIG1")
        assert "- void gap: SIG1 on F.Cu" in named and "SIG3" not in named
    finally:
        await bench.shutdown()


async def test_the_planted_too_thin_findings_are_named() -> None:
    bench = Workbench(BOARDS, default_engine_binary(), None)
    try:
        await bench.open_board("too-thin/too-thin.kicad_pcb")
        text = checked(
            await bench.check_physics(["too_thin"], [], [], None, currents("currents.json"), False),
            "too-thin",
        )
        assert (
            "too thin: 2 too thin, 1 covered by their own copper (not judged), 1 wide enough, 1 not checked"
            in text
        )
        assert (
            "- PWR on F.Cu: too thin: the narrowest track, 0.250 mm, is narrower than the 0.506634 mm" in text
        )
        assert "- EDGE_LO on F.Cu: too thin: " in text
        assert "- NECK on F.Cu: covered by its own copper: not judged: " in text
        assert "- EDGE_HI on B.Cu: wide enough: " in text
        assert "- INNER on In1.Cu: not checked: " in text
        assert re.search(r"^not checked, no current given: (NOCUR, SW|SW, NOCUR)$", text, re.MULTILINE)
        assert "given, but no net of that name on the board: NOSUCH" in text
        assert "given, but the net has no tracks: IO1" in text
        assert "- switch node U1 SW: tracks 7 mm in 2 tracks and 1 vias (straight line 8 mm)" in text
        # With no current the check is not run by default, and asked alone every net reads not checked.
        default = checked(await bench.check_physics([], [], [], None, [], False), "too-thin, no currents")
        assert "too thin:" not in default
        alone = checked(
            await bench.check_physics(["too_thin"], [], [], None, [], False), "too thin, none given"
        )
        assert (
            "too thin: 0 too thin, 0 covered by their own copper (not judged), 0 wide enough, 0 not checked"
            in alone
        )
        assert "not checked, no current given: " in alone
    finally:
        await bench.shutdown()


async def test_one_air_max_answers_every_check_with_its_switch_nodes_currents() -> None:
    bench = Workbench(DEMOS, default_engine_binary(), None)
    try:
        await bench.open_board("openair-max/One-Air-Max.kicad_pcb")
        given = currents("one-air-max-currents.json")
        every = checked(await bench.check_physics([], [], [], None, given, False), "One-Air-Max, all checks")
        assert every.startswith("check_physics at revision 0, the whole board: ")
        assert "\npower loops: " in every and "\nreturn path: " in every
        # Every check is answered, each with findings and its one brief line of limits.
        assert re.search(r"^- (off-plane|void|split) gap: /USB_D", every, re.MULTILINE)
        assert "- /Solar_module/SW1 on " in every
        assert every.count("  an estimate, not a measurement: ") == 3
        details = checked(
            await bench.check_physics(["return_path"], [], [], None, [], False, True),
            "One-Air-Max, return path with details",
        )
        assert "  what it can't know:" in details and "  sources: " in details
        assert re.search(r"^- U\d+ \(.*, a [a-z-]+: hot loop [\d.]+ mm through C\d+", every, re.MULTILINE)
        alone = checked(
            await bench.check_physics(["too_thin"], [], [], None, given, False), "One-Air-Max, too thin"
        )
        assert "- /Solar_module/SW1 on " in alone
        assert "current: TI BQ25672 (SLUSEB9B, December 2020, revised July 2023)" in alone
    finally:
        await bench.shutdown()
