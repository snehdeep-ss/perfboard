#!/usr/bin/env python3
"""M5's timing rule (B29; docs/plan/milestones/M5-fast-checks.md, "The machine"): was this machine quiet during a timed run?

    python3 -I scripts/timing-rule.py start <perfboard-bench> <state.json>     before the run
    python3 -I scripts/timing-rule.py end <state.json>                         after it; prints one line

The state file then holds three blocks for a report:
    machine      CPU, threads, kernel
    yardsticks   two fixed measurements, at the start and the end, and the day's first quiet run of this binary to compare
                 them with: the model's one-part score rate on cm5 (one thread) and a warm full DRC of One-Air-Max (all threads)
    quiet        the load at the start and the end, busy programs seen, and `disturbed` with the reasons

Quiet means: a 1-minute load of at most 1.0 at the start and the end, no build, router, other bench or `claude -p` running at any
moment of the run, and both yardsticks within 10 % of the day's first quiet run. A disturbed run can't pass an exit check. Idle
sessions are fine. While the run goes, a small watcher looks every 5 s for busy programs that aren't the run's own.
"""

import datetime
import hashlib
import json
import os
import platform
import re
import signal
import subprocess
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CM5 = ROOT / "third_party/kicad/demos/cm5_minima/CM5_MINIMA_3.kicad_pcb"
ONE_AIR_MAX = ROOT / "third_party/kicad/demos/openair-max/One-Air-Max.kicad_pcb"
MAX_LOAD = 1.0
MAX_YARDSTICK_DRIFT = 0.10
# A build just before a run, or the run's own last steps, leave the load a little high, so wait for it to fall before judging.
SETTLE_WAIT_S = 90
WATCH_EVERY_S = 5
# `comm` names, which ps cuts to 15 characters.
# M5-T7b: also perfboard-scoped-drc-check and perfboard-engine (a judged run or a Loom route beside a timing). A
# timed run's own processes are left out by the watcher (its own process tree).
BUSY_NAMES = {
    "ninja", "cc1plus", "java", "freerouting", "perfboard-bench", "perfboard-api-b", "perfboard-scope", "perfboard-engin",
}
CLAUDE_PRINT = re.compile(r"^(\S*/)?claude\s(.*\s)?(-p|--print)(\s|$)")


def load_now() -> float:
    return float(Path("/proc/loadavg").read_text().split()[0])


def settle() -> int:
    waited = 0
    while load_now() > MAX_LOAD and waited < SETTLE_WAIT_S:
        time.sleep(WATCH_EVERY_S)
        waited += WATCH_EVERY_S
    return waited


def busy_programs(own_run: int | None = None) -> list[str]:
    """Busy programs now, leaving out the given process and everything under it."""
    listing = subprocess.run(["ps", "-ww", "-eo", "pid=,ppid=,comm=,args="], capture_output=True, text=True, check=True).stdout
    processes = []
    parents = {}
    for line in listing.splitlines():
        fields = line.split(None, 3)
        if len(fields) == 4:
            pid, ppid, comm, args = int(fields[0]), int(fields[1]), fields[2], fields[3]
            parents[pid] = ppid
            processes.append((pid, comm, args))

    def is_own(pid: int) -> bool:
        while own_run is not None and pid > 1:
            if pid == own_run:
                return True
            pid = parents.get(pid, 0)
        return False

    seen = set()
    for pid, comm, args in processes:
        if is_own(pid):
            continue
        if comm in BUSY_NAMES:
            seen.add(comm)
        elif CLAUDE_PRINT.search(args):
            seen.add("claude -p")
    return sorted(seen)


def yardsticks(bench: str) -> dict[str, float] | None:
    """The two fixed measurements, or None if either failed."""
    model = subprocess.run([bench, str(CM5), "--model"], capture_output=True, text=True, check=False)
    drc = subprocess.run(
        [bench, str(ONE_AIR_MAX), "--runs", "5", "--warmup", "1", "--edits", "0"], capture_output=True, text=True, check=False
    )
    if model.returncode != 0 or drc.returncode != 0:
        return None
    return {
        "cm5_one_part_scores_per_s": json.loads(model.stdout)["model"]["one_part_scores_per_s"],
        "one_air_max_full_drc_ms": json.loads(drc.stdout)["steps"]["drc_full"]["median_ms"],
    }


def baseline_path(bench: str) -> Path:
    day = datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%d")
    digest = hashlib.sha256(Path(bench).read_bytes()).hexdigest()[:12]
    return ROOT / "build/bench/yardsticks" / f"{day}-{digest}.json"


def drifted(measured: dict[str, float], baseline: dict[str, float]) -> list[str]:
    reasons = []
    for name, value in measured.items():
        drift = value / baseline[name] - 1
        if abs(drift) > MAX_YARDSTICK_DRIFT:
            reasons.append(f"{name} {drift * 100:+.1f} % from the day's first quiet run")
    return reasons


def cpu_name() -> str:
    for line in Path("/proc/cpuinfo").read_text().splitlines():
        if line.startswith("model name"):
            return line.split(":", 1)[1].strip()
    return "unknown"


def start(bench: str, state_path: Path) -> None:
    run = os.getppid()
    waited = settle()
    load = load_now()
    busy = busy_programs()
    watcher = subprocess.Popen(
        [sys.executable, "-I", __file__, "watch", str(state_path) + ".watch", str(run)],
        stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True,
    )
    state = {
        "machine": {"cpu": cpu_name(), "threads": os.cpu_count(), "kernel": platform.release()},
        "quiet": {"load_start": load, "start_waited_s": waited, "busy_start": busy},
        "yardsticks": {"start": yardsticks(bench)},
        "watcher": watcher.pid,
        "bench": bench,
    }
    state_path.write_text(json.dumps(state, indent=2))


def watch(path: Path, run: int) -> None:
    """Note every busy program that isn't the run's own, until told to stop or the run has gone."""
    seen = set()
    while True:
        try:
            os.kill(run, 0)
        except OSError:
            return
        seen.update(busy_programs(own_run=run))
        path.write_text(json.dumps(sorted(seen)))
        time.sleep(WATCH_EVERY_S)


def end(state_path: Path) -> None:
    state = json.loads(state_path.read_text())
    quiet, sticks = state["quiet"], state["yardsticks"]
    bench = state.pop("bench")
    try:
        os.kill(state.pop("watcher"), signal.SIGTERM)
    except OSError:
        pass
    watch_path = Path(str(state_path) + ".watch")
    quiet["busy_during"] = json.loads(watch_path.read_text()) if watch_path.exists() else []
    watch_path.unlink(missing_ok=True)

    # What was running when the run ended, before any wait can hide it.
    quiet["load_at_finish"] = load_now()
    quiet["busy_at_finish"] = busy_programs()
    waited = settle()
    quiet.update(load_end=load_now(), end_waited_s=waited, busy_end=busy_programs())
    sticks["end"] = yardsticks(bench)

    reasons = []
    if quiet["load_start"] > MAX_LOAD:
        reasons.append(f"load {quiet['load_start']:.2f} at the start")
    if quiet["load_end"] > MAX_LOAD:
        reasons.append(f"load {quiet['load_end']:.2f} at the end")
    seen = quiet["busy_start"] + quiet["busy_during"] + quiet["busy_at_finish"] + quiet["busy_end"]
    reasons += [f"{program} running" for program in sorted(set(seen))]

    if sticks["start"] is None or sticks["end"] is None:
        reasons.append("a yardstick failed")
    else:
        path = baseline_path(bench)
        is_first = not path.exists()
        baseline = sticks["start"] if is_first else json.loads(path.read_text())
        sticks["baseline"] = baseline
        reasons += drifted(sticks["start"], baseline) + drifted(sticks["end"], baseline)
        if is_first and not reasons:
            # The day's first quiet run of this binary sets what the later ones are compared with.
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(json.dumps(baseline, indent=2))

    quiet.update(disturbed=bool(reasons), why=reasons)
    state_path.write_text(json.dumps(state, indent=2))
    print("machine: quiet" if not reasons else "machine: DISTURBED, so these timings can't pass an exit check: " + "; ".join(reasons))


def main() -> None:
    if len(sys.argv) == 4 and sys.argv[1] == "start":
        start(sys.argv[2], Path(sys.argv[3]))
    elif len(sys.argv) == 3 and sys.argv[1] == "end":
        end(Path(sys.argv[2]))
    elif len(sys.argv) == 4 and sys.argv[1] == "watch":
        watch(Path(sys.argv[2]), int(sys.argv[3]))
    else:
        sys.exit(__doc__)


if __name__ == "__main__":
    main()
