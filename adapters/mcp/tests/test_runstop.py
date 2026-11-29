"""The stop for each run of the launch board bar (L1-T8b, BACKLOG B605): a process group is ended whole, a
program that ignores SIGTERM is killed, and a run past its limit is stopped and said to be hung. Real sleeping
programs, no engine."""

from __future__ import annotations

import asyncio
import os
import time
from pathlib import Path

import pytest
from launch_examples import aio

from d1demo.runstop import HungError, RunStop, StoppableProcess, run_limited
from perfboard_mcp.engine import EngineError


def alive(pid: int) -> bool:
    """Whether a process is running (a zombie is not: it only waits to be reaped)."""
    try:
        state = Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()[0]
    except OSError:
        return False
    return state != "Z"


def wait_until(check: object, seconds: float = 5.0) -> bool:
    """Whether `check()` becomes true within `seconds`."""
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if check():  # type: ignore[operator]
            return True
        time.sleep(0.05)
    return False


def start_with_child(tmp_path: Path, script: str) -> tuple[StoppableProcess, int]:
    """A shell running `script` in a process group of its own, that wrote its child's pid to a file."""
    pid_file = tmp_path / "child.pid"
    process = StoppableProcess(["sh", "-c", script.replace("PIDFILE", str(pid_file))], tmp_path / "out.log")
    assert wait_until(pid_file.exists)
    assert wait_until(lambda: pid_file.read_text().strip() != "")
    return process, int(pid_file.read_text())


def test_the_program_is_in_a_group_of_its_own(tmp_path: Path) -> None:
    process = StoppableProcess(["sleep", "300"], tmp_path / "out.log")
    try:
        assert os.getpgid(process.pid) == process.pid
        assert os.getpgid(process.pid) != os.getpgid(0)
    finally:
        aio(process.stop(term_wait_s=1))


def test_stop_ends_the_whole_group(tmp_path: Path) -> None:
    process, child = start_with_child(tmp_path, "sleep 300 & echo $! > PIDFILE; wait")
    assert alive(process.pid) and alive(child)
    ended = aio(process.stop(term_wait_s=2))
    assert ended == "left on SIGTERM"
    assert not process.is_running()
    assert wait_until(lambda: not alive(child)), "the child of the program was left behind"


def test_stop_kills_a_program_that_ignores_sigterm(tmp_path: Path) -> None:
    # The engine ignores SIGTERM while a call into KiCad hangs (B601): after the wait it must be killed.
    process, child = start_with_child(tmp_path, "trap '' TERM; sleep 300 & echo $! > PIDFILE; wait")
    started = time.monotonic()
    ended = aio(process.stop(term_wait_s=0.5))
    assert ended == "killed (SIGKILL)"
    assert 0.4 < time.monotonic() - started < 4
    assert wait_until(lambda: not alive(process.pid)) and wait_until(lambda: not alive(child))


def test_stop_kills_what_the_leader_left_behind(tmp_path: Path) -> None:
    # The program leaves on SIGTERM but its child ignores it and stays: the group is killed anyway.
    process, child = start_with_child(tmp_path, "(trap '' TERM; sleep 300) & echo $! > PIDFILE; sleep 300")
    aio(process.stop(term_wait_s=1))
    assert wait_until(lambda: not alive(child)), "a child that ignores SIGTERM stayed after the stop"


def test_stop_twice_is_safe(tmp_path: Path) -> None:
    process = StoppableProcess(["sleep", "300"], tmp_path / "out.log")
    assert aio(process.stop(term_wait_s=1)) == "left on SIGTERM"
    assert aio(process.stop(term_wait_s=1)) == "already gone"


def test_the_log_tail_is_the_programs_last_lines(tmp_path: Path) -> None:
    process = StoppableProcess(["sh", "-c", "echo one; echo two; echo three"], tmp_path / "out.log")
    assert wait_until(lambda: not process.is_running())
    assert process.log_tail(2) == "two | three"
    assert process.returncode() == 0


async def _wait_for_death(process: StoppableProcess) -> None:
    """Work that waits on an engine, as a gRPC call does: it fails when the engine is gone."""
    while process.is_running():
        await asyncio.sleep(0.05)
    raise EngineError("UNAVAILABLE", "Stream removed (Socket closed)")


def test_a_run_within_its_limit_gives_its_result(tmp_path: Path) -> None:
    async def work() -> str:
        return "done"

    assert aio(run_limited(5, work, RunStop())) == "done"


def test_an_error_within_the_limit_is_raised_as_it_is(tmp_path: Path) -> None:
    async def work() -> str:
        raise EngineError("PLACEMENT_NOT_LEGAL", "no")

    with pytest.raises(EngineError) as raised:
        aio(run_limited(5, work, RunStop()))
    assert raised.value.code == "PLACEMENT_NOT_LEGAL"


def test_a_run_past_its_limit_is_stopped_and_hung(tmp_path: Path) -> None:
    process = StoppableProcess(["sleep", "300"], tmp_path / "out.log")
    stop = RunStop()
    stop.register(process.stop, process.log_tail)

    async def go() -> HungError:
        with pytest.raises(HungError) as raised:
            await run_limited(0.3, lambda: _wait_for_death(process), stop, unwind_s=5)
        return raised.value

    started = time.monotonic()
    error = aio(go())
    assert time.monotonic() - started < 8  # stopped at its limit, not held until the engine ended
    assert not process.is_running()
    assert error.hung.limit_s == 0.3
    assert 0.3 <= error.hung.after_s < 5
    assert error.hung.ended == "left on SIGTERM"
    assert error.hung.as_record()["engine_ended"] == "left on SIGTERM"


def test_work_that_never_ends_is_cancelled_after_the_engine_is_stopped(tmp_path: Path) -> None:
    process = StoppableProcess(["sleep", "300"], tmp_path / "out.log")
    stop = RunStop()
    stop.register(process.stop, process.log_tail)
    cancelled = []

    async def forever() -> None:
        try:
            await asyncio.sleep(3600)
        except asyncio.CancelledError:
            cancelled.append(True)
            raise

    async def go() -> list[bool]:
        with pytest.raises(HungError):
            await run_limited(0.2, forever, stop, unwind_s=0.2)
        return list(cancelled)  # looked at before asyncio.run ends and cancels what is left by itself

    assert aio(go()) == [True]
    assert not process.is_running()


def test_a_run_hung_before_its_engine_started_is_hung_too() -> None:
    async def forever() -> None:
        await asyncio.sleep(3600)

    with pytest.raises(HungError) as raised:
        aio(run_limited(0.1, forever, RunStop(), unwind_s=0.1))
    assert raised.value.hung.ended == "no engine had started"


# --- waits with a limit (B605 again) ---


def test_a_kill_that_never_returns_still_reads_hung(tmp_path: Path) -> None:
    stop = RunStop()
    called = []

    async def never() -> str:
        called.append(True)
        await asyncio.sleep(3600)
        return "unreachable"

    stop.register(never, lambda: "last output")

    async def forever() -> None:
        await asyncio.sleep(3600)

    started = time.monotonic()
    with pytest.raises(HungError) as raised:
        aio(run_limited(0.1, forever, stop, unwind_s=0.1, kill_limit_s=0.3))
    assert called == [True] and time.monotonic() - started < 10
    assert "did not return within 0.3 s" in raised.value.hung.ended
    assert raised.value.hung.log_tail == "last output"


def test_stop_gives_up_on_a_program_that_survives_sigkill(tmp_path: Path) -> None:
    process = StoppableProcess(["sleep", "300"], tmp_path / "out.log")
    real = process._process

    class Stuck:
        """A process that never ends (uninterruptible I/O): poll never says it is gone."""

        pid = real.pid

        def poll(self) -> None:
            return None

    process._process = Stuck()  # type: ignore[assignment]
    started = time.monotonic()
    ended = aio(process.stop(term_wait_s=0.2, kill_wait_s=0.4))
    assert ended == "did not end after SIGKILL" and time.monotonic() - started < 10
    real.wait(timeout=5)  # the real program was killed all the same


def test_the_hung_record_keeps_when_the_limit_fired_and_when_the_stop_ended(tmp_path: Path) -> None:
    process = StoppableProcess(["sleep", "300"], tmp_path / "out.log")
    stop = RunStop()
    stop.register(process.stop, process.log_tail)

    async def go() -> HungError:
        with pytest.raises(HungError) as raised:
            await run_limited(0.2, lambda: _wait_for_death(process), stop, unwind_s=5)
        return raised.value

    hung = aio(go()).hung
    assert 0.2 <= hung.stopped_s <= hung.after_s
    assert hung.as_record()["stopped_s"] == hung.stopped_s


def test_an_interrupted_run_leaves_no_child(tmp_path: Path) -> None:
    # The bar is interrupted while a run waits on its engine: the engine must still be stopped.
    process, child = start_with_child(tmp_path, "sleep 300 & echo $! > PIDFILE; wait")
    stop = RunStop()
    stop.register(process.stop, process.log_tail)

    async def forever() -> None:
        await asyncio.sleep(3600)  # no `finally` of its own that would stop the engine

    async def go() -> None:
        running = asyncio.ensure_future(run_limited(60, forever, stop, unwind_s=1, kill_limit_s=15))
        await asyncio.sleep(0.2)
        running.cancel()
        with pytest.raises(asyncio.CancelledError):
            await running

    aio(go())
    assert not process.is_running()
    assert wait_until(lambda: not alive(child)), "the engine's child was left after the interrupt"


# --- a group nobody is in (item 11) ---


def test_stop_does_not_signal_a_group_when_the_program_is_gone_and_nobody_is_left(
    monkeypatch: pytest.MonkeyPatch, tmp_path: Path
) -> None:
    process = StoppableProcess(["sh", "-c", "exit 0"], tmp_path / "out.log")
    assert wait_until(lambda: not process.is_running())
    signalled: list[int] = []
    monkeypatch.setattr(os, "killpg", lambda pgid, sig: signalled.append(pgid))
    assert aio(process.stop(term_wait_s=1)) == "already gone"
    assert signalled == []


def test_stop_still_kills_what_a_gone_program_left_in_its_group(tmp_path: Path) -> None:
    process, child = start_with_child(tmp_path, "sleep 300 & echo $! > PIDFILE; exit 0")
    assert wait_until(lambda: not process.is_running())
    assert alive(child)
    aio(process.stop(term_wait_s=1))
    assert wait_until(lambda: not alive(child))
