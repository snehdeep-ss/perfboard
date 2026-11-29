"""The head-to-head's runs (D1-T17): the start boards, one Claude run per arm, and the judgement after it.

Everything a run leaves is in its folder, build/head-to-head/<series>/<board>-<arm>-<n>/:
- board/: the start board the AI opened (a copy, with its project), and nothing else;
- prompt.txt, mcp.json: what Claude got; transcript.jsonl, claude.err: what it did (`claude -p`, stream-json);
- journal.jsonl: every change the AI made, saved by the adapter after each one (B165);
- run.json: the run's own facts (cost, tokens, turns, time, tools used, why it stopped, Claude Code's version
  and what it loaded, the code's commit);
- final.kicad_pcb, routed.kicad_pcb: the board as the AI left it and as the judgement routed it (with their
  projects), and score.json: the judgement's numbers.
The table (table.py) is made from run.json and score.json alone.

A run Claude Code ends before any work (a plan limit reached, say: B176) is refused: its folder goes to
<series>/refused/, so the table never counts it and the run can be made again, and the series stops.

A run sees only its brief and perfboard's tools: Claude starts in a fresh folder outside any repo (no project
CLAUDE.md, agents or memory), with no settings or skills loaded, and with nothing of the calling session's
environment (its IDs, its login, its effort level); it uses the user's own Claude Code login (T17 decision 5).
With no settings loaded, not even the user's own ~/.claude/CLAUDE.md is read (checked 2026-10-31: a run so
started reports no CLAUDE.md and no memory).
"""

from __future__ import annotations

import contextlib
import hashlib
import json
import os
import shutil
import signal
import subprocess
import tempfile
import time
from collections import Counter
from pathlib import Path
from typing import Any

from headtohead import engine_cli, settings
from perfboard_mcp.engine import repo_root

OUT = repo_root() / "build" / "head-to-head"
_OUR_TOOLS = "mcp__perfboard__"
# KiCad's footprint-library checks: off in every table of ours (BACKLOG B1); a saved copy has no library
# table.
_LIBRARY_CHECKS = {"lib_footprint_issues", "lib_footprint_mismatch"}
# Environment variables a run must not inherit: the calling Claude session's (its IDs, host login, effort,
# app) and any API key (the runs go on the user's own login, T17 decision 5).
_NOT_INHERITED = ("CLAUDE", "ANTHROPIC", "MCP_")
_TOKEN_KEYS = ("input_tokens", "output_tokens", "cache_read_input_tokens", "cache_creation_input_tokens")
# How often a running run is looked at (its engine noted, the time limit checked).
_WATCH_EVERY_S = 5.0
# The runner's own outputs in a run's folder; made again when a run is scored again.
_JUDGE_OUTPUTS = ("final", "routed")
_PROJECT_EXTENSIONS = (".kicad_pcb", ".kicad_pro", ".kicad_prl", ".kicad_dru")


class RunRefusedError(Exception):
    """Claude Code ended a run before any work (B176); the message says why and where its files went."""


def clean_environment(time_limit_s: int) -> dict[str, str]:
    """The environment a run gets: this one without the calling session's variables, with the MCP tool
    time-out at the run's limit and Claude Code's self-update off (the same version for a whole series)."""
    environment = {k: v for k, v in os.environ.items() if not k.startswith(_NOT_INHERITED)}
    environment["MCP_TOOL_TIMEOUT"] = str(time_limit_s * 1000)
    environment["DISABLE_AUTOUPDATER"] = "1"
    return environment


def _check_answers(lines: list[dict[str, Any]], what: str) -> None:
    """Every answer of an engine `run` committed and none an error, or EngineCliError naming the first."""
    for line in lines:
        for kind, body in line.items():
            if kind == "error" or (isinstance(body, dict) and body.get("committed") is False):
                raise engine_cli.EngineCliError(f"{what}: {kind} not done: {json.dumps(body)[:300]}")


def _made_from(board: settings.Board) -> dict[str, str]:
    """What a start board is made from: the source board and its requests (by their text's hash)."""
    requests = board.start_requests.read_bytes() if board.start_requests else b""
    return {
        "source": str(board.source),
        "source_sha256": hashlib.sha256(board.source.read_bytes()).hexdigest(),
        "requests_sha256": hashlib.sha256(requests).hexdigest(),
    }


def start_board(board: settings.Board) -> Path:
    """The board the AI starts from, made once (a saved copy, with its project) under
    build/head-to-head/start/, and the start's own placement score next to it. Made again if the settings
    now make it from another board or other requests (made-from.json says from what)."""
    folder = OUT / "start" / board.key
    target = folder / board.start_name
    record = folder / "made-from.json"
    if target.exists() and record.is_file() and json.loads(record.read_text()) == _made_from(board):
        return target
    shutil.rmtree(folder, ignore_errors=True)
    folder.mkdir(parents=True)
    requests = board.start_requests or folder / "as-is.jsonl"
    if board.start_requests is None:
        requests.write_text("# the board as KiCad ships it: nothing to change\n")
    try:
        _check_answers(engine_cli.run(board.source, requests, target), f"the {board.key} start board")
    except engine_cli.EngineCliError:
        for extension in _PROJECT_EXTENSIONS:  # never a half-made start board to reuse next time
            target.with_suffix(extension).unlink(missing_ok=True)
        raise
    empty = folder / "no-changes.jsonl"
    empty.write_text('{"journal": {}}\n')
    journal = folder / "start-journal.jsonl"
    journal.write_text("".join(line + "\n" for line in _journal_lines(engine_cli.run(target, empty))))
    scored = engine_cli.replay(target, journal)
    (folder / "start-score.json").write_text(json.dumps(scored["placement"], indent=1))
    record.write_text(json.dumps(_made_from(board), indent=1))
    return target


def _journal_lines(lines: list[dict[str, Any]]) -> list[str]:
    return [json.dumps({"journal": line["journal"]}) for line in lines if "journal" in line]


def run_folder(series: str, board: settings.Board, arm: str, number: int) -> Path:
    return OUT / series / f"{board.key}-{arm}-{number}"


def code_version() -> dict[str, Any]:
    """The code a run used: the commit, and whether (and how) the checked-out files differ from it."""
    root = str(repo_root())

    def git(*args: str) -> str:
        return subprocess.run(["git", "-C", root, *args], capture_output=True, text=True, check=False).stdout

    # Only what can change a run: the code folders, new files with their text; not the KiCad submodule (it
    # always differs: bootstrap applies patches/) and not docs.
    code = ["src", "apps", "adapters", "scripts", "tests", "cmake", "proto", "patches", "CMakeLists.txt"]
    changes = git("diff", "HEAD", "--ignore-submodules=dirty", "--", *code).encode()
    for name in sorted(git("ls-files", "--others", "--exclude-standard", "--", *code).split()):
        changes += f"\nnew file {name}\n".encode() + (repo_root() / name).read_bytes()
    return {
        "commit": git("rev-parse", "HEAD").strip(),
        "dirty": bool(changes),
        "changes_sha256": hashlib.sha256(changes).hexdigest() if changes else "",
    }


def run_claude(series: str, board: settings.Board, arm: str, number: int) -> Path:
    """One run: Claude with only the perfboard tools of `arm`, on a fresh copy of the start board, until it
    stops or hits its limits (T17 decision 6). Returns the run's folder, with run.json written. Raises
    RunRefusedError if Claude Code ended the run before any work (its folder is then set aside)."""
    start = start_board(board)
    folder = run_folder(series, board, arm, number)
    if folder.exists():
        raise FileExistsError(f"{folder} exists: a run is never redone in place")
    (folder / "board").mkdir(parents=True)
    for part in start.parent.glob(start.stem + ".kicad_*"):
        shutil.copy2(part, folder / "board" / part.name)
    adapter = repo_root() / "adapters" / "mcp" / "run.sh"
    # No save_board: the arms keep the tools they were measured with (L1-T2).
    arguments = ["--board-root", str(folder / "board"), "--tools", arm, "--no-save"]
    arguments += ["--journal-out", str(folder / "journal.jsonl")]
    (folder / "mcp.json").write_text(
        json.dumps({"mcpServers": {"perfboard": {"command": str(adapter), "args": arguments}}}, indent=1)
    )
    text = settings.prompt(board, arm)
    (folder / "prompt.txt").write_text(text + "\n")
    command = [
        "claude", "-p", text,
        "--model", settings.MODEL,
        "--output-format", "stream-json", "--verbose",
        "--tools", "",  # no built-in tools: only perfboard's
        "--strict-mcp-config", "--mcp-config", str(folder / "mcp.json"),
        "--allowedTools", "mcp__perfboard",
        "--setting-sources", "",  # no user, project or local settings (hooks, plugins, permissions)
        "--disable-slash-commands",  # no skills or commands
        "--max-budget-usd", f"{board.budget_usd:g}",
        "--no-session-persistence",
    ]  # fmt: skip
    code = code_version()
    workdir = Path(tempfile.mkdtemp(prefix="perfboard-h2h-"))  # outside any repo: nothing for Claude to find
    started = time.monotonic()
    try:
        with (folder / "transcript.jsonl").open("wb") as out, (folder / "claude.err").open("wb") as err:
            child = subprocess.Popen(
                command, cwd=workdir, env=clean_environment(board.time_limit_s), stdin=subprocess.DEVNULL,
                stdout=out, stderr=err, start_new_session=True,
            )  # fmt: skip
            stopped_by_time, engines, ended = _watch(
                child, folder / "board", board.time_limit_s + settings.GRACE_S
            )
            _stop_everything(child, engines)
    finally:
        shutil.rmtree(workdir, ignore_errors=True)
    facts = read_transcript(folder / "transcript.jsonl")
    facts.update(
        board=board.key,
        arm=arm,
        run=number,
        model=settings.MODEL,
        wall_s=round(ended - started, 1),
        stopped_by_time=stopped_by_time,
        exit_code=child.returncode,
        code=code,
    )
    (folder / "run.json").write_text(json.dumps(facts, indent=1))
    if facts["refused"]:
        aside = set_aside(folder)
        raise RunRefusedError(
            f"{folder.name}: Claude Code ended it before any work: {facts['refused']} ({aside})"
        )
    return folder


def set_aside(folder: Path) -> Path:
    """A refused run's folder, moved to <series>/refused/<name>.<k> (k counts up), out of the table's way."""
    aside = folder.parent / "refused"
    aside.mkdir(exist_ok=True)
    number = 1
    while (aside / f"{folder.name}.{number}").exists():
        number += 1
    return folder.rename(aside / f"{folder.name}.{number}")


def _processes() -> list[tuple[int, str, str]]:
    """Every process we may look at: its ID, command line and working folder (Linux /proc)."""
    found = []
    for entry in Path("/proc").iterdir():
        if not entry.name.isdigit():
            continue
        try:
            command = (entry / "cmdline").read_bytes().replace(b"\0", b" ").decode(errors="replace")
            found.append((int(entry.name), command, os.readlink(entry / "cwd")))
        except OSError:
            continue  # gone, or not ours
    return found


def _engines_for(board_folder: Path) -> set[int]:
    """The engines serving this run's board folder (the adapter starts one with --board-root <folder>)."""
    marker = f"--board-root {board_folder.resolve()}"
    return {pid for pid, command, _ in _processes() if "perfboard-engine" in command and marker in command}


def _watch(
    child: subprocess.Popen[bytes], board_folder: Path, limit_s: float
) -> tuple[bool, set[int], float]:
    """Waits for the run to end, at most `limit_s`; notes every engine it started. Returns whether the time
    limit stopped it, those engines, and when Claude ended (or the limit came: time.monotonic)."""
    deadline = time.monotonic() + limit_s
    engines: set[int] = set()
    while True:
        engines |= _engines_for(board_folder)
        try:
            child.wait(timeout=min(_WATCH_EVERY_S, max(0.0, deadline - time.monotonic())))
            return False, engines, time.monotonic()
        except subprocess.TimeoutExpired:
            if time.monotonic() >= deadline:
                return True, engines, time.monotonic()


def _stop_everything(child: subprocess.Popen[bytes], engines: set[int]) -> None:
    """Nothing of the run left running: Claude (SIGINT first, so it may still write its result), its process
    group (the adapter and its engine), and any Freerouting those engines started, which runs in its own
    group and would otherwise slow the next run."""
    if child.poll() is None:
        child.send_signal(signal.SIGINT)
        with contextlib.suppress(subprocess.TimeoutExpired):
            child.wait(timeout=30)
    for sig in (signal.SIGTERM, signal.SIGKILL):
        try:
            os.killpg(child.pid, sig)
        except ProcessLookupError:
            break
        try:
            child.wait(timeout=15)
            break
        except subprocess.TimeoutExpired:
            continue
    jobs = [f"/route-jobs/{pid}/" for pid in engines]  # Freerouting runs in its engine's job folder
    for _ in range(30):
        left = {  # an engine's ID only while it is still that engine (IDs are reused)
            pid
            for pid, command, cwd in _processes()
            if (pid in engines and "perfboard-engine" in command) or any(job in cwd + "/" for job in jobs)
        }
        if not left:
            return
        for pid in left:
            with contextlib.suppress(ProcessLookupError):
                os.kill(pid, signal.SIGKILL)
        time.sleep(1.0)


def _note_call(block: dict[str, Any], searches: list[dict[str, Any]], playbook: list[str]) -> None:
    """What SK-T10 needs from a tool call: each placement search's lists, each playbook section read."""
    arguments = block.get("input") or {}
    if block.get("name") == f"{_OUR_TOOLS}place_parts":
        searches.append({key: arguments.get(key) or [] for key in ("fixed", "movable")})
    elif block.get("name") == f"{_OUR_TOOLS}layout_playbook":
        playbook.append(arguments.get("section") or "(the index)")


def read_transcript(path: Path) -> dict[str, Any]:
    """What `claude -p`'s stream-json says about a run: what Claude Code loaded, the tools it called (any not
    perfboard's is flagged), and the final result's cost, tokens, turns and how it ended. A run stopped from
    outside has no result: its tokens are then added up from the messages (each message once) and its cost is
    unknown. A run that ended with an error before any tool call or output is "refused" (its final text says
    why: B176)."""
    calls: Counter[str] = Counter()
    searches: list[dict[str, Any]] = []
    playbook: list[str] = []
    usage_by_message: dict[str, dict[str, Any]] = {}
    result: dict[str, Any] | None = None
    loaded: dict[str, Any] = {}
    for line in path.read_text(errors="replace").splitlines():
        try:
            event = json.loads(line)
        except json.JSONDecodeError:
            continue
        if event.get("type") == "system" and event.get("subtype") == "init":
            keys = ("claude_code_version", "model", "tools", "cwd", "memory_paths", "apiKeySource", "skills")
            loaded = {key: event.get(key) for key in keys}
            loaded["plugins"] = [plugin.get("name") for plugin in event.get("plugins") or []]
        elif event.get("type") == "assistant":
            message = event.get("message", {})
            for block in message.get("content", []):
                if block.get("type") == "tool_use":
                    calls[block.get("name", "?")] += 1
                    _note_call(block, searches, playbook)
            if message.get("id") and message.get("usage"):
                usage_by_message[message["id"]] = message["usage"]
        elif event.get("type") == "result":
            result = event
    usage = (result or {}).get("usage") or _sum_usage(usage_by_message.values())
    did_nothing = not calls and not int(usage.get("output_tokens") or 0)
    is_refused = result is not None and bool(result.get("is_error")) and did_nothing
    return {
        "tool_calls": dict(sorted(calls.items())),
        "searches": searches,
        "playbook_read": playbook,
        "other_tools": sorted(name for name in calls if not name.startswith(_OUR_TOOLS)),
        "ended": (result or {}).get("subtype", "no result (stopped from outside)"),
        "is_error": bool((result or {}).get("is_error", result is None)),
        "num_turns": (result or {}).get("num_turns"),
        "cost_usd": (result or {}).get("total_cost_usd"),
        "tokens": {key: int(usage.get(key) or 0) for key in _TOKEN_KEYS},
        "final_text": (result or {}).get("result", ""),
        "refused": ((result or {}).get("result") or "no reason given") if is_refused else None,
        "claude": loaded,
    }


def _sum_usage(usages: Any) -> dict[str, int]:
    total: Counter[str] = Counter()
    for usage in usages:
        for key in _TOKEN_KEYS:
            total[key] += int(usage.get(key) or 0)
    return dict(total)


def score_run(folder: Path, board: settings.Board) -> dict[str, Any]:
    """The judgement (T17 decision 9), from the run's saved journal: the board rebuilt and scored (our model),
    the copper the AI left, then the placement routed from empty with the same Freerouting settings for both
    arms and a full DRC. Writes score.json. A journal that doesn't replay raises (the run is then not scored,
    never guessed); a judge route the engine refuses is recorded as refused, with no routed numbers. Can be
    run again: the runner's own earlier outputs are removed first."""
    for name in _JUDGE_OUTPUTS:
        for extension in _PROJECT_EXTENSIONS:
            (folder / (name + extension)).unlink(missing_ok=True)
    for name in ("score.json", "score-error.txt", "judge-route.jsonl"):
        (folder / name).unlink(missing_ok=True)
    start = folder / "board" / board.start_name
    final, routed = folder / "final.kicad_pcb", folder / "routed.kicad_pcb"
    replayed = engine_cli.replay(start, folder / "journal.jsonl", final)
    route_file = folder / "judge-route.jsonl"
    route_file.write_text(settings.JUDGE_ROUTE)
    route = next(line for line in engine_cli.run(final, route_file, routed) if "route" in line)
    done = route["route"]
    judged: dict[str, Any] = {"committed": bool(done.get("committed"))}
    if judged["committed"]:
        report = done.get("report", {})
        judged.update(
            connections=report.get("connections"),
            unrouted=report.get("unrouted_after"),
            completion=report.get("completion"),
            routed_length_nm=report.get("routed_length_nm"),
            vias=report.get("via_count"),
            router_ms=route.get("timing", {}).get("router_ms"),
            **_board_facts(engine_cli.hello(routed)),
        )
    else:
        error = done.get("transaction_error") or {}
        judged["refused"] = error.get("code") or "REFUSED"
    score = {
        "placement": replayed["placement"],
        "as_left": _board_facts(engine_cli.hello(final)),
        "judged": judged,
    }
    (folder / "score.json").write_text(json.dumps(score, indent=1))
    return score


def _board_facts(hello: dict[str, Any]) -> dict[str, Any]:
    counts = hello.get("counts", {})
    drc = hello.get("drc", {})
    return {
        "tracks": counts.get("tracks"),
        "board_vias": counts.get("vias"),
        "board_routed_length_nm": counts.get("routed_length_nm"),
        "board_unrouted": hello.get("unrouted_connections"),
        "drc_errors": drc.get("errors"),
        "drc_warnings": drc.get("warnings"),
        "drc_by_type": {k: v for k, v in sorted(drc.get("by_type", {}).items()) if k not in _LIBRARY_CHECKS},
    }
