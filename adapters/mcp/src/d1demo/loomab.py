"""The time ratio of kept Loom engines (M7b-T13): each engine routes the same placements in turns, and one
table shows only ratios. The rule: "The count-run rule", point 3, and "T13 rule", part B, in
docs/plan/milestones/M7b-loom-stage1.md.

    scripts/loom-ab.sh --label <name> --base <kept label> --engines <kept label>[,<kept label>...]
                       --boards multichannel[,one-air-max] [--placements control,1,2,3] [--rounds 3]
                       [--busy-ok]

- An engine is a kept copy, build/Release/kept/<label>/perfboard-engine (under build/Release/, where KiCad
  finds its settings files). The base is the engine the others are measured against (Loom 1.0: `1.0`).
- Order: for each round, for each placement, every engine once, one route at a time, nothing in parallel.
  The order turns by one each round (round 1: the base, A, B; round 2: A, B, the base; round 3: B, the
  base, A; ...), so warming up favours none. A ratio is still against the base of the same round.
- Before the first route the 1-minute load must be under 1.0, and no other heavy work may be alive (another
  perfboard engine, ninja, cc1plus, ctest, clang-tidy, java (Freerouting), or a `loom-count` or count sheet
  run; one look at /proc, no waiting), or the program refuses (`--busy-ok`: it goes on, and the table says
  "busy: not a result").
- How an engine is driven: `perfboard-engine run <board> <requests.jsonl>`, the way the earlier A/B runs
  were (build/m7b-t5/ab.sh), because that works for Loom 1.0 and for newer engines alike. Loom 1.0 does not
  know the newer switches (`loom_fallback`, `--loom-cross-check`), so no engine is given one: the route job
  names no fallback (the engine's default holds: off since M7b's Q18 a, and Loom 1.0 has none), and the
  program has no `--loom-cross-check`, `--loom-trace` or `--count-time-limits`. A run that says its fallback
  was on is a problem the table names.
- A placement is the engineer's (`control`: the board's own placement, its tracks cleared by the job) or one
  of our seeds, made as the count sheet makes it: the board's placement job with `"seed": N` and the 1 mm gap
  (boards.GAP_NM) put in. The placement step is not timed. The timed step is the route job's whole step: the
  `timing.ms` of the route line, which is the ApplyResult's duration, the number the count sheet shows as
  "Step" (cycle.route_record).
- The placement's HPWL stands in for a digest of the placement: the placement report has no digest, so
  rounds and engines given the same seed are checked to have the same HPWL (a different placement would
  almost surely give another HPWL).
- The held-out rows are refused (boards.HELD_OUT_SEEDS, through the count sheet's plan).

Output: build/loom-ab/<label>/ with runs.jsonl (one line per route, seconds in it), ratios.md (ratios only,
never seconds), made.json, requests/ (the request files) and raw/ (every route's engine output). Seconds
printed on the console say "(not a result)".
Exit codes: 0 all routes done, 1 a route failed, 2 refused, 130 stopped by the user.
"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import statistics
import subprocess
import sys
from collections.abc import Iterable
from pathlib import Path
from typing import Any

from d1demo.boards import BAR_BOARDS, GAP_NM, DemoBoard
from d1demo.countsheet import DEFAULT_PLACEMENTS, Placement, RefusedError, parse_placements, plan
from d1demo.cycle import merged, request_bodies
from d1demo.demo import now_utc, provenance
from perfboard_mcp.engine import repo_root

OUT_DIR = repo_root() / "build" / "loom-ab"
RELEASE = repo_root() / "build" / "Release"
DEFAULT_ROUNDS = 3
QUIET_LOAD = 1.0  # the 1-minute load must be under this before the first route (the T13 rule, point 7)
# The route job's time budget: the same as the earlier A/B request files (One-Air-Max's).
BUDGET_MS = 3_600_000
_LABEL = re.compile(r"[A-Za-z0-9_-][A-Za-z0-9._-]*")
# Heavy work that must not run beside a timing run: by program name (/proc/<pid>/comm, which the kernel cuts
# to 15 characters, so "perfboard-engine" is "perfboard-engin"), and by a word in the command line.
BUSY_PROGRAMS = ("ninja", "cc1plus", "ctest", "clang-tidy", "java")
BUSY_PROGRAM_PREFIX = "perfboard-engin"
BUSY_WORDS = ("loom-count", "countsheet")


# --- the engines ---


def engine_path(label: str, release: Path = RELEASE) -> Path:
    """The kept engine `label`: release/kept/<label>/perfboard-engine. RefusedError if the label is not a
    plain name, or the program is not there, or (through a link) not under `release`."""
    if not _LABEL.fullmatch(label):
        raise RefusedError(f"engine `{label}`: a kept label is letters, digits, - _ and . (not first)")
    path = release / "kept" / label / "perfboard-engine"
    if not path.is_file():
        raise RefusedError(
            f"no kept engine at {path}: keep a copy of the engine in build/Release/kept/{label}/"
        )
    real = path.resolve()
    if not real.is_relative_to(release.resolve()):
        raise RefusedError(
            f"engine `{label}` is {real}, outside {release}/ (KiCad finds its settings files there)"
        )
    return real


def load_now(path: Path = Path("/proc/loadavg")) -> float:
    """The machine's 1-minute load."""
    return float(path.read_text().split()[0])


def busy_names(processes: Iterable[tuple[int, str, str]], me: int) -> list[str]:
    """Of `processes` (pid, program name, command line), the heavy work a timing run must not share the
    machine with, as "name (pid N)": BUSY_PROGRAMS, any perfboard engine, and a command line holding one of
    BUSY_WORDS. Process `me` (this program) never counts."""
    found: list[str] = []
    for pid, name, command in processes:
        if pid == me:
            continue
        word = next((w for w in BUSY_WORDS if w in command), None)
        if name in BUSY_PROGRAMS or name.startswith(BUSY_PROGRAM_PREFIX):
            found.append(f"{name} (pid {pid})")
        elif word is not None:
            found.append(f"{word} (pid {pid})")
    return found


def processes_now(proc: Path = Path("/proc")) -> list[tuple[int, str, str]]:
    """Every process alive now, read once from /proc: pid, program name, command line (arguments joined
    by spaces). A process that ends while it is read is left out."""
    found: list[tuple[int, str, str]] = []
    for entry in proc.iterdir():
        if not entry.name.isdigit():
            continue
        try:
            name = (entry / "comm").read_text().strip()
            command = (entry / "cmdline").read_bytes().replace(b"\0", b" ").decode(errors="replace")
        except OSError:
            continue
        found.append((int(entry.name), name, command.strip()))
    return found


def engine_order(base: str, engines: list[str], rnd: int) -> list[str]:
    """The order the engines route in round `rnd` (from 1): the base and the engines, turned by one each
    round, so each one goes first in turn."""
    names = [base, *engines]
    turn = (rnd - 1) % len(names)
    return names[turn:] + names[:turn]


# --- the requests ---


def route_line() -> dict[str, Any]:
    """The route job's line: Loom, from an empty board, no switch the engine may not know."""
    return {
        "route": {"intent": "loom", "router": "loom", "clear_existing": True, "time_budget_ms": BUDGET_MS}
    }


def request_lines(board: DemoBoard, placement: Placement) -> tuple[Path, list[dict[str, Any]]]:
    """The board file to open and the request lines (for `perfboard-engine run`) of one placement: for the
    engineer's, only the route; for a seed, the board's setup, its placement job with the seed and
    boards.GAP_NM put in, then the route. This is the job the count sheet makes over gRPC
    (cycle.run_cycle)."""
    if placement.seed is None:
        return board.reference, [route_line()]
    lines: list[dict[str, Any]] = []
    if board.setup_requests is not None:
        lines += [{"apply": body} for body in request_bodies(board.setup_requests, "apply")]
    (body,) = request_bodies(board.job_requests, "optimize_placement")
    job = merged(merged(body, {"gap_nm": GAP_NM}), {"seed": placement.seed})
    lines.append({"optimize_placement": job})
    lines.append(route_line())
    return board.start, lines


# --- one route ---


def read_output(text: str) -> dict[str, Any]:
    """One engine run's output (the JSON lines of `perfboard-engine run`) as a record: `step_s`, `left`,
    `vias`, `tracks_sha256`, the placement's HPWL (if a placement ran), and the flags the table checks. A run
    with no committed route line, or with a placement or setup that did not commit, has `failed` (a
    sentence)."""
    route: dict[str, Any] | None = None
    hpwl: int | None = None
    for line in text.splitlines():
        if not line.startswith("{"):
            continue
        try:
            data = json.loads(line)
        except json.JSONDecodeError:
            continue
        for kind in ("apply", "optimize_placement"):
            body = data.get(kind)
            if isinstance(body, dict) and not body.get("committed", False):
                return {"failed": f"the {kind} step did not commit"}
            if kind == "optimize_placement" and isinstance(body, dict):
                hpwl = body.get("report", {}).get("after", {}).get("hpwl_nm")
        if "route" in data:
            route = data
    if route is None:
        return {"failed": "no route line in the engine's output"}
    body = route["route"]
    if not body.get("committed", False):
        return {"failed": "the route did not commit"}
    report = body.get("report", {})
    router = report.get("router", {})
    metrics = body.get("metrics", {})
    return {
        "step_s": round(float(route["timing"]["ms"]) / 1000.0, 3),
        "left": metrics.get("unrouted_connections", report.get("unrouted_after")),
        "vias": metrics.get("via_count", report.get("via_count")),
        "tracks_sha256": router.get("tracks_sha256", ""),
        "placement_hpwl_nm": hpwl,
        "loom_fallback": bool(router.get("loom_fallback", False)),
        "may_have_hit_time_limit": bool(router.get("may_have_hit_time_limit", False)),
    }


# --- the table ---


def fmt_ratio(value: float | None) -> str:
    return "—" if value is None else f"{value:.3f}"


def _step(runs: list[dict[str, Any]], board: str, placement: str, engine: str, rnd: int) -> float | None:
    for run in runs:
        if (run["board"], run["placement"], run["engine"], run["round"]) == (board, placement, engine, rnd):
            return None if "failed" in run else float(run["step_s"])
    return None


def ratios(
    runs: list[dict[str, Any]], board: str, placement: str, base: str, engine: str, rounds: int
) -> list[float | None]:
    """The engine's step over the base's step in the same round, for rounds 1 to `rounds`; None where either
    run is missing or failed."""
    found: list[float | None] = []
    for rnd in range(1, rounds + 1):
        mine = _step(runs, board, placement, engine, rnd)
        theirs = _step(runs, board, placement, base, rnd)
        found.append(None if mine is None or not theirs else mine / theirs)
    return found


def median_and_spread(values: Iterable[float | None]) -> tuple[float | None, float | None]:
    """The median and the spread (largest minus smallest) of the values that are there; None if none are."""
    have = [v for v in values if v is not None]
    if not have:
        return None, None
    return statistics.median(have), max(have) - min(have)


def problems(runs: list[dict[str, Any]]) -> list[str]:
    """What to look at, by board, placement and engine: a run that failed, rounds that gave other track lists
    or other left or vias counts (a bug: Loom gives the same route for the same binary), a run that may have
    hit a clock limit, a run whose fallback was on, and engines that were given other placements."""
    found: list[str] = []
    keys = list(dict.fromkeys((r["board"], r["placement"], r["engine"]) for r in runs))
    for board, placement, engine in keys:
        mine = [r for r in runs if (r["board"], r["placement"], r["engine"]) == (board, placement, engine)]
        label = f"{board} {placement} {engine}"
        if failed := [r for r in mine if "failed" in r]:
            found.append(f"{label}: round {failed[0]['round']} failed ({failed[0]['failed']})")
        good = [r for r in mine if "failed" not in r]
        if len({r["tracks_sha256"] for r in good}) > 1:
            found.append(f"{label}: the rounds gave different track lists (a bug to report)")
        if len({(r["left"], r["vias"]) for r in good}) > 1:
            found.append(f"{label}: the rounds gave different left or vias counts (a bug to report)")
        if any(r["may_have_hit_time_limit"] for r in good):
            found.append(f"{label}: a clock limit may have fired")
        if any(r["loom_fallback"] for r in good):
            found.append(f"{label}: the fallback was on")
    for board, placement in dict.fromkeys((r["board"], r["placement"]) for r in runs):
        hpwl = {
            r["placement_hpwl_nm"]
            for r in runs
            if (r["board"], r["placement"]) == (board, placement)
            and "failed" not in r
            and r["placement_hpwl_nm"] is not None
        }
        if len(hpwl) > 1:
            found.append(f"{board} {placement}: the engines or rounds were not given the same placement")
    return found


def ratio_table(
    runs: list[dict[str, Any]],
    planned: list[tuple[str, Placement]],
    base: str,
    engines: list[str],
    rounds: int,
) -> str:
    """The Markdown table: per board, placement and engine, the ratio of each round, the median and the
    spread. Ratios only."""
    head = ["Board", "Placement", "Engine", *[f"Round {n}" for n in range(1, rounds + 1)], "Median", "Spread"]
    rows = ["| " + " | ".join(head) + " |", "|" + "|".join("---" for _ in head) + "|"]
    for board, placement in planned:
        for engine in engines:
            each = ratios(runs, board, placement.name, base, engine, rounds)
            median, spread = median_and_spread(each)
            cells = [board, placement.name, f"`{engine}`", *map(fmt_ratio, each)]
            cells += [f"**{fmt_ratio(median)}**", fmt_ratio(spread)]
            rows.append("| " + " | ".join(cells) + " |")
    return "\n".join(rows) + "\n"


def ratios_md(
    label: str,
    made: dict[str, Any],
    planned: list[tuple[str, Placement]],
    runs: list[dict[str, Any]],
    base: str,
    engines: list[str],
    rounds: int,
) -> str:
    """The whole ratios.md: what it is, the busy mark, the Check line, the table. No seconds anywhere."""
    done = sum(1 for r in runs if "failed" not in r)
    want = rounds * len(planned) * (1 + len(engines))
    lines = [f"# Loom A/B: {label}", ""]
    if made["busy_ok"]:
        busy = ", ".join(made.get("busy_at_start", [])) or "no other heavy work"
        lines += [
            f"**busy: not a result** (started with --busy-ok at load {made['load_at_start']:.2f}; {busy})",
            "",
        ]
    lines += [
        f"Made {made['started_utc']}, commit `{made['engine_commit']}`. Base `{base}`; engines "
        + ", ".join(f"`{e}`" for e in engines)
        + f". {rounds} round(s); {done} of {want} routes done. Each engine is a kept copy "
        "(binary sha256 in made.json).",
        "",
        "Each cell is the engine's route step over the base's route step in the same round (below 1 is "
        "faster than the base). Median is over the rounds; spread is the largest ratio minus the smallest. "
        "The fallback is off and no cross-check, trace or time-limit count runs. Ratios only: the seconds "
        "are in runs.jsonl and are never a result (the count-run rule, point 3).",
        "",
    ]
    if found := problems(runs):
        lines += ["**Check:** " + "; ".join(found) + ".", ""]
    lines.append(ratio_table(runs, planned, base, engines, rounds))
    return "\n".join(lines)


# --- the run ---


def _sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for block in iter(lambda: stream.read(1 << 20), b""):
            digest.update(block)
    return digest.hexdigest()


def _route(binary: Path, board_file: Path, requests: Path, raw: Path) -> dict[str, Any]:
    """Runs one route in a fresh engine process; the engine's output is kept in `raw` (and `raw`.err)."""
    with raw.open("w") as out, raw.with_suffix(".err").open("w") as err:
        process = subprocess.Popen(
            [str(binary), "run", str(board_file), str(requests)],
            stdout=out,
            stderr=err,
            cwd=repo_root(),
        )
        try:
            code = process.wait()
        except BaseException:
            process.terminate()
            process.wait()
            raise
    record = read_output(raw.read_text())
    if code != 0 or "failed" in record:
        record["engine_exit_code"] = code
    return record


def run_ab(
    label: str,
    planned: list[tuple[str, Placement]],
    base: str,
    engines: list[str],
    rounds: int,
    busy_ok: bool,
) -> int:
    """Routes every placement in turns and writes the files. The exit code."""
    binaries = {name: engine_path(name) for name in [base, *engines]}
    load = load_now()
    busy = busy_names(processes_now(), os.getpid())
    if (load >= QUIET_LOAD or busy) and not busy_ok:
        why = f"the 1-minute load is {load:.2f}, not under {QUIET_LOAD}" if load >= QUIET_LOAD else ""
        if busy:
            why += ("; " if why else "") + "other heavy work is running: " + ", ".join(busy)
        print(
            f"loom-ab: refused: {why} (--busy-ok tries the script out; its output is not a result)",
            file=sys.stderr,
        )
        return 2
    folder = OUT_DIR / label
    if (folder / "runs.jsonl").exists():
        print(f"loom-ab: build/loom-ab/{label}/ already has a run; pick another --label", file=sys.stderr)
        return 2
    (folder / "requests").mkdir(parents=True, exist_ok=True)
    (folder / "raw").mkdir(exist_ok=True)
    jobs: dict[tuple[str, str], tuple[Path, Path]] = {}
    for key, placement in planned:
        board_file, lines = request_lines(BAR_BOARDS[key], placement)
        requests = folder / "requests" / f"{key}-{placement.name.replace(' ', '')}.jsonl"
        requests.write_text("".join(json.dumps(line) + "\n" for line in lines))
        jobs[(key, placement.name)] = (board_file, requests)
    checkout = provenance()
    made: dict[str, Any] = {
        "label": label,
        "started_utc": now_utc(),
        "engine_commit": checkout["engine_commit"],
        "machine": checkout["machine"],
        "base": base,
        "engines": engines,
        "rounds": rounds,
        "busy_ok": busy_ok,
        "load_at_start": load,
        "busy_at_start": busy,
        "binaries": {n: {"path": str(p), "sha256": _sha256(p)} for n, p in binaries.items()},
    }
    (folder / "made.json").write_text(json.dumps(made, indent=2) + "\n")
    runs: list[dict[str, Any]] = []
    runs_path, ratios_path = folder / "runs.jsonl", folder / "ratios.md"
    runs_path.write_text("")
    total = rounds * len(planned) * (1 + len(engines))
    print(
        f"loom-ab {label}: base {base}, engines {', '.join(engines)}; {total} routes, one at a time",
        flush=True,
    )
    if busy_ok and (load >= QUIET_LOAD or busy):
        print(
            f"loom-ab: busy: not a result (load {load:.2f}; {', '.join(busy) or 'nothing else'})", flush=True
        )
    try:
        for rnd in range(1, rounds + 1):
            for key, placement in planned:
                board_file, requests = jobs[(key, placement.name)]
                for name in engine_order(base, engines, rnd):
                    now = load_now()
                    raw = folder / "raw" / f"r{rnd}-{key}-{placement.name.replace(' ', '')}-{name}.out"
                    record = {
                        "round": rnd,
                        "board": key,
                        "placement": placement.name,
                        "engine": name,
                        "load1": now,
                        **_route(binaries[name], board_file, requests, raw),
                    }
                    runs.append(record)
                    with runs_path.open("a") as out:
                        out.write(json.dumps(record) + "\n")
                    ratios_path.write_text(ratios_md(label, made, planned, runs, base, engines, rounds))
                    said = (
                        f"FAILED ({record['failed']})"
                        if "failed" in record
                        else f"{record['step_s']:.1f} s (not a result), left {record['left']}, "
                        f"vias {record['vias']}, track list {record['tracks_sha256'][:8]}"
                    )
                    print(
                        f"[{len(runs)}/{total}] round {rnd} {key} {placement.name} {name}: {said} "
                        f"(load {now:.2f})",
                        flush=True,
                    )
    except KeyboardInterrupt:
        print("loom-ab: stopped; the files hold the routes done so far", file=sys.stderr)
        return 130
    print(ratios_path.read_text(), end="")
    return 1 if any("failed" in r for r in runs) else 0


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="loom-ab", description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter
    )
    parser.add_argument("--label", required=True, help="the output folder: build/loom-ab/<label>/")
    parser.add_argument(
        "--base", required=True, metavar="KEPT", help="the engine the others are measured against"
    )
    parser.add_argument("--engines", required=True, metavar="KEPT[,KEPT...]", help="the engines to measure")
    parser.add_argument("--boards", required=True, help="comma-separated board keys")
    parser.add_argument("--placements", default=DEFAULT_PLACEMENTS, help=f"default {DEFAULT_PLACEMENTS}")
    parser.add_argument("--rounds", type=int, default=DEFAULT_ROUNDS, help=f"default {DEFAULT_ROUNDS}")
    parser.add_argument("--busy-ok", action="store_true", help="skip the load check (not a result)")
    args = parser.parse_args(argv)
    if not _LABEL.fullmatch(args.label):
        parser.error("--label is letters, digits, - _ and . (not first)")
    if args.rounds < 1:
        parser.error("--rounds is at least 1")
    engines = [e.strip() for e in args.engines.split(",") if e.strip()]
    if not engines or len(set(engines)) != len(engines) or args.base in engines:
        parser.error("--engines: one or more different kept labels, none of them the base")
    try:
        for name in [args.base, *engines]:
            engine_path(name)
        boards = [key.strip() for key in args.boards.split(",")]
        planned = plan(BAR_BOARDS, boards, parse_placements(args.placements))
    except RefusedError as error:
        print(f"loom-ab: refused: {error}", file=sys.stderr)
        return 2
    if not planned:
        parser.error("nothing to route")
    return run_ab(args.label, planned, args.base, engines, args.rounds, args.busy_ok)


if __name__ == "__main__":
    sys.exit(main())
