"""KiCad's own report on the saved board, for exit check 2c (L1-T8b): its open connections read by net and
both ends with the pads' numbers, compared with the route answer; the run of kicad-cli with a stand-in
program. The report's form is the one of `build/drc-crosscheck/pinned/embedded-fonts.kicad-cli.json`
(scripts/drc-crosscheck.sh; used below when it is on this machine). kicad-cli itself is never run here."""

from __future__ import annotations

import json
import stat
from pathlib import Path
from typing import Any

import pytest

from d1demo.clireport import (
    CliReport,
    KicadCliError,
    cli_problems,
    joint_of_answer,
    parse_report,
    read_report,
    run_kicad_cli,
)
from perfboard_mcp.engine import repo_root
from perfboard_mcp.kicadnames import unescape

SAVED = repo_root() / "build" / "drc-crosscheck" / "pinned" / "embedded-fonts.kicad-cli.json"


def entry(first: str, second: str, kind: str = "error") -> dict[str, Any]:
    """One `unconnected_items` entry in kicad-cli's form (positions and IDs as it writes them)."""
    items = [
        {"description": text, "pos": {"x": 1.0, "y": 2.0}, "uuid": f"3c6a1f0e-0b1e-4d5a-9a51-0f0d6b2c{n:04d}"}
        for n, text in enumerate((first, second))
    ]
    return {
        "description": "Missing connection between items",
        "items": items,
        "severity": kind,
        "type": "unconnected_items",
    }


def report(*entries: dict[str, Any]) -> dict[str, Any]:
    return {"$schema": "x", "coordinate_units": "mm", "kicad_version": "10.99.0", "violations": [],
            "unconnected_items": list(entries)}  # fmt: skip


# kit-dev-coldfire's pair of B662: two open connections of one net between the same two parts.
TWO_ON_ONE_PAIR = report(
    entry("Pad 68 [+3.3V] of U102 on F.Cu", "Pad 81 [+3.3V] of U102 on F.Cu"),
    entry("Pad 81 [+3.3V] of U102 on F.Cu", "Pad 93 [+3.3V] of U102 on F.Cu"),
    entry("Pad 40 [GND] of P303 on B.Cu", "Track [GND] on F.Cu, length 3.2 mm"),
)
ANSWER_LIST = [
    ("+3.3V", "U102.68", "U102.81"),
    ("+3.3V", "U102.81", "U102.93"),
    ("GND", "P303.40", "track@12.5,30.1"),
]


def test_a_report_gives_each_connection_by_net_and_both_ends() -> None:
    parsed = parse_report(TWO_ON_ONE_PAIR)
    assert parsed.count == 3 and parsed.not_understood == []
    assert parsed.joints == sorted(
        [("+3.3V", "U102.68", "U102.81"), ("+3.3V", "U102.81", "U102.93"), ("GND", "P303.40", "copper")]
    )


def test_the_other_forms_of_an_item() -> None:
    parsed = parse_report(
        report(
            entry("PTH pad 1 [GND] of J1", "Via [GND] on F.Cu - B.Cu"),
            entry("Pad 3 of R9 on F.Cu", "Zone [GND] on F.Cu"),  # a pad with no net: no brackets
            entry("Pad A1 [/BUS[0]] of U1 on F.Cu", "Blind via [/BUS[0]] on F.Cu - In1.Cu"),
            entry("Pad 5 [/GPIO0] of U3 on F.Cu", "Teardrop [/GPIO0] on F.Cu"),  # B731: a teardrop is copper
        )
    )
    assert parsed.not_understood == []
    assert parsed.joints == sorted(
        [
            ("GND", "J1.1", "copper"),
            ("GND", "R9.3", "copper"),
            ("/BUS[0]", "U1.A1", "copper"),
            ("/GPIO0", "U3.5", "copper"),
        ]
    )


def test_an_item_that_is_not_understood_is_said() -> None:
    parsed = parse_report(report(entry("Footprint R1", "Pad 1 [A] of R2 on F.Cu")))
    assert parsed.not_understood == ["Footprint R1"] and parsed.count == 1 and parsed.joints == []
    assert "not understood" in cli_problems(parsed, 1, [], [])[0]


def test_an_answer_that_is_kicads_has_no_problem_and_the_pair_is_told_apart() -> None:
    parsed = parse_report(TWO_ON_ONE_PAIR)
    assert cli_problems(parsed, 3, ANSWER_LIST[:2], ANSWER_LIST) == []
    # The same two parts and net, but pads 68 and 93 joined where KiCad has 81 and 93: the engine's own DRC
    # (which names the part only) could not see it; kicad-cli's pads can.
    swapped = [ANSWER_LIST[0], ("+3.3V", "U102.68", "U102.93"), ANSWER_LIST[2]]
    problems = cli_problems(parsed, 3, swapped, swapped)
    assert any("not in kicad-cli's list" in problem for problem in problems)
    assert any("differs from the list" in problem for problem in problems)


def test_a_count_that_differs_is_a_problem() -> None:
    problems = cli_problems(parse_report(TWO_ON_ONE_PAIR), 2, ANSWER_LIST[:2], ANSWER_LIST[:2])
    assert any("left 2 is not kicad-cli's count 3" in problem for problem in problems)


def test_a_part_with_a_shared_refdes_is_matched_by_its_refdes() -> None:
    assert joint_of_answer("GND", "STITCH1@1a2b3c4d.1", "via@1,2") == ("GND", "STITCH1.1", "copper")
    assert joint_of_answer("GND", "zone@1,2", "U1.4") == ("GND", "U1.4", "copper")
    assert joint_of_answer("N", "U1.4", "R2.1") == joint_of_answer("N", "R2.1", "U1.4")


def test_a_net_name_kicad_keeps_escaped_matches_kicad_clis_report() -> None:
    # The run t8b2 (esp32-poe, One-Air-Max): the engine's view names "Net-(U2-SS{slash}TR)", kicad-cli "/".
    assert joint_of_answer("Net-(U2-SS{slash}TR)", "C4.2", "U2.8") == ("Net-(U2-SS/TR)", "C4.2", "U2.8")
    assert unescape("A{backslash}B{colon}C{brace}") == "A\\B:C{"
    assert unescape("${slash}x") == "${slash}x"  # markup after $ stays, as KiCad's UnescapeString keeps it
    parsed = parse_report(
        report(entry("Pad 8 [Net-(U2-SS/TR)] of U2 on F.Cu", "Pad 2 [Net-(U2-SS/TR)] of C4"))
    )
    connection = ("Net-(U2-SS{slash}TR)", "C4.2", "U2.8")
    assert cli_problems(parsed, 1, [connection], [connection]) == []


@pytest.mark.skipif(not SAVED.is_file(), reason="no saved kicad-cli report on this machine")
def test_the_saved_report_of_the_crosscheck_reads() -> None:
    parsed = read_report(SAVED)
    assert parsed.count == 1 and parsed.not_understood == []
    assert parsed.joints == [("A", "R1.1", "R2.2")]


def test_a_report_that_can_not_be_read_is_an_error(tmp_path: Path) -> None:
    with pytest.raises(KicadCliError):
        read_report(tmp_path / "none.json")
    (tmp_path / "bad.json").write_text("{")
    with pytest.raises(KicadCliError):
        read_report(tmp_path / "bad.json")


def stand_in(tmp_path: Path, body: str) -> Path:
    """A program in kicad-cli's place: `body` is shell, with $OUT the report's path, $BOARD the board."""
    script = tmp_path / "fake-cli"
    script.write_text(
        '#!/bin/sh\nALL="$*"\nfor a in "$@"; do last="$a"; done\nBOARD="$last"\n'
        'while [ $# -gt 0 ]; do [ "$1" = "-o" ] && OUT="$2"; shift; done\n' + body
    )
    script.chmod(script.stat().st_mode | stat.S_IEXEC)
    return script


def test_the_bar_runs_kicad_cli_on_the_saved_files(monkeypatch: pytest.MonkeyPatch, tmp_path: Path) -> None:
    saved = tmp_path / "report.json"
    saved.write_text(json.dumps(TWO_ON_ONE_PAIR))
    calls = tmp_path / "calls.txt"
    monkeypatch.setenv("SAVED_REPORT", str(saved))
    monkeypatch.setenv("CALLS", str(calls))
    cli = stand_in(
        tmp_path,
        'echo "$ALL" > "$CALLS"; ls "$(dirname "$BOARD")" >> "$CALLS"; '
        'echo "$KICAD_DRC_VIOLATION_LIMIT" >> "$CALLS"; cp "$SAVED_REPORT" "$OUT"\n',
    )
    got = run_kicad_cli(cli, {"x.kicad_pcb": b"(kicad_pcb)", "x.kicad_pro": b"{}"})
    assert got.count == 3
    text = calls.read_text()
    assert (
        "pcb drc --format json --severity-all --severity-exclusions --all-track-errors --units mm -o" in text
    )
    assert "x.kicad_pcb" in text and "x.kicad_pro" in text and "100000" in text


def test_kicad_cli_that_writes_no_report_or_is_not_there_is_an_error(tmp_path: Path) -> None:
    with pytest.raises(KicadCliError, match="wrote no report"):
        run_kicad_cli(stand_in(tmp_path, "echo boom >&2; exit 3\n"), {"x.kicad_pcb": b""})
    with pytest.raises(KicadCliError, match="did not run"):
        run_kicad_cli(tmp_path / "none", {"x.kicad_pcb": b""})
    with pytest.raises(KicadCliError, match="0 board files"):
        run_kicad_cli(stand_in(tmp_path, "exit 0\n"), {"x.kicad_pro": b""})


def test_a_report_made_of_nothing_is_empty() -> None:
    assert parse_report({"violations": []}) == CliReport(0, [], [])
