"""The power and ground join count (L1-V2 step 0, d1demo.pourcount): the placements it routes (the
held-out rows never among them), the trace reader, and the sheet's counts and hash check, on made-up files.
No engine."""

from __future__ import annotations

import json
from pathlib import Path

import pytest

from d1demo import pourcount
from d1demo.boards import is_held_out_seed
from d1demo.countsheet import Placement


def _join(pad: str, end: str, via: tuple[int, int] = (-1, -1)) -> dict[str, object]:
    return {
        "ev": "pour_join", "pad": pad, "net": "GND", "walled_on": ["F.Cu"], "why": "closed",
        "wall_kind": "pad", "wall_pad": "U1.2", "end": end,
        "no_site_why": "" if end != "no_site" else "nothing_in_reach",
        "layer": "F.Cu", "neck_nm": 300000, "stub_nm": 1300000, "via_x_nm": via[0], "via_y_nm": via[1],
        "pour_layer": "In1.Cu" if via[0] >= 0 else "", "dir": 2 if end != "no_site" else -1,
        "first_steps": 26, "turn": "", "second_steps": 0, "toward_centre": True, "placed": False,
    }  # fmt: skip


def _trace(joins: list[dict[str, object]], signal: list[str]) -> str:
    stage = {
        "ev": "stage", "name": "pour_joins", "ms": 1.0, "left": [], "walled_in": len(joins),
        "via": sum(1 for j in joins if j["end"] == "via"), "placed": False,
        "no_site": sum(1 for j in joins if j["end"] == "no_site"),
        "signal_walled_in": len(signal), "signal_pads": signal,
    }  # fmt: skip
    lines = [
        {"ev": "route", "connections": 3},
        *joins,
        stage,
        {"ev": "stage", "name": "first_pass", "left": []},
    ]
    return "".join(json.dumps(line) + "\n" for line in lines)


def test_the_nine_placements_and_never_a_held_out_seed() -> None:
    chosen = pourcount.targets(with_open_boards=False)
    assert len(chosen) == 9
    assert [t.folder_name for t in chosen if t.key == "kit-dev-coldfire"] == ["kit-dev-coldfire-control"]
    assert not [t for t in chosen if is_held_out_seed(t.key, t.placement.seed)]


def test_the_trace_reader_takes_only_the_join_lines_and_their_stage() -> None:
    stage, joins = pourcount.read_trace(
        _trace([_join("U1.3", "via", (1, 2)), _join("U1.9", "no_site")], ["U2.4"])
    )
    assert stage is not None and stage["walled_in"] == 2 and stage["signal_pads"] == ["U2.4"]
    assert [j["pad"] for j in joins] == ["U1.3", "U1.9"]
    assert pourcount.read_trace(json.dumps({"ev": "stage", "name": "first_pass"}) + "\n") == (None, [])


def test_the_sheet_counts_each_placement_and_checks_its_hash(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    monkeypatch.setattr(pourcount, "OUT_DIR", tmp_path)
    folder = tmp_path / "x"
    for name, text in {
        "kit-dev-coldfire-control": _trace([_join("U102.17", "via", (1_500_000, 2_000_000))], []),
        "multichannel-seed1": _trace([], ["U3.5"]),
    }.items():
        (folder / name).mkdir(parents=True)
        (folder / name / "trace.jsonl").write_text(text)
    runs = [
        {
            "board": "kit-dev-coldfire",
            "placement": "control",
            "exit_code": 0,
            "tracks_sha256": "aaaa",
            "left": 37,
        },
        {"board": "multichannel", "placement": "seed 1", "exit_code": 0, "tracks_sha256": "bbbb", "left": 0},
    ]
    (folder / "runs.jsonl").write_text("".join(json.dumps(r) + "\n" for r in runs))
    expect = tmp_path / "proof.jsonl"
    expect.write_text(
        json.dumps({"board": "kit-dev-coldfire", "placement": "control", "tracks_sha256": "aaaa"}) + "\n"
        + json.dumps({"board": "multichannel", "placement": "seed 1", "tracks_sha256": "cccc"}) + "\n"
    )  # fmt: skip
    assert pourcount.read("x", expect) == 1  # multichannel's hash differs
    sheet = (folder / "sheet.md").read_text()
    assert "| kit-dev-coldfire | control | `aaaa` (equal) | 37 | 1 | 1 | 0 | no | 0 |  |" in sheet
    assert "| multichannel | seed 1 | `bbbb` (DIFFERS) | 0 | 0 | 0 | 0 | no | 1 |  |" in sheet
    assert (
        "| U102.17 | GND | closed | pad U1.2 | via | 0.300 | 1.30 | S 26 | 1.500, 2.000 | In1.Cu |" in sheet
    )
    assert "| kit-dev-coldfire | control | 1 | 1 | 0 | 0 |" in sheet  # one site, straight, toward the centre
    assert "- multichannel seed 1: U3.5" in sheet
    expect.write_text(expect.read_text().replace("cccc", "bbbb"))
    assert pourcount.read("x", expect) == 0


def test_a_trace_with_no_join_stage_is_a_problem(tmp_path: Path, monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setattr(pourcount, "OUT_DIR", tmp_path)
    folder = tmp_path / "y"
    (folder / "kit-dev-coldfire-control").mkdir(parents=True)
    (folder / "kit-dev-coldfire-control" / "trace.jsonl").write_text(json.dumps({"ev": "route"}) + "\n")
    (folder / "runs.jsonl").write_text(
        json.dumps({"board": "kit-dev-coldfire", "placement": "control"}) + "\n"
    )
    assert pourcount.read("y", None) == 1
    assert "no pour_joins line in the trace" in (folder / "sheet.md").read_text()


def test_the_repairs_count_what_they_took_out_and_lost(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    monkeypatch.setattr(pourcount, "OUT_DIR", tmp_path)
    folder = tmp_path / "z"
    (folder / "esp32-c3-devkit-lipo-control").mkdir(parents=True)
    ring = {"pad": "USB-C1.A9", "ring_pad": "USB-C1.B1", "ring_net": "GND", "layer": "F.Cu", "short_nm": 120}
    lines = [
        {"ev": "repair_round", "rings": ["USB-C1.B1"], "taken_out": [21, 22], "opened": 3, "redrawn": 1,
         "lost": [21, 22]},
        {"ev": "repair_lost", "c": 21, "net": "+5V_USB", "from": "D1.2", "to": "USB-C1.A9",
         "rings_at_ends": [ring]},
        {"ev": "repair_lost", "c": 22, "net": "+5V_USB", "from": "USB-C1.A9", "to": "USB-C1.B4",
         "rings_at_ends": []},
        {"ev": "stage", "name": "repair", "left": [21, 22]},
        {"ev": "stage", "name": "pour_joins", "walled_in": 0, "signal_pads": []},
    ]  # fmt: skip
    trace = "".join(json.dumps(line) + "\n" for line in lines)
    (folder / "esp32-c3-devkit-lipo-control" / "trace.jsonl").write_text(trace)
    record = {
        "board": "esp32-c3-devkit-lipo",
        "placement": "control",
        "folder": "esp32-c3-devkit-lipo-control",
    }
    (folder / "runs.jsonl").write_text(json.dumps(record) + "\n")
    assert pourcount.read("z", None) == 0
    sheet = (folder / "sheet.md").read_text()
    assert "| esp32-c3-devkit-lipo | control | 1 | 1 | 2 | 3 | 1 | 2 |" in sheet
    assert "| D1.2 to USB-C1.A9 | +5V_USB | USB-C1.A9: USB-C1.B1 (GND, F.Cu, 120 nm short) |" in sheet
    assert "| USB-C1.A9 to USB-C1.B4 | +5V_USB | none: the ends are clear |" in sheet


def test_a_stubs_shape_in_words() -> None:
    join = {"dir": 2, "first_steps": 17, "turn": "left", "second_steps": 15, "toward_centre": False}
    assert pourcount.shape_words(join) == "S 17 + SE 15 (away)"
    assert pourcount.shape_words({"dir": 4, "first_steps": 26, "turn": "", "toward_centre": True}) == "W 26"
    assert pourcount.shape_words({"dir": -1}) == ""


def test_our_placement_of_an_open_board_places_first_then_routes() -> None:
    board = pourcount.targets(with_open_boards=False)[0].board
    ours = pourcount.Target("tigard", board, Placement(), True)
    assert ours.folder_name == "tigard-ours" and ours.placement_name == "ours"
    start, lines = ours.requests()
    assert start == board.start
    assert lines[0] == {"optimize_placement": pourcount.OURS_JOB}
    assert lines[1]["route"]["router"] == "loom"
