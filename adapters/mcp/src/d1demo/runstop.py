"""A stop for each run of the launch board bar (L1-T8b, BACKLOG B605; the L1 plan's exit check 2a).

In the bar's first run one engine sat in a hung route for 2 h 30 min and held the whole bar (BACKLOG B601).
Now each run has a time limit. A run that passes it is stopped, written down as "hung" (never as "failed" or
"not run"), and the bar goes on with the next one.

How a run is stopped:
1. the engine's process group gets SIGTERM, and, if it is still there after `TERM_WAIT_S`, SIGKILL (the engine
   ignores SIGTERM while a call into KiCad hangs, B601); SIGKILL goes to the whole group in any case, so no
   child of the engine is left;
2. the work that waits on the dead engine ends by itself (its gRPC call fails with UNAVAILABLE); if it is
   still there after `UNWIND_S`, it is cancelled.
The engine is started in a process group of its own (`start_new_session`), so a stop never reaches the bar.
"""

from __future__ import annotations

import asyncio
import contextlib
import os
import signal
import subprocess
import time
from collections.abc import Awaitable, Callable, Sequence
from dataclasses import dataclass
from pathlib import Path

# How long an engine has to leave after SIGTERM before SIGKILL (as EngineProcess.stop does).
TERM_WAIT_S = 10.0
# How long a program has to end after SIGKILL before the stop gives up on it (a process in uninterruptible
# I/O never ends) and says so.
KILL_WAIT_S = 30.0
# How long the work waiting on a stopped engine has to end by itself before it is cancelled.
UNWIND_S = 15.0
# How long a registered kill may take in all (a container's stop and removal, then the process group).
KILL_LIMIT_S = 120.0
_POLL_S = 0.05


class StoppableProcess:
    """A program started in a process group of its own, its output in a log file. `stop` ends the group."""

    def __init__(self, command: Sequence[str], log_path: Path, cwd: Path | None = None) -> None:
        self._log_path = log_path
        self._stopped = False
        with log_path.open("wb") as log:
            self._process = subprocess.Popen(
                list(command),
                stdin=subprocess.DEVNULL,
                stdout=log,
                stderr=subprocess.STDOUT,
                start_new_session=True,
                cwd=cwd,
            )

    @property
    def pid(self) -> int:
        return self._process.pid

    def is_running(self) -> bool:
        return self._process.poll() is None

    def returncode(self) -> int | None:
        """The exit code, or None while the program runs (a stop gives a negative number: the signal)."""
        return self._process.poll()

    def log_tail(self, lines: int = 20) -> str:
        """The last lines of the program's output, joined with " | " (empty if there is no log)."""
        try:
            text = self._log_path.read_text(errors="replace")
        except OSError:
            return ""
        return " | ".join(text.strip().splitlines()[-lines:])

    def _signal_group(self, sig: signal.Signals) -> None:
        with contextlib.suppress(ProcessLookupError, PermissionError):  # nobody of the group is left
            os.killpg(self._process.pid, sig)

    def _group_has_members(self) -> bool:
        """Whether any process is still in the program's group (from /proc; True where there is no /proc)."""
        try:
            entries = [name for name in os.listdir("/proc") if name.isdigit()]
        except OSError:
            return True
        for name in entries:
            try:
                after_name = Path(f"/proc/{name}/stat").read_text().rsplit(")", 1)[1].split()
            except (OSError, IndexError):
                continue
            if after_name[2] == str(self._process.pid):  # the group id: the third field after the name
                return True
        return False

    async def stop(self, term_wait_s: float = TERM_WAIT_S, kill_wait_s: float = KILL_WAIT_S) -> str:
        """SIGTERM to the group, SIGKILL after `term_wait_s` if the program is still there, and SIGKILL to
        what is left of the group either way (not when the program was gone before and nobody is left in its
        group: its group id may be another program's by now). Says how it ended: "already gone", "left on
        SIGTERM", "killed (SIGKILL)" or "did not end after SIGKILL" (after `kill_wait_s`: the stop goes on
        without it). Safe to call twice (the second call says "already gone")."""
        if self._stopped:
            return "already gone"
        self._stopped = True
        was_running = self.is_running()
        if not was_running and not self._group_has_members():
            return "already gone"
        if was_running:
            self._signal_group(signal.SIGTERM)
            deadline = time.monotonic() + term_wait_s
            while self.is_running() and time.monotonic() < deadline:
                await asyncio.sleep(_POLL_S)
        ended = "already gone" if not was_running else "left on SIGTERM"
        if self.is_running():
            ended = "killed (SIGKILL)"
        self._signal_group(signal.SIGKILL)  # the whole group, whoever is left in it
        deadline = time.monotonic() + kill_wait_s
        while self.is_running():
            if time.monotonic() > deadline:
                return "did not end after SIGKILL"
            await asyncio.sleep(_POLL_S)
        return ended


class RunStop:
    """One run's stop: the engine's starter registers how to end its engine (`register`); the run's watchdog
    calls `kill` when the time limit passes."""

    def __init__(self) -> None:
        self._kill: Callable[[], Awaitable[str]] | None = None
        self._log: Callable[[], str] = lambda: ""

    def register(self, kill: Callable[[], Awaitable[str]], log: Callable[[], str]) -> None:
        """`kill`: ends the engine and says how; `log`: the engine's last output."""
        self._kill, self._log = kill, log

    async def kill(self) -> str:
        """Ends the engine; says how ("no engine had started" if none had)."""
        return await self._kill() if self._kill is not None else "no engine had started"

    def log_tail(self) -> str:
        return self._log()


@dataclass(frozen=True)
class Hung:
    """A run that passed its limit. `stopped_s`: when the limit fired (seconds from the start); `after_s`:
    when the stop was over (it includes the engine's wait after SIGTERM, up to TERM_WAIT_S, and the kill)."""

    limit_s: float
    stopped_s: float
    after_s: float
    ended: str
    log_tail: str

    def as_record(self) -> dict[str, object]:
        return {
            "limit_s": self.limit_s,
            "stopped_s": self.stopped_s,
            "after_s": self.after_s,
            "engine_ended": self.ended,
            "engine_log_tail": self.log_tail,
        }


class HungError(Exception):
    """`run_limited`'s answer for a run that passed its limit."""

    def __init__(self, hung: Hung) -> None:
        super().__init__(f"hung: stopped after {hung.after_s:.1f} s (limit {hung.limit_s:g} s)")
        self.hung = hung


async def _kill_within(stop: RunStop, kill_limit_s: float) -> str:
    """`stop.kill()`, but never for longer than `kill_limit_s`: a kill that does not return is said so."""
    try:
        return await asyncio.wait_for(stop.kill(), kill_limit_s)
    except TimeoutError:
        return f"the stop did not return within {kill_limit_s:g} s"


async def run_limited[T](
    limit_s: float,
    work: Callable[[], Awaitable[T]],
    stop: RunStop,
    unwind_s: float = UNWIND_S,
    kill_limit_s: float = KILL_LIMIT_S,
) -> T:
    """What `work` gives if it ends within `limit_s`. Otherwise the engine is stopped (`stop.kill`, for at
    most `kill_limit_s`), the work gets `unwind_s` to end on the dead engine (then it is cancelled), and
    HungError says it was hung. An error `work` raises within the limit is raised as it is. If the run
    itself is cancelled (the bar is interrupted), the work is cancelled and waited for, and the engine is
    stopped, before the cancel goes on."""
    started = time.monotonic()
    task = asyncio.ensure_future(work())
    ended_by_itself = False
    try:
        done, _ = await asyncio.wait({task}, timeout=limit_s)
        if done:
            ended_by_itself = True
            return task.result()
        stopped = round(time.monotonic() - started, 1)
        ended = await _kill_within(stop, kill_limit_s)
        after = round(time.monotonic() - started, 1)
        log = stop.log_tail()
        done, _ = await asyncio.wait({task}, timeout=unwind_s)
        if not done:
            task.cancel()
            await asyncio.wait({task}, timeout=unwind_s)
    except BaseException:
        task.cancel()
        with contextlib.suppress(asyncio.CancelledError):
            await asyncio.wait({task}, timeout=unwind_s)
        if not ended_by_itself:
            with contextlib.suppress(asyncio.CancelledError, Exception):
                await _kill_within(stop, kill_limit_s)  # the work's own stop may not have run
        raise
    if task.done() and not task.cancelled():
        task.exception()  # looked at, so asyncio does not warn that nobody did
    raise HungError(Hung(limit_s, stopped, after, ended, log))
