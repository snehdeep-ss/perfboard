"""The head-to-head runner (D1-T17): what it reads from a run's transcript, the prompts, the table made from
saved files alone, and (with the engine) a run judged from its journal."""

from __future__ import annotations

import dataclasses
import json
import os
import shutil
import subprocess
from pathlib import Path
from typing import Any

import pytest

from headtohead import __main__ as headtohead_main
from headtohead import engine_cli, runs, settings, table
from perfboard_mcp.engine import default_engine_binary, repo_root


def _write_lines(path: Path, events: list[dict[str, Any]]) -> Path:
    path.write_text("".join(json.dumps(event) + "\n" for event in events))
    return path


def _assistant(message_id: str, tools: list[str], output_tokens: int) -> dict[str, Any]:
    content = [{"type": "tool_use", "name": name, "input": {}} for name in tools]
    usage = {"input_tokens": 3, "output_tokens": output_tokens, "cache_read_input_tokens": 1000}
    return {"type": "assistant", "message": {"id": message_id, "content": content, "usage": usage}}


@pytest.mark.parametrize(
    ("code", "stdout", "stderr", "reason"),
    [
        pytest.param(
            3,
            '{"replay": {"error": {"code": "REPLAY_DIFFERS", "message": "revision 3: nets differ"}}}\n',
            "engine init: 72.4 ms\n",
            "exited 3: REPLAY_DIFFERS: revision 3: nets differ",
            id="inside-an-answer",
        ),
        pytest.param(
            3,
            '{"error": {"code": "BAD_JOURNAL", "message": "line 1 is bad"}}\n',
            "engine init: 72.4 ms\n",
            "exited 3: BAD_JOURNAL: line 1 is bad",
            id="on-its-own",
        ),
        pytest.param(
            1,
            "",
            "engine init: 72 ms\nerror (io): no such board\n",
            r"exited 1: error \(io\): no such board",
            id="on-stderr",
        ),
        pytest.param(
            139,
            '{\n"counts": {}\n{"replay": {"entries_repl',
            "engine init: 72 ms\nerror: crashed\n",
            "exited 139: error: crashed",
            id="stdout-cut-off-by-a-crash",
        ),
        pytest.param(1, "", "", "exited 1: no error text", id="nothing-said"),
    ],
)
def test_an_engine_failure_says_the_engines_own_reason(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch, code: int, stdout: str, stderr: str, reason: str
) -> None:
    """B239: `replay` and `run` say why on stdout, and stderr's last line is then only a timing."""
    done = subprocess.CompletedProcess[str]([], code, stdout, stderr)
    monkeypatch.setattr(subprocess, "run", lambda *_args, **_kwargs: done)
    with pytest.raises(engine_cli.EngineCliError, match=reason):
        engine_cli.hello(tmp_path / "board")


def test_a_transcript_gives_the_tools_called_and_the_result(tmp_path: Path) -> None:
    events = [
        {"type": "system", "subtype": "init"},
        _assistant("m1", ["mcp__perfboard__open_board"], 10),
        _assistant("m1", ["mcp__perfboard__metrics"], 10),  # the same message, another block
        _assistant("m2", ["mcp__perfboard__metrics", "Bash"], 20),
        {"type": "result", "subtype": "success", "is_error": False, "num_turns": 4, "total_cost_usd": 1.25,
         "usage": {"input_tokens": 9, "output_tokens": 30, "cache_read_input_tokens": 2000},
         "result": "done"},
    ]  # fmt: skip
    facts = runs.read_transcript(_write_lines(tmp_path / "t.jsonl", events))
    assert facts["tool_calls"] == {"Bash": 1, "mcp__perfboard__metrics": 2, "mcp__perfboard__open_board": 1}
    assert facts["other_tools"] == ["Bash"]  # flagged: the runs allow only perfboard's tools
    assert (facts["ended"], facts["is_error"], facts["num_turns"], facts["cost_usd"]) == (
        "success",
        False,
        4,
        1.25,
    )
    assert facts["tokens"]["output_tokens"] == 30
    assert facts["final_text"] == "done"
    assert facts["refused"] is None


def test_a_run_stopped_from_outside_adds_up_its_tokens_and_has_no_cost(tmp_path: Path) -> None:
    events = [_assistant("m1", [], 10), _assistant("m1", [], 10), _assistant("m2", [], 20)]
    facts = runs.read_transcript(_write_lines(tmp_path / "t.jsonl", events))
    assert facts["ended"] == "no result (stopped from outside)"
    assert facts["is_error"] and facts["cost_usd"] is None
    assert facts["tokens"]["output_tokens"] == 30  # each message once
    assert facts["tokens"]["cache_read_input_tokens"] == 2000


def test_a_run_stopped_by_its_time_limit_says_so() -> None:
    assert table.ended({"ended": "success", "stopped_by_time": True}) == "success (stopped at its time limit)"
    assert table.ended({"ended": "success", "stopped_by_time": False}) == "success"


def test_a_run_ended_before_any_work_is_refused(tmp_path: Path) -> None:
    """B176: at a plan limit, `claude -p` ends at once: a rejected rate-limit event, a made-up assistant
    message with the reason (no tools, no tokens), then an error result (a real one's shape, 2026-11-01)."""
    limit = "You've hit your 5-hour limit · resets 4:50am (UTC)"
    events: list[dict[str, Any]] = [
        {"type": "system", "subtype": "init"},
        {"type": "rate_limit_event", "rate_limit_info": {"status": "rejected", "rateLimitType": "five_hour"}},
        {"type": "assistant", "message": {"id": "s1", "model": "<synthetic>",
                                          "content": [{"type": "text", "text": limit}],
                                          "usage": {"input_tokens": 0, "output_tokens": 0}}},
        {"type": "result", "subtype": "success", "is_error": True, "num_turns": 1, "total_cost_usd": 0,
         "usage": {"input_tokens": 0, "output_tokens": 0}, "result": limit},
    ]  # fmt: skip
    facts = runs.read_transcript(_write_lines(tmp_path / "t.jsonl", events))
    assert facts["refused"] == limit
    # a run that did some work before its error is not refused, but the table says how it ended
    events.insert(1, _assistant("m1", ["mcp__perfboard__open_board"], 10))
    facts = runs.read_transcript(_write_lines(tmp_path / "t.jsonl", events))
    assert facts["refused"] is None
    assert table.ended(facts) == f"error: {limit}"


def test_a_refused_run_is_set_aside_and_stops_the_series(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    monkeypatch.setattr(runs, "OUT", tmp_path)
    series = tmp_path / "pytest-series"
    for number in (1, 2):
        folder = series / "multichannel-plain-3"
        folder.mkdir(parents=True)
        (folder / "run.json").write_text("{}")
        assert runs.set_aside(folder) == series / "refused" / f"multichannel-plain-3.{number}"
        assert not folder.exists()
    assert table.collect(series) == []  # the refused runs are never in the table
    _fake_run(series, "full", 2, 2000.0, 1.0)  # a run already made: `rest` skips it
    asked: list[tuple[str, int]] = []

    def refuse(series: str, board: settings.Board, arm: str, number: int) -> Path:
        asked.append((arm, number))
        raise runs.RunRefusedError("a plan limit")

    monkeypatch.setattr(runs, "run_claude", refuse)
    assert headtohead_main.main(["rest", "pytest-series"]) == 3
    assert asked == [("plain", 2)]  # full 2 skipped; nothing after the refused plain 2


def test_the_arms_get_the_same_prompt_but_for_their_tools() -> None:
    for board in settings.BOARDS.values():
        full, plain = (settings.prompt(board, arm) for arm in ("full", "plain"))
        assert full.replace(settings.TOOLS["full"], "") == plain.replace(settings.TOOLS["plain"], "")
        assert board.start_name in full and f"{board.time_limit_s // 60} minutes" in full


def _fake_run(
    series: Path,
    arm: str,
    number: int,
    hpwl_mm: float,
    cost: float | None,
    refused: bool = False,
    board: str = "multichannel",
) -> None:
    folder = series / f"{board}-{arm}-{number}"
    folder.mkdir(parents=True)
    tool_calls = {"mcp__perfboard__route_board": 1} if arm == "full" else {}
    run = {"board": board, "arm": arm, "run": number, "wall_s": 600.0, "cost_usd": cost,
           "ended": "success", "tool_calls": tool_calls, "other_tools": [],
           "tokens": {"input_tokens": 1000, "output_tokens": 2000, "cache_read_input_tokens": 0,
                      "cache_creation_input_tokens": 0}}  # fmt: skip
    placement = {"hpwl_nm": int(hpwl_mm * 1e6), "overlap_pairs": 0, "parts_outside": 0, "fixed_moved": 0,
                 "pair_distance_nm": 50_000_000, "decoupling_pairs": 5, "area_violations": 13,
                 "keepout_violations": 1}  # fmt: skip
    judged: dict[str, Any] = {"committed": True, "completion": 0.99, "vias": 60,
                              "routed_length_nm": 2_400_000_000, "drc_errors": 1,
                              "drc_by_type": {"unconnected_items": 2, "silk_overlap": 5}}  # fmt: skip
    if refused:
        judged = {"committed": False, "refused": "ROUTER_TIMEOUT"}
    as_left = {"board_unrouted": 0, "board_vias": 58}
    (folder / "run.json").write_text(json.dumps(run))
    (folder / "score.json").write_text(
        json.dumps({"placement": placement, "judged": judged, "as_left": as_left})
    )


def test_the_playbook_runs_alternate_their_arms_and_skip_what_is_made(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """SK-T10: a pair at a time, one run after another; run again, it goes on from the first run not made.
    Each run has the smaller budget, and the same brief in both arms."""
    monkeypatch.setattr(runs, "OUT", tmp_path)
    assert settings.prompt(settings.BOARDS["multichannel"], "full") == settings.prompt(
        settings.BOARDS["multichannel"], "full-no-playbook"
    )
    made: list[tuple[str, int, float]] = []

    def run(series: str, board: settings.Board, arm: str, number: int) -> Path:
        made.append((arm, number, board.budget_usd))
        _fake_run(tmp_path / series, arm, number, 2000.0, 0.5)
        return runs.run_folder(series, board, arm, number)

    monkeypatch.setattr(runs, "run_claude", run)
    monkeypatch.setattr(runs, "score_run", lambda folder, board: None)
    assert headtohead_main.main(["playbook", "pytest-series", "1"]) == 0
    assert [(arm, number) for arm, number, _ in made] == [("full-no-playbook", 1), ("full", 1)]
    assert headtohead_main.main(["playbook", "pytest-series"]) == 0
    assert [(arm, number) for arm, number, _ in made[2:]] == [
        ("full", 2), ("full-no-playbook", 2), ("full-no-playbook", 3), ("full", 3),
    ]  # fmt: skip
    assert {budget for _, _, budget in made} == {settings.PLAYBOOK_RUN_BUDGET_USD["multichannel"]}
    table_text = (tmp_path / "pytest-series" / "table.md").read_text()
    assert "**full-no-playbook**" in table_text and "**full**" in table_text


def test_the_playbook_runs_can_take_another_board_with_its_own_budget(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """The user's second board for SK-T10: its own folders and budget; a board with no budget is refused."""
    monkeypatch.setattr(runs, "OUT", tmp_path)
    made: list[tuple[str, str, int, float]] = []

    def run(series: str, board: settings.Board, arm: str, number: int) -> Path:
        assert board.time_limit_s == 60 * 60
        made.append((board.key, arm, number, board.budget_usd))
        _fake_run(tmp_path / series, arm, number, 2000.0, 0.5, board=board.key)
        return runs.run_folder(series, board, arm, number)

    monkeypatch.setattr(runs, "run_claude", run)
    monkeypatch.setattr(runs, "score_run", lambda folder, board: None)
    assert headtohead_main.main(["playbook", "pytest-board", "1", "one-air-max"]) == 0
    budget = settings.PLAYBOOK_RUN_BUDGET_USD["one-air-max"]
    assert made == [
        ("one-air-max", "full-no-playbook", 1, budget),
        ("one-air-max", "full", 1, budget),
    ]
    assert budget > settings.PLAYBOOK_RUN_BUDGET_USD["multichannel"]
    with pytest.raises(SystemExit) as refused:
        headtohead_main.main(["playbook", "pytest-board", "1", "no-such-board"])
    assert refused.value.code == 2


def test_a_transcript_gives_the_searches_and_the_playbook_sections_read(tmp_path: Path) -> None:
    def call(name: str, arguments: dict[str, Any]) -> dict[str, Any]:
        block = {"type": "tool_use", "name": f"mcp__perfboard__{name}", "input": arguments}
        return {"type": "assistant", "message": {"content": [block]}}

    events = [
        call("layout_playbook", {}),
        call("layout_playbook", {"section": "lining-up"}),
        call("place_parts", {}),
        call("place_parts", {"fixed": ["RV*", "J1"], "movable": []}),
    ]
    facts = runs.read_transcript(_write_lines(tmp_path / "t.jsonl", events))
    assert facts["playbook_read"] == ["(the index)", "lining-up"]
    assert facts["searches"] == [{"fixed": [], "movable": []}, {"fixed": ["RV*", "J1"], "movable": []}]
    assert table.playbook_read(facts) == "(the index), lining-up"
    assert table.last_search(facts) == "2 searches; last fixed: RV*, J1"
    assert table.last_search({"searches": [{"fixed": [], "movable": []}]}) == "1 searches; last with no lists"
    assert table.last_search({}) == "no search"
    assert table.playbook_read({}) == "-"


def test_the_table_is_made_from_the_saved_files_alone(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    monkeypatch.setattr(runs, "OUT", tmp_path)  # no start scores there: the start row says so
    series = tmp_path / "series"
    _fake_run(series, "full", 1, 2000.0, 3.0)
    _fake_run(series, "plain", 1, 2600.0, 1.0)
    _fake_run(series, "plain", 2, 2400.0, None)
    _fake_run(series, "plain", 4, 2700.0, 2.0, refused=True)
    (series / "multichannel-plain-3").mkdir()  # a run that never wrote run.json: left out
    text = table.write(series)
    lines = text.splitlines()
    assert lines[0].startswith("| Board | Arm | Run | HPWL mm |")
    assert any(
        line.startswith("| multichannel | full | 1 | 2,000.0 |") and "58 vias" in line for line in lines
    )
    refused = next(line for line in lines if line.startswith("| multichannel | plain | 4 |"))
    assert "| 14 | 0 | 50.0 (5 pairs) | route refused: ROUTER_TIMEOUT | - | - | - |" in refused
    plain_median = next(line for line in lines if "**plain**" in line)
    assert "| median of 3 scored (3 runs) | 2,600.0 |" in plain_median
    assert "$1.50" in plain_median  # a missing cost is skipped: the median of $1 and $2
    assert "silk_overlap 5, unconnected_items 2" in text
    assert json.loads((series / "results.json").read_text())[0]["arm"] == "full"
    assert (series / "table.md").read_text() == text


def test_a_run_inherits_nothing_of_the_calling_session(monkeypatch: pytest.MonkeyPatch) -> None:
    monkeypatch.setenv("CLAUDE_CODE_SESSION_ID", "the caller's")
    monkeypatch.setenv("CLAUDE_EFFORT", "max")
    monkeypatch.setenv("ANTHROPIC_API_KEY", "a key that would bill the API")
    monkeypatch.setenv("MCP_TIMEOUT", "1")
    environment = runs.clean_environment(1800)
    assert not [name for name in environment if name.startswith(("CLAUDE", "ANTHROPIC", "MCP_TIMEOUT"))]
    assert environment["MCP_TOOL_TIMEOUT"] == "1800000" and environment["DISABLE_AUTOUPDATER"] == "1"
    assert environment["PATH"] == os.environ["PATH"]


@pytest.mark.engine
def test_a_start_board_is_made_again_when_its_settings_change(monkeypatch: pytest.MonkeyPatch) -> None:
    """A start board made from other settings (an earlier series) is never reused by mistake."""
    monkeypatch.setattr(runs, "OUT", repo_root() / "build" / "head-to-head" / f"pytest-start-{os.getpid()}")
    try:
        heap = settings.BOARDS["multichannel"]
        as_shipped = dataclasses.replace(heap, start_requests=None)
        outside = {}
        for board in (as_shipped, heap, as_shipped):
            start = runs.start_board(board)
            outside[board.start_requests] = json.loads((start.parent / "start-score.json").read_text())
            assert json.loads((start.parent / "made-from.json").read_text())["source"] == str(board.source)
        assert outside[None]["parts_outside"] == 19  # KiCad's unfinished mixer
        assert outside[heap.start_requests]["parts_outside"] == 108  # the heap
    finally:
        shutil.rmtree(runs.OUT, ignore_errors=True)


@pytest.mark.engine
def test_a_run_is_judged_from_its_journal_alone() -> None:
    """D1's own finish job stands in for an AI's changes, on KiCad's unfinished mixer as shipped: its journal,
    rebuilt and scored, then routed."""
    board = settings.BOARDS["multichannel"]
    series = runs.OUT / f"pytest-{os.getpid()}"
    folder = series / "multichannel-full-1"
    try:
        (folder / "board").mkdir(parents=True)
        for part in board.source.parent.glob(board.source.stem + ".kicad_*"):  # (it has no project file)
            shutil.copy2(part, folder / "board" / part.name)
        board = dataclasses.replace(board, start_name=board.source.name)
        requests = folder / "job.jsonl"
        finish = repo_root() / "tests" / "integration" / "requests" / "multichannel-finish.jsonl"
        requests.write_text(finish.read_text())
        made = subprocess.run(
            [str(default_engine_binary()), "run", str(folder / "board" / board.start_name), str(requests)],
            capture_output=True, text=True, check=True, stdin=subprocess.DEVNULL,
        )  # fmt: skip
        journal = [line for line in made.stdout.splitlines() if line.startswith('{"journal"')]
        (folder / "journal.jsonl").write_text(journal[-1] + "\n")
        score = runs.score_run(folder, board)
        placed, judged = score["placement"], score["judged"]
        assert (placed["parts_outside"], placed["overlap_pairs"], placed["fixed_moved"]) == (0, 0, 0)
        assert placed["decoupling_pairs"] == 5
        assert judged["committed"] and judged["completion"] == 1.0 and judged["drc_errors"] == 0
        assert (folder / "routed.kicad_pcb").is_file() and (folder / "routed.kicad_pro").is_file()
        assert json.loads((folder / "score.json").read_text()) == score
    finally:
        shutil.rmtree(series, ignore_errors=True)
